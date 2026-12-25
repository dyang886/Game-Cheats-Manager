// Native.cpp
// The payload injected into Oil Rush. Each export runs on a thread the trainer starts in the game and
// answers through gcm::Serve() (NativePayload.h): "OK", or the reason it refused.
//
// The game's rules are UnigineScript, run by an interpreter in Unigine_x86.dll. Everything the cheats
// change is a variable of the script namespace Game::PlayerOptions: arrays with one entry per player.
// They are looked up by name in the running script, and only the entry of the player at this computer
// is touched.
//
// Each frame the engine calls the script's update() (the HUD) and flush() (income, production). A
// hook on that call puts the cheats' values in just before the script runs and, for the ones the game
// keeps its own books on, takes them out again right after. So the game's saves and statistics only
// ever see its own numbers, and switching a cheat off leaves nothing to clean up.
//
// More on how the scripts keep these values, and on the interpreter, is in
// docs/game_specifics/oil_rush_internals.md (maintainer only).

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#include "MinHook.h"
#include "NativePayload.h"

/// Mirrors Trainer::CheatArgs in trainer.h, which copies it into the game byte for byte.
struct CheatArgs
{
    int32_t enable;
    int32_t value;
};

namespace
{
constexpr const char *kWrongVersion = "This version of the game is not supported.";
constexpr const char *kSinglePlayerOnly = "This only works in single-player games.";

// ================================================================================================
// The engine: Unigine_x86.dll of game version 1.35
// ================================================================================================

constexpr const wchar_t *kEngine = L"Unigine_x86.dll";

/// The engine build the addresses below belong to: its link time and image size.
constexpr DWORD kEngineTimeStamp = 0x5174F612;
constexpr DWORD kEngineImageSize = 0x6FF000;

constexpr uintptr_t kRunFunction = 0xA559; // int EngineInterpreter::runFunction(const char *name, int)
constexpr uintptr_t kIsVariable = 0x8BA86; // int NameSpace::isVariable(const char *name)
constexpr uintptr_t kGetVariableId = 0x8BCBC;
constexpr uintptr_t kIsArray = 0x8BF79; // int NameSpace::isArray(const char *name)
constexpr uintptr_t kGetArrayId = 0x8C1AF;

/// A script value. Every script variable, array element, map key and map value is one of these.
struct Variable
{
    enum Type : int32_t
    {
        Int = 0,
        IVec4 = 9,
        UserClass = 14, // a script object: v[0] its class id, v[1] its place in the pool, v[2] its serial
    };

    int32_t type;
    void *pointers[2];
    int32_t unused;
    int32_t v[4];
};
static_assert(sizeof(Variable) == 32);

/// An array with number indices: "int name[0]" in the scripts.
struct Vector
{
    int32_t size;
    int32_t capacity;
    Variable *data;
};

/// An array with keys: "int name[]" in the scripts. A binary tree.
struct Map
{
    struct Node
    {
        Variable value;
        Node *parent, *left, *right;
        int32_t color;
        Variable key;
    };

    int32_t size;
    Node *root;
};
static_assert(sizeof(Map::Node) == 80);

/// What an array id leads to.
struct Array
{
    enum Kind : uint8_t
    {
        IsVector = 1,
        IsMap = 2,
    };

    uint8_t unknown[8];
    uint8_t kind;
    uint8_t unknown2[7];
    Vector vector;
    Map map;
};
static_assert(offsetof(Array, vector) == 16 && offsetof(Array, map) == 28);

template <class T>
T &At(const void *base, size_t offset)
{
    return *reinterpret_cast<T *>(reinterpret_cast<uintptr_t>(base) + offset);
}

/// Ids are two 16-bit halves: which table, and the place in it.
uint32_t Table(uint32_t id) { return id & 0xFFFF; }
uint32_t Place(uint32_t id) { return id >> 16; }

/// The running script of one interpreter, read by name.
class Script
{
public:
    static uintptr_t engine; // the address of Unigine_x86.dll

