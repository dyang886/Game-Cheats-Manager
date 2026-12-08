#include <Windows.h>
#include <TlHelp32.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <string>

#include <MinHook.h>

#include "NativePayload.h"

#include "SDK/CoreUObject_classes.hpp"
#include "SDK/Engine_classes.hpp"
#include "SDK/Zeus_classes.hpp"

namespace
{
    // Mirrors the struct of the same name in trainer.h, which copies it into
    // the game byte for byte.
    struct ToggleIntArgument
    {
        int isEnabled;
        int value;
    };

    using ProcessEventFn = void(__fastcall *)(const SDK::UObject *, SDK::UFunction *, void *);

    // Refusals the trainer predicts. Each is a translations.json key, so the
    // user reads it in the trainer's language.
    // The hooks cannot go in before the game has created its world.
    const char *const kGameStillLoading =
        "The game did not respond in time. Try again once it has finished loading.";

    // Hook state
    std::atomic_bool g_hookReady = false;
    // Why the last attempt to install the hooks failed. A request that finds
    // the hooks still missing refuses with it.
    std::mutex g_hookErrorMutex;
    std::string g_hookError;
    ProcessEventFn g_originalProcessEvent = nullptr;
    // ProcessEvent also runs on worker threads (thread-safe animation
    // blueprints), and inside itself whenever a cheat calls into the game.
    // Cheats run only on the game thread, and only from its outermost call.
    std::atomic<DWORD> g_gameThreadId = 0;
    thread_local bool g_isInsideHook = false;
    ULONGLONG g_lastMaintenance = 0;

    // Held cheats. All of this is touched only on the game thread.
    struct Hold
    {
        bool isEnabled = false;
        int value = 0;
    };

    // A float the trainer overrides and gives back when switched off. The game
    // may change the value itself while it is held (a relic raising max
    // health, a new run), and what it set is what comes back.
    struct FloatOverride
    {
        const void *owner = nullptr;
        float gameValue = 0.0f;
        float lastApplied = 0.0f;
        bool isApplied = false;

        void Apply(const void *object, float &field, float value)
        {
            if (isApplied && owner != object)
                isApplied = false; // a new character or run: the old one is gone
            if (!isApplied)
            {
                owner = object;
                gameValue = field;
                isApplied = true;
            }
            else if (field != lastApplied)
            {
                gameValue = field;
            }
            field = value;
            lastApplied = value;
        }

        void Restore(const void *object, float &field)
        {
            if (isApplied && owner == object && field == lastApplied)
                field = gameValue;
            isApplied = false;
        }
    };

    Hold g_health;
    Hold g_maxHealth;
    Hold g_moveSpeed;
    Hold g_coins;
    Hold g_gems;
    Hold g_arcaneChromo;
    FloatOverride g_maxHealthOverride;
    FloatOverride g_moveSpeedOverride;
    FloatOverride g_maxWalkSpeedOverride;

    // Unreal context
    struct PlayerContext
    {
        SDK::AZeusPlayerState *playerState = nullptr;
        // The set the player's character reads health and speed from. The
        // character keeps a pointer to it; before there is one, the player
        // state's own set.
        SDK::UZeusAttributeSetBase *attributes = nullptr;
        SDK::UCharacterMovementComponent *movement = nullptr;
    };

    PlayerContext ResolvePlayerContext()
    {
        PlayerContext context{};
        SDK::UWorld *world = SDK::UWorld::GetWorld();
        if (!world || !world->OwningGameInstance)
            return {};

        SDK::UGameInstance *gameInstance = world->OwningGameInstance;
        if (gameInstance->LocalPlayers.Num() <= 0 || !gameInstance->LocalPlayers[0])
            return {};

        SDK::APlayerController *controller = gameInstance->LocalPlayers[0]->PlayerController;
        if (!controller || !controller->PlayerState ||
            !controller->PlayerState->IsA(SDK::AZeusPlayerState::StaticClass()))
            return {};

        context.playerState = static_cast<SDK::AZeusPlayerState *>(controller->PlayerState);
        context.attributes = context.playerState->PlayerAttributeSet;

        SDK::APawn *pawn = controller->AcknowledgedPawn;
        if (pawn && pawn->IsA(SDK::AZeusCharacterBase::StaticClass()))
        {
            auto *character = static_cast<SDK::AZeusCharacterBase *>(pawn);
            if (character->AttributeSetBase)
                context.attributes = character->AttributeSetBase;
            context.movement = character->CharacterMovement;
        }

        return context;
    }

