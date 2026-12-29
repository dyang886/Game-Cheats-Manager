// UE.cpp
// The payload injected into The Artisan of Glimmith. Its export runs on a thread the trainer starts
// in the game and answers through gcm::Serve() (NativePayload.h): "OK", or the reason it refused.
//
// Every puzzle carries the solution its author drew, one state per edge of the grid; the game's own
// Check Progress compares the player's edges with it. The cheat draws those edges through the
// functions the player's own moves go through, as one move. From there the game does what it does
// for any solved puzzle: it checks the rules, colours the glass, unlocks what comes next and saves.
//
// One puzzle of the Lunar Lights expansion (DLC1/Cross/A2194, a tutorial) ships without a solution,
// and one from the Workshop could. If few enough edges are free, the game's rule check is asked
// about every way to draw them.

#include <Windows.h>

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

#include <MinHook.h>

#include "NativePayload.h"

#include "SDK/CoreUObject_classes.hpp"
#include "SDK/Geri_classes.hpp"

namespace
{
    // Mirrors the struct of the same name in trainer.h, which copies it into
    // the game byte for byte.
    struct ToggleArgument
    {
        int isEnabled;
    };

    // Refusals the trainer predicts. Each is a translations.json key, so the
    // user reads it in the trainer's language.
    constexpr const char *kWrongVersion = "This version of the game is not supported.";
    constexpr const char *kNoSolution = "This puzzle comes without a solution, so it was not solved.";
    constexpr const char *kSolutionRejected = "The game did not accept the stored solution of this puzzle.";

    // The game build the SDK and the addresses below belong to: the link time
    // and image size of Geri-Win64-Shipping.exe.
    constexpr DWORD kGameTimeStamp = 0x6B2C3BD6;
    constexpr DWORD kGameImageSize = 0x4EC6000;

    // Functions of the game that Unreal's reflection does not know.
    constexpr uintptr_t kCameraTick = 0xE1DED0;   // void AGeriMapCamera::Tick(float DeltaSeconds)
    constexpr uintptr_t kBeginMove = 0xE1C8D0;    // void UPuzzleGrid::BeginMove(uint8 kind, bool isEdit)
    constexpr uintptr_t kSetEdgeState = 0xE05320; // void UPuzzleGrid::SetEdgeState(const Edge &, EEdgeState, int32 order)
    constexpr uintptr_t kCommitMove = 0xDBF3F0;   // void UPuzzleGrid::CommitMove()
    constexpr uintptr_t kCheckRules = 0xE2B1A0;   // void UPuzzleGrid::CheckRules(), into FollowsRules()
    constexpr uintptr_t kEdgeVTable = 0x37FB630;  // FEdgeCoordinate's virtual table

    using CameraTickFn = void(__fastcall *)(SDK::AGeriMapCamera *, float);
    using BeginMoveFn = void(__fastcall *)(SDK::UPuzzleGrid *, uint8_t, bool);
    using SetEdgeStateFn = void(__fastcall *)(SDK::UPuzzleGrid *, const void *, SDK::EEdgeState, int32_t);
    using CommitMoveFn = void(__fastcall *)(SDK::UPuzzleGrid *);
    using CheckRulesFn = void(__fastcall *)(SDK::UPuzzleGrid *);

    // BeginMove's kind: a move of the player's, as opposed to an undo or redo.
    constexpr uint8_t kPlayerMove = 0;
    // SetEdgeState's order: the edge is numbered after the last one drawn.
    constexpr int32_t kNextInOrder = -1;

    // The most free edges a solution is searched for: 4096 ways to draw them,
    // which the game checks in about a tenth of a second.
    constexpr size_t kMaxSearchedEdges = 12;

    // A coordinate of the grid's edges, as SetEdgeState reads it.
    struct Edge
    {
        uintptr_t vtable;
        int32_t x;
        int32_t y;
        SDK::EEdgeType type;
    };
    static_assert(sizeof(Edge) == sizeof(SDK::FEdgeCoordinate));

    // An edge the player can draw on, and what is or should be drawn there.
    struct Line
    {
        Edge edge;
        SDK::EEdgeState state;
    };

    // One value per edge of one direction, row after row.
    template <class T>
    struct EdgeArray
    {
        T *values;
        int32_t count;
        int32_t capacity;
        int32_t rows;
        int32_t columns;

        T &Of(const Edge &edge) { return values[edge.y * columns + edge.x]; }
    };