    /// engineInterpreter is runFunction's this; its interpreter has no namespace until a script is loaded.
    explicit Script(const void *engineInterpreter)
        : interpreter(At<uint8_t *>(engineInterpreter, 4)),
          names(interpreter ? At<void *>(interpreter, 0xCC) : nullptr)
    {
    }

    /// The variable, or nullptr when this script has none of that name.
    Variable *variable(const char *name) const
    {
        if (!names || !ask(kIsVariable, name))
            return nullptr;
        const uint32_t id = ask(kGetVariableId, name);
        return At<Variable *>(At<void *>(interpreter, 0xE4), 4 * Table(id)) + Place(id);
    }

    /// The number-indexed array, or nullptr when this script has none of that name.
    Vector *vector(const char *name) const
    {
        if (!names || !ask(kIsArray, name))
            return nullptr;
        const uint32_t id = ask(kGetArrayId, name);
        Array *found = array(At<int32_t *>(At<void *>(interpreter, 0xF0), 4 * Table(id))[Place(id)]);
        return found && found->kind == Array::IsVector ? &found->vector : nullptr;
    }

    /// The map in a Unigine::Map script object, whose only member is that map; nullptr when object is
    /// not one.
    Map *mapOf(const Variable &object) const
    {
        if (object.type != Variable::UserClass || object.v[0] == -1 || object.v[1] < 0)
            return nullptr;

        const uint32_t classId = static_cast<uint32_t>(object.v[0]);
        const auto *classes = At<uint8_t *>(At<void *>(interpreter, 0xD8), 4 * Table(classId));
        const int32_t poolIndex = At<int32_t>(At<void *>(classes, 0x7C), Place(classId) * 36 + 28);
        const auto *pool = At<uint8_t *>(At<void *>(interpreter, 0x9C), 4 * poolIndex);
        if (!pool || object.v[1] >= At<int32_t>(pool, 0x98))
            return nullptr;

        const auto *instance = At<uint8_t *>(At<void *>(pool, 0xA0), 4 * object.v[1]);
        if (!instance || At<int32_t>(instance, 4) != object.v[2])
            return nullptr;
        const auto *arrays = At<int32_t *>(instance, 0x14);
        Array *found = arrays ? array(arrays[0]) : nullptr;
        return found && found->kind == Array::IsMap ? &found->map : nullptr;
    }

private:
    uint8_t *interpreter;
    void *names; // the script's root NameSpace

    uint32_t ask(uintptr_t function, const char *name) const
    {
        return reinterpret_cast<uint32_t(__thiscall *)(void *, const char *)>(engine + function)(names, name);
    }

    Array *array(int32_t index) const
    {
        return index < 0 ? nullptr : At<Array *>(At<void *>(interpreter, 0x90), 4 * index);
    }
};

uintptr_t Script::engine = 0;

// ================================================================================================
// The cheats
// ================================================================================================

/// What the trainer asked for. Written by the exports, read by the game's frames.
struct Held
{
    std::atomic<bool> on{false};
    std::atomic<int32_t> value{0};