    // Gems and Arcane Chromo live in the profile, which the player state
    // receives once the save has loaded.
    bool IsProfileReady(const PlayerContext &context)
    {
        return context.playerState && context.playerState->bIsSaveableStatsReady &&
               context.playerState->SaveableStats;
    }

    // Applying held cheats
    void ApplyHealth(const PlayerContext &context)
    {
        if (!context.attributes)
            return;
        const float value = static_cast<float>(g_health.value);
        SDK::FGameplayAttributeData &health = context.attributes->Health;
        health.BaseValue = value;
        health.CurrentValue = value;
    }

    void ApplyMaxHealth(const PlayerContext &context)
    {
        if (context.attributes)
            g_maxHealthOverride.Apply(
                context.attributes, context.attributes->MaxHealth.CurrentValue,
                static_cast<float>(g_maxHealth.value));
    }

    void RestoreMaxHealth(const PlayerContext &context)
    {
        if (context.attributes)
            g_maxHealthOverride.Restore(context.attributes, context.attributes->MaxHealth.CurrentValue);
        g_maxHealthOverride.isApplied = false;
    }

    // The attribute is what the game's movement and abilities read; the
    // movement component's walk speed is set as well, in case the game only
    // copies the attribute into it when the attribute changes through GAS.
    void ApplyMoveSpeed(const PlayerContext &context)
    {
        const float value = static_cast<float>(g_moveSpeed.value);
        if (context.attributes)
            g_moveSpeedOverride.Apply(context.attributes, context.attributes->MoveSpeed.CurrentValue, value);
        if (context.movement)
            g_maxWalkSpeedOverride.Apply(context.movement, context.movement->MaxWalkSpeed, value);
    }

    void RestoreMoveSpeed(const PlayerContext &context)
    {
        if (context.attributes)
            g_moveSpeedOverride.Restore(context.attributes, context.attributes->MoveSpeed.CurrentValue);
        if (context.movement)
            g_maxWalkSpeedOverride.Restore(context.movement, context.movement->MaxWalkSpeed);
        g_moveSpeedOverride.isApplied = false;
        g_maxWalkSpeedOverride.isApplied = false;
    }

    // Through the game's own setters, so the HUD and the save follow.
    void ApplyCoins(const PlayerContext &context)
    {
        if (context.playerState && context.playerState->GetGold() != g_coins.value)
            context.playerState->SetGold(static_cast<float>(g_coins.value), true);
    }

    void ApplyGems(const PlayerContext &context)
    {
        if (!IsProfileReady(context))
            return;
        int gems = 0;
        context.playerState->GetGem(&gems);
        if (gems != g_gems.value)
            context.playerState->SetGem(g_gems.value);
    }

    // Arcane Chromo is the game's Xaosite, which has no setter: the
    // difference is given or spent.
    void ApplyArcaneChromo(const PlayerContext &context)
    {
        if (!IsProfileReady(context))
            return;
        int chromo = 0;
        context.playerState->GetXaosite(&chromo);
        if (chromo < g_arcaneChromo.value)
            context.playerState->GiveXaosite(g_arcaneChromo.value - chromo);
        else if (chromo > g_arcaneChromo.value)
            context.playerState->UseXaosite(chromo - g_arcaneChromo.value);
    }

    bool IsAnyHoldEnabled()
    {
        return g_health.isEnabled || g_maxHealth.isEnabled || g_moveSpeed.isEnabled ||
               g_coins.isEnabled || g_gems.isEnabled || g_arcaneChromo.isEnabled;
    }