    template <class T>
    T &At(void *base, size_t offset)
    {
        return *reinterpret_cast<T *>(reinterpret_cast<uintptr_t>(base) + offset);
    }

    // What the SDK has only as padding.
    int32_t GridWidth(SDK::UPuzzleGrid *grid) { return At<int32_t>(grid, 0x40); }
    int32_t GridHeight(SDK::UPuzzleGrid *grid) { return At<int32_t>(grid, 0x44); }

    bool &FollowsRules(SDK::UPuzzleGrid *grid) { return At<bool>(grid, 0x3E1); }

    // What is drawn on an edge now.
    SDK::EEdgeState &Drawn(SDK::UPuzzleGrid *grid, const Edge &edge)
    {
        const bool isHorizontal = edge.type == SDK::EEdgeType::Horizontal;
        return At<EdgeArray<SDK::EEdgeState>>(grid, isHorizontal ? 0x110 : 0x128).Of(edge);
    }

    // What the stored solution has there. Only a grid with CanCheckProgress()
    // holds one.
    SDK::ESimpleEdgeState Solution(SDK::UPuzzleGrid *grid, const Edge &edge)
    {
        const bool isHorizontal = edge.type == SDK::EEdgeType::Horizontal;
        return At<EdgeArray<SDK::ESimpleEdgeState>>(grid, isHorizontal ? 0x218 : 0x230).Of(edge);
    }

    // While either is open the game takes no moves from the player.
    bool IsPopupOpen(SDK::UPuzzleUIWidget *ui) { return At<bool>(ui, 0x3E5); }
    bool IsWorkshopMenuOpen(SDK::UPuzzleUIWidget *ui) { return At<bool>(ui, 0x3E6); }

    uintptr_t g_game = 0;
    CameraTickFn g_originalCameraTick = nullptr;
    std::mutex g_setupLock;
    std::atomic_bool g_autoSolve = false;

    // The puzzle already dealt with since it was opened. Only the game thread
    // touches it.
    SDK::APuzzleCube *g_handledPuzzle = nullptr;

    // Every edge that can be drawn on, as it is now. The others are the
    // puzzle's own borders, or lie outside its cells.
    std::vector<Line> FreeEdges(SDK::UPuzzleGrid *grid)
    {
        std::vector<Line> lines;
        for (const SDK::EEdgeType type : {SDK::EEdgeType::Horizontal, SDK::EEdgeType::Vertical})
        {
            const bool isHorizontal = type == SDK::EEdgeType::Horizontal;
            const int32_t columns = GridWidth(grid) + (isHorizontal ? 0 : 1);
            const int32_t rows = GridHeight(grid) + (isHorizontal ? 1 : 0);
            for (int32_t y = 0; y < rows; ++y)
            {
                for (int32_t x = 0; x < columns; ++x)
                {
                    const Edge edge{g_game + kEdgeVTable, x, y, type};
                    const SDK::EEdgeState state = Drawn(grid, edge);
                    if (state == SDK::EEdgeState::Unknown || state == SDK::EEdgeState::Border ||
                        state == SDK::EEdgeState::NoBorder)
                        lines.push_back({edge, state});
                }
            }
        }
        return lines;
    }

    void ReadSolution(SDK::UPuzzleGrid *grid, std::vector<Line> &lines)
    {
        for (Line &line : lines)
        {
            const SDK::ESimpleEdgeState solution = Solution(grid, line.edge);
            if (solution != SDK::ESimpleEdgeState::Unknown)
                line.state = solution == SDK::ESimpleEdgeState::Border ? SDK::EEdgeState::Border
                                                                       : SDK::EEdgeState::NoBorder;
        }
    }

    // Tries every way to draw the lines until the game's rule check accepts
    // one, and leaves the grid as it was. Returns whether there is one.
    bool SearchSolution(SDK::UPuzzleGrid *grid, std::vector<Line> &lines)
    {
        if (lines.size() > kMaxSearchedEdges)
            return false;

        const std::vector<Line> before = lines;
        const bool followedRules = FollowsRules(grid);

        bool isFound = false;
        for (uint32_t attempt = 0; !isFound && attempt < 1u << lines.size(); ++attempt)
        {
            for (size_t i = 0; i < lines.size(); ++i)
            {
                lines[i].state = attempt >> i & 1 ? SDK::EEdgeState::NoBorder : SDK::EEdgeState::Border;
                Drawn(grid, lines[i].edge) = lines[i].state;
            }
            reinterpret_cast<CheckRulesFn>(g_game + kCheckRules)(grid);
            isFound = FollowsRules(grid);
        }

        for (const Line &line : before)
            Drawn(grid, line.edge) = line.state;
        FollowsRules(grid) = followedRules;
        return isFound;
    }