    void Set(const CheatArgs &args)
    {
        value = args.value;
        on = args.enable != 0;
    }
};

Held g_oil, g_abilityPoints, g_unitLimit;

/// Added on top of the oil asked for to make the storage the script sees. Income is cut off at the
/// storage and the rest counted as lost, so it has to fit: far more than any frame brings in.
constexpr int32_t kOilRoom = 1000000;

/// Set in the platform count of a unit limit while it is ours. The scripts only ever compare that
/// count with 0, and write a whole new limit when they work it out again, so a limit that still has
/// the mark afterwards is one they have not touched.
constexpr int32_t kLimitMark = 0x40000000;

/// The cheats' values for one run of a script function: in with the constructor, and out with the
/// destructor, also when the script fails. The script may have rebuilt its arrays in between, so the
/// destructor looks everything up again and keeps no pointer it reads through.
class Applied
{
public:
    explicit Applied(const Script &script) : script(script)
    {
        const Variable *index = script.variable("Game::PlayerOptions::player_index");
        const Variable *multiplayer = script.variable("Game::UnitsManager::is_multiplayer_game");
        if (!index || !multiplayer)
            return; // the menu, or another script that has no battle
        if (multiplayer->v[0] != 0)
        {
            // Every player's computer runs the same battle, and it would come apart.
            gcm::ReportFrameFailure(kSinglePlayerOnly);
            return;
        }
        player = index->v[0];

        if (g_oil.on)
            applyOil(g_oil.value);
        if (g_abilityPoints.on)
            if (Variable *points = entry("Game::PlayerOptions::player_talent_points", Variable::Int))
                points->v[0] = g_abilityPoints.value;
        if (g_unitLimit.on)
            if (const Map *all = unitLimits())
                applyUnitLimit(all->root, g_unitLimit.value);
    }

    ~Applied()
    {
        if (storageAdded != 0)
            restoreOil();
        if (!limits.empty())
            if (const Map *all = unitLimits())
                restoreUnitLimit(all->root);
    }

    Applied(const Applied &) = delete;
    Applied &operator=(const Applied &) = delete;

private:
    struct Limit
    {
        const Map::Node *node;
        int32_t real[4];
    };

    const Script script;
    int32_t player = 0;
    int32_t storageAdded = 0;
    std::vector<Limit> limits;

    /// The player's entry of a script array. nullptr while the script has no such player - it fills
    /// the arrays as it loads a map - and, reported once, when the entry is not what the game's
    /// scripts keep there.
    Variable *entry(const char *name, int32_t type) const
    {
        const Vector *all = script.vector(name);
        if (all && (player < 1 || player >= all->size)) // 0 is the neutral side
            return nullptr;
        if (all && all->data[player].type == type)
            return &all->data[player];

        gcm::ReportFrameFailure(std::string("Not found in this version of the game: ") + name);
        return nullptr;
    }

    /// Income that does not fit in the storage is cut off and counted as lost, and with oil far over
    /// the storage that count runs to billions, which ruins the mission's statistics and the goals
    /// that read them. So the storage grows with the oil.
    void applyOil(int32_t value)
    {
        Variable *oil = entry("Game::PlayerOptions::oil", Variable::Int);
        Variable *storage = entry("Game::PlayerOptions::max_oils", Variable::Int);
        if (!oil || !storage)
            return;

        storageAdded = (std::max)(1, value + kOilRoom - storage->v[0]);
        storage->v[0] += storageAdded;
        oil->v[0] = value;
    }

    /// Takes the added storage away again, keeping what the script itself added or removed.
    void restoreOil() const
    {
        Variable *oil = entry("Game::PlayerOptions::oil", Variable::Int);
        Variable *storage = entry("Game::PlayerOptions::max_oils", Variable::Int);
        if (!oil || !storage)
            return;

        if (storage->v[0] >= storageAdded)
            storage->v[0] -= storageAdded;
        oil->v[0] = (std::min)(oil->v[0], storage->v[0]);
    }

    /// The player's limits, one for each unit type: ivec4(total, the share of the start value and the
    /// platforms, the share of research, number of platforms). The script works a type out again only when one of its platforms changes hands
    /// or a skill is researched, and the total is 0 while the player cannot have that type.
    const Map *unitLimits() const
    {
        const Variable *own = entry("Game::PlayerOptions::limits", Variable::UserClass);
        const Map *map = own ? script.mapOf(*own) : nullptr;
        if (own && !map)
            gcm::ReportFrameFailure("Not found in this version of the game: Unigine::Map");
        return map;
    }