    void ApplyHolds(const PlayerContext &context)
    {
        if (g_maxHealth.isEnabled)
            ApplyMaxHealth(context);
        if (g_health.isEnabled)
            ApplyHealth(context);
        if (g_moveSpeed.isEnabled)
            ApplyMoveSpeed(context);
        if (g_coins.isEnabled)
            ApplyCoins(context);
        if (g_gems.isEnabled)
            ApplyGems(context);
        if (g_arcaneChromo.isEnabled)
            ApplyArcaneChromo(context);
    }

    // Each request handler returns why it refused, or an empty string when it
    // succeeded. A held cheat never refuses for want of a run or a save: it
    // takes effect once there is one.
    std::string SetHold(Hold &hold, bool isEnabled, int value, void (*restore)(const PlayerContext &))
    {
        const PlayerContext context = ResolvePlayerContext();
        hold.isEnabled = isEnabled;
        hold.value = value;
        if (isEnabled)
            ApplyHolds(context);
        else if (restore)
            restore(context);
        return {};
    }

    void __fastcall HookedProcessEvent(const SDK::UObject *object, SDK::UFunction *function, void *parameters)
    {
        if (!g_isInsideHook && GetCurrentThreadId() == g_gameThreadId.load())
        {
            g_isInsideHook = true;
            gcm::RunQueued();

            const ULONGLONG now = GetTickCount64();
            if (IsAnyHoldEnabled() && now - g_lastMaintenance >= 16)
            {
                g_lastMaintenance = now;
                ApplyHolds(ResolvePlayerContext());
            }
            g_isInsideHook = false;
        }

        g_originalProcessEvent(object, function, parameters);
    }

    // The game thread of an Unreal game on Windows is the process's first
    // thread, the one that runs WinMain.
    DWORD FindGameThreadId()
    {
        const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
        if (snapshot == INVALID_HANDLE_VALUE)
            return 0;

        DWORD firstThread = 0;
        ULONGLONG firstCreated = ~0ULL;
        THREADENTRY32 entry{};
        entry.dwSize = sizeof(entry);
        for (BOOL more = Thread32First(snapshot, &entry); more; more = Thread32Next(snapshot, &entry))
        {
            if (entry.th32OwnerProcessID != GetCurrentProcessId())
                continue;

            const HANDLE thread = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, entry.th32ThreadID);
            if (!thread)
                continue;

            FILETIME created{}, exited{}, kernel{}, user{};
            if (GetThreadTimes(thread, &created, &exited, &kernel, &user))
            {
                const ULONGLONG time = (static_cast<ULONGLONG>(created.dwHighDateTime) << 32) |
                                       created.dwLowDateTime;
                if (time < firstCreated)
                {
                    firstCreated = time;
                    firstThread = entry.th32ThreadID;
                }
            }
            CloseHandle(thread);
        }