    // Draws the lines as one move of the player's, so one Undo takes it back.
    void Draw(SDK::UPuzzleGrid *grid, const std::vector<Line> &lines)
    {
        reinterpret_cast<BeginMoveFn>(g_game + kBeginMove)(grid, kPlayerMove, false);
        for (const Line &line : lines)
            reinterpret_cast<SetEdgeStateFn>(g_game + kSetEdgeState)(grid, &line.edge, line.state, kNextInOrder);
        reinterpret_cast<CommitMoveFn>(g_game + kCommitMove)(grid);
    }

    void AutoSolve(SDK::UPuzzleUIWidget *ui)
    {
        // Wait until a puzzle is open and the player can draw on it. All Workshop
        // puzzles share one table, so the next one is told apart by the menu it
        // was picked from.
        if (!ui || !ui->IsInViewport() || ui->bInEditMode || IsPopupOpen(ui) || IsWorkshopMenuOpen(ui))
        {
            g_handledPuzzle = nullptr;
            return;
        }

        SDK::APuzzleCube *puzzle = ui->CurrentPuzzleCube;
        SDK::UPuzzleGrid *grid = ui->PuzzleGrid;
        if (!puzzle || !grid || puzzle == g_handledPuzzle)
            return;
        g_handledPuzzle = puzzle;

        if (puzzle->HasBeenSolved())
            return;

        std::vector<Line> lines = FreeEdges(grid);
        if (grid->CanCheckProgress())
        {
            ReadSolution(grid, lines);
        }
        else if (!SearchSolution(grid, lines))
        {
            gcm::ReportFrameFailure(kNoSolution);
            return;
        }
        Draw(grid, lines);

        if (puzzle->IsCurrentlySolved())
            gcm::Log() << "[+] Solved " << puzzle->GetName() << " " << puzzle->PuzzleFile.ToString();
        else
            gcm::ReportFrameFailure(kSolutionRejected);
    }

    // Runs every frame on the game's main thread, wherever puzzles can be opened.
    void __fastcall HookedCameraTick(SDK::AGeriMapCamera *camera, float deltaSeconds)
    {
        g_originalCameraTick(camera, deltaSeconds);

        if (g_autoSolve.load())
            AutoSolve(camera->PuzzleUIWidget);
        else
            g_handledPuzzle = nullptr; // so that switching it on solves the open puzzle
    }

    // Checks that this is the game the addresses belong to and installs the
    // hook, once. Returns why it could not, or an empty string.
    std::string EnsureReady()
    {
        std::lock_guard<std::mutex> lock(g_setupLock);
        if (g_originalCameraTick)
            return "";

        const auto game = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
        const auto *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(game);
        const auto *nt = reinterpret_cast<const IMAGE_NT_HEADERS *>(game + dos->e_lfanew);
        if (nt->FileHeader.TimeDateStamp != kGameTimeStamp || nt->OptionalHeader.SizeOfImage != kGameImageSize)
            return kWrongVersion;
        g_game = game;

        MH_STATUS status = MH_Initialize();
        if (status == MH_OK || status == MH_ERROR_ALREADY_INITIALIZED)
        {
            const auto target = reinterpret_cast<void *>(game + kCameraTick);
            status = MH_CreateHook(target, reinterpret_cast<void *>(&HookedCameraTick),
                                   reinterpret_cast<void **>(&g_originalCameraTick));
            if (status == MH_OK)
                status = MH_EnableHook(target);
            if (status == MH_OK)
                return "";
            MH_RemoveHook(target);
            g_originalCameraTick = nullptr;
        }
        return std::string("Failed to hook the game's camera: ") + MH_StatusToString(status);
    }
}

// Exports (called by the trainer on remote threads; see NativePayload.h)

extern "C" __declspec(dllexport) DWORD WINAPI AutoSolvePuzzles(LPVOID call)
{
    return gcm::Serve<ToggleArgument>(call, [](const ToggleArgument &args) -> std::string
    {
        if (args.isEnabled)
        {
            const std::string error = EnsureReady();
            if (!error.empty())
                return error;
        }
        g_autoSolve.store(args.isEnabled != 0);
        return gcm::kOk;
    });
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH)
        DisableThreadLibraryCalls(module);
    return TRUE;
}