    void applyUnitLimit(Map::Node *node, int32_t value)
    {
        if (!node)
            return;
        applyUnitLimit(node->left, value);
        applyUnitLimit(node->right, value);

        Variable &limit = node->value;
        if (limit.type != Variable::IVec4 || limit.v[0] <= 0)
            return;
        limits.push_back({node, {limit.v[0], limit.v[1], limit.v[2], limit.v[3]}});
        limit.v[0] = limit.v[1] = value;
        limit.v[2] = 0;
        limit.v[3] |= kLimitMark;
    }

    void restoreUnitLimit(Map::Node *node) const
    {
        if (!node)
            return;
        restoreUnitLimit(node->left);
        restoreUnitLimit(node->right);

        Variable &limit = node->value;
        if (limit.type != Variable::IVec4 || (limit.v[3] & kLimitMark) == 0)
            return;
        for (const Limit &saved : limits)
            if (saved.node == node)
                std::copy(std::begin(saved.real), std::end(saved.real), limit.v);
    }
};

// ================================================================================================
// The hook
// ================================================================================================

using RunFunction = int(__fastcall *)(void *self, void *edx, const char *name, int flag);
RunFunction g_originalRunFunction = nullptr;

int __fastcall Detour_RunFunction(void *self, void *edx, const char *name, int flag)
{
    const bool wanted = g_oil.on || g_abilityPoints.on || g_unitLimit.on;
    if (!wanted || !name || (std::strcmp(name, "update") != 0 && std::strcmp(name, "flush") != 0))
        return g_originalRunFunction(self, edx, name, flag);

    const Applied applied{Script(self)};
    return g_originalRunFunction(self, edx, name, flag);
}

std::mutex g_setupLock;

/// Checks that this is the engine the addresses belong to and installs the hook, once.
std::string EnsureReady()
{
    std::lock_guard<std::mutex> lock(g_setupLock);
    if (g_originalRunFunction)
        return gcm::kOk;

    const auto engine = reinterpret_cast<uintptr_t>(GetModuleHandleW(kEngine));
    if (!engine)
        return gcm::kGameNotResponding; // still starting

    const auto *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(engine);
    const auto *nt = reinterpret_cast<const IMAGE_NT_HEADERS *>(engine + dos->e_lfanew);
    if (nt->FileHeader.TimeDateStamp != kEngineTimeStamp || nt->OptionalHeader.SizeOfImage != kEngineImageSize)
        return kWrongVersion;
    Script::engine = engine;

    MH_STATUS status = MH_Initialize();
    if (status == MH_OK || status == MH_ERROR_ALREADY_INITIALIZED)
    {
        const auto target = reinterpret_cast<void *>(engine + kRunFunction);
        status = MH_CreateHook(target, reinterpret_cast<void *>(&Detour_RunFunction), reinterpret_cast<void **>(&g_originalRunFunction));
        if (status == MH_OK)
            status = MH_EnableHook(target);
        if (status == MH_OK)
            return gcm::kOk;
        MH_RemoveHook(target);
        g_originalRunFunction = nullptr;
    }
    return std::string("Failed to hook the game's scripts: ") + MH_StatusToString(status);
}

/// Every cheat is held: the call records it, and the game's next frame has it.
DWORD Hold(LPVOID call, Held &cheat)
{
    return gcm::Serve<CheatArgs>(call, [&cheat](const CheatArgs &args) -> std::string
    {
        if (args.enable)
        {
            const std::string ready = EnsureReady();
            if (gcm::IsRefusal(ready))
                return ready;
        }
        cheat.Set(args);
        return gcm::kOk;
    });
}
} // namespace

extern "C" __declspec(dllexport) DWORD WINAPI SetOil(LPVOID call) { return Hold(call, g_oil); }
extern "C" __declspec(dllexport) DWORD WINAPI SetAbilityPoints(LPVOID call) { return Hold(call, g_abilityPoints); }
extern "C" __declspec(dllexport) DWORD WINAPI SetUnitLimit(LPVOID call) { return Hold(call, g_unitLimit); }

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH)
        DisableThreadLibraryCalls(module);
    return TRUE;
}