        CloseHandle(snapshot);
        return firstThread;
    }

    bool InstallHooks(std::string &error)
    {
        SDK::UWorld *world = SDK::UWorld::GetWorld();
        if (!world)
        {
            error = kGameStillLoading;
            return false;
        }

        const DWORD gameThread = FindGameThreadId();
        if (!gameThread)
        {
            error = "The game's main thread was not found.";
            return false;
        }
        g_gameThreadId.store(gameThread);

        void *processEvent = SDK::InSDKUtils::GetVirtualFunction<void *>(world, SDK::Offsets::ProcessEventIdx);
        if (!processEvent)
        {
            error = "ProcessEvent was not found in the world's virtual table.";
            return false;
        }

        const MH_STATUS initializeStatus = MH_Initialize();
        if (initializeStatus != MH_OK && initializeStatus != MH_ERROR_ALREADY_INITIALIZED)
        {
            error = std::string("Failed to initialize MinHook: ") + MH_StatusToString(initializeStatus);
            return false;
        }

        const MH_STATUS createStatus = MH_CreateHook(
            processEvent, reinterpret_cast<void *>(&HookedProcessEvent),
            reinterpret_cast<void **>(&g_originalProcessEvent));
        if (createStatus != MH_OK && createStatus != MH_ERROR_ALREADY_CREATED)
        {
            error = std::string("Failed to hook the game's ProcessEvent: ") + MH_StatusToString(createStatus);
            return false;
        }

        const MH_STATUS enableStatus = MH_EnableHook(processEvent);
        if (enableStatus != MH_OK && enableStatus != MH_ERROR_ENABLED)
        {
            error = std::string("Failed to enable the hook on the game's ProcessEvent: ") +
                    MH_StatusToString(enableStatus);
            return false;
        }

        g_hookReady.store(true);
        return true;
    }

    // The first call can come right after injection, before InitializeBridge
    // has the hook in, so it waits a moment for it. Returns why it is not in,
    // or an empty string once it is.
    std::string WaitForHooks()
    {
        const auto hookDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
        while (!g_hookReady.load() && std::chrono::steady_clock::now() < hookDeadline)
            Sleep(20);

        if (g_hookReady.load())
            return "";

        // InitializeBridge keeps retrying in the background; what stopped
        // its last attempt is what stops this request.
        std::lock_guard hookErrorLock(g_hookErrorMutex);
        return g_hookError.empty() ? "The trainer's hooks were not installed within 3 seconds." : g_hookError;
    }

    DWORD WINAPI InitializeBridge(LPVOID)
    {
        std::string error;
        while (!InstallHooks(error))
        {
            {
                std::lock_guard lock(g_hookErrorMutex);
                g_hookError = error;
            }
            Sleep(100);
        }

        return 1;
    }

    // Takes the toggle from the call and runs the cheat on the game thread,
    // from ProcessEvent, once the hook is in.
    template <class Cheat>
    DWORD ServeToggle(LPVOID call, Cheat cheat)
    {
        return gcm::Serve<ToggleIntArgument>(call, [&](const ToggleIntArgument &args) -> std::string
        {
            const std::string error = WaitForHooks();
            return error.empty() ? gcm::RunCheat([cheat, args] { return cheat(args.isEnabled != 0, args.value); })
                                 : error;
        });
    }
}

// Exports (called by the trainer on remote threads; see NativePayload.h)

extern "C" __declspec(dllexport) DWORD WINAPI SetHealth(LPVOID call)
{
    return ServeToggle(call, [](bool on, int value) { return SetHold(g_health, on, value, nullptr); });
}

extern "C" __declspec(dllexport) DWORD WINAPI SetMaxHealth(LPVOID call)
{
    return ServeToggle(call, [](bool on, int value) { return SetHold(g_maxHealth, on, value, RestoreMaxHealth); });
}

extern "C" __declspec(dllexport) DWORD WINAPI SetMovementSpeed(LPVOID call)
{
    return ServeToggle(call, [](bool on, int value) { return SetHold(g_moveSpeed, on, value, RestoreMoveSpeed); });
}

extern "C" __declspec(dllexport) DWORD WINAPI SetCoins(LPVOID call)
{
    return ServeToggle(call, [](bool on, int value) { return SetHold(g_coins, on, value, nullptr); });
}

extern "C" __declspec(dllexport) DWORD WINAPI SetGems(LPVOID call)
{
    return ServeToggle(call, [](bool on, int value) { return SetHold(g_gems, on, value, nullptr); });
}

extern "C" __declspec(dllexport) DWORD WINAPI SetArcaneChromo(LPVOID call)
{
    return ServeToggle(call, [](bool on, int value) { return SetHold(g_arcaneChromo, on, value, nullptr); });
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH)
    {
        DisableThreadLibraryCalls(module);
        const HANDLE thread = CreateThread(nullptr, 0, InitializeBridge, nullptr, 0, nullptr);
        if (thread)
        {
            CloseHandle(thread);
        }
        else
        {
            // Without the thread the hook never goes in, and every request
            // would give up on it with nothing better to say.
            const DWORD lastError = GetLastError();
            std::lock_guard lock(g_hookErrorMutex);
            g_hookError = "The payload could not start the thread that installs its hooks. Error: " +
                          std::to_string(lastError);
        }
    }

    return TRUE;
}
