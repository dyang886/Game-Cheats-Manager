#include <Windows.h>
#include <intrin.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdint>
#include <cmath>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <MinHook.h>

#include "NativePayload.h"

#include "SDK/CoreUObject_classes.hpp"
#include "SDK/Engine_classes.hpp"
#include "SDK/CrabChampions_classes.hpp"

namespace
{
    // Each argument struct mirrors the one of the same name in trainer.h,
    // which copies it into the game byte for byte.
    struct ToggleFloatArgument
    {
        int isEnabled;
        float value;
    };

    struct ToggleIntArgument
    {
        int isEnabled;
        int value;
    };

    struct WeaponAbilityMeleeRankArgument
    {
        int itemId;
        int rank;
        int applyToAll;
    };

    struct MovementLayerState
    {
        bool isEnabled = false;
        float multiplier = 1.0f;
        SDK::ACrabPlayerC *characterTarget = nullptr;
        SDK::UCharacterMovementComponent *movementTarget = nullptr;
        float gameBaseWalkSpeed = 0.0f;
        float gameWalkSpeed = 0.0f;
        float gameCrouchedSpeed = 0.0f;
        float lastAppliedBaseWalkSpeed = 0.0f;
        float lastAppliedWalkSpeed = 0.0f;
        float lastAppliedCrouchedSpeed = 0.0f;
        bool hasAppliedValue = false;
    };

    struct GodModeState
    {
        bool isEnabled = false;
        bool isClearing = false;
        int clearStablePasses = 0;
    };

    struct FireRateLayerState
    {
        float gameFireRate = 0.0f;
        float gameFireInterval = 0.0f;
        float gameBurstInterval = 0.0f;
        float lastAppliedFireRate = 0.0f;
        float lastAppliedFireInterval = 0.0f;
        float lastAppliedBurstInterval = 0.0f;
        bool hasAppliedValue = false;
    };

    struct ValueOverrideState
    {
        float gameValue = 0.0f;
        float lastAppliedValue = 0.0f;
        bool hasAppliedValue = false;
    };

    struct AmmoOverrideState
    {
        int gameClipSize = 0;
        int lastAppliedClipSize = 0;
        bool hasAppliedValue = false;
    };

    struct AmmoRefreshState
    {
        SDK::UCrabWeaponDA *weaponData = nullptr;
        int clipSize = 0;
    };

    struct PlayerContext
    {
        SDK::UCrabGI *gameInstance = nullptr;
        SDK::APlayerController *controller = nullptr;
        SDK::ACrabPS *playerState = nullptr;
        SDK::ACrabPlayerC *character = nullptr;
        SDK::UCrabHC *healthComponent = nullptr;
    };

    using ProcessEventFn = void(__fastcall *)(const SDK::UObject *, SDK::UFunction *, void *);
    using PlayerStatGetterFn = float(__fastcall *)(SDK::ACrabPS *);
    using ControllerStatGetterFn = float(__fastcall *)(SDK::APlayerController *);
    using FinalizeDamageInfoFn = void(__fastcall *)(
        SDK::ACrabPS *,
        SDK::FCrabDamageInfo *);
    using SetInvulnerableFn = void(__fastcall *)(SDK::ACrabC *, bool);
    using MeleeInputFn = void(__fastcall *)(SDK::ACrabPlayerC *);

    // Game-specific native offsets
    // Crab Champions Steam build 26671791, V2470 (UE 4.27). These native
    // routines supply final stat values, finalize outgoing damage, and control
    // the remaining features which cannot be implemented through reflected
    // APIs. The inventory's stats panel (0xD41600) calls the five getters in
    // the order of its stat rows, each just before setting that row's text.
    constexpr std::uintptr_t kWeaponDamageGetterRva = 0x00D08090;
    constexpr std::uintptr_t kAbilityDamageGetterRva = 0x00D04420;
    constexpr std::uintptr_t kMeleeDamageGetterRva = 0x00CF6830;
    constexpr std::uintptr_t kCriticalHitChanceGetterRva = 0x00D04E90;
    constexpr std::uintptr_t kCriticalHitDamageGetterRva = 0x00D04FD0;
    constexpr std::uintptr_t kFinalizeDamageInfoRva = 0x00D02FC0;
    constexpr std::uintptr_t kAbilityDamageStatsReturnRva = 0x00D418A3;
    constexpr std::uintptr_t kSetInvulnerableRva = 0x00C9B5A0;
    constexpr std::uintptr_t kMeleeInputRva = 0x00CF72C0;
    // ACrabWeapon::GetFireRate reads the first private runtime value, which is
    // why changing only it updates the Attributes panel. Native firing waits
    // on the two following reciprocal intervals: the normal shot interval and
    // the intra-burst interval. Perks and ranks are already folded into all
    // three values before they reach the live weapon actor.
    constexpr std::size_t kCurrentWeaponFireRateOffset = 0x02C8;
    constexpr std::size_t kCurrentWeaponFireIntervalOffset = 0x02CC;
    constexpr std::size_t kCurrentWeaponBurstIntervalOffset = 0x02D0;
    // Native melee input checks this private ACrabPlayerC float before starting
    // an attack, then repopulates it from the data asset and perk modifiers.
    // The float before it is the time of the last attack, not a cooldown.
    constexpr std::size_t kCurrentMeleeCooldownOffset = 0x0A44;
    constexpr ULONGLONG kMeleeReleaseGapMilliseconds = 120;
    constexpr int kGodModeClearStablePasses = 30;

    // Refusals the trainer predicts. Each is a translations.json key, so the
    // user reads it in the trainer's language; any other reason a request
    // gives is shown as it is.
    const char *const kNotInWorld = "Please enter the lobby or a run first.";
    const char *const kNegativeValue = "The value cannot be negative.";
    const char *const kMultiplierNotPositive = "The multiplier must be greater than 0.";
    const char *const kNoWeapon = "Your crab has no weapon equipped.";
    const char *const kNoAbilityOrMelee = "Your crab has no ability or melee equipped.";
    const char *const kNoRankedItems = "No weapon, ability or melee ranks were found in your save.";
    const char *const kItemNotInList = "This item ID is not in the Weapon / Ability / Melee List.";
    const char *const kRankNotInList = "This rank ID is not in the Rank List.";
    // The hooks cannot go in before the game has created its world.
    const char *const kGameStillLoading =
        "The game did not respond in time. Try again once it has finished loading.";

    // Hook and request state
    std::atomic_bool g_hookReady = false;
    // Why the last attempt to install the hooks failed. A request that finds
    // the hooks still missing refuses with it.
    std::mutex g_hookErrorMutex;
    std::string g_hookError;
    ProcessEventFn g_originalProcessEvent = nullptr;
    PlayerStatGetterFn g_originalWeaponDamageGetter = nullptr;
    PlayerStatGetterFn g_originalAbilityDamageGetter = nullptr;
    ControllerStatGetterFn g_originalMeleeDamageGetter = nullptr;
    PlayerStatGetterFn g_originalCriticalHitChanceGetter = nullptr;
    PlayerStatGetterFn g_originalCriticalHitDamageGetter = nullptr;
    FinalizeDamageInfoFn g_originalFinalizeDamageInfo = nullptr;
    SetInvulnerableFn g_setInvulnerable = nullptr;
    MeleeInputFn g_originalMeleeInput = nullptr;
    std::atomic_bool g_isWeaponDamageEnabled = false;
    std::atomic<float> g_weaponDamageMultiplier = 1.0f;
    std::atomic_bool g_isAbilityDamageEnabled = false;
    std::atomic<float> g_abilityDamageMultiplier = 1.0f;
    std::atomic_bool g_isMeleeDamageEnabled = false;
    std::atomic<float> g_meleeDamageMultiplier = 1.0f;
    std::atomic_bool g_isCriticalHitChanceEnabled = false;
    std::atomic<float> g_criticalHitChanceMultiplier = 1.0f;
    std::atomic_bool g_isCriticalHitDamageEnabled = false;
    std::atomic<float> g_criticalHitDamageMultiplier = 1.0f;
    // ProcessEvent runs inside itself whenever a cheat calls into the game.
    thread_local bool g_isProcessingRequest = false;

    // Active session cheats
    std::atomic_bool g_isHealthLockEnabled = false;
    std::atomic<int> g_lockedHealth = 0;
    std::atomic<ULONGLONG> g_lastSessionMaintenance = 0;
    std::atomic_bool g_areCosmeticsUnlocked = false;
    std::recursive_mutex g_sessionCheatMutex;
    GodModeState g_godModeState;
    MovementLayerState g_movementSpeedLayer;
    bool g_isFiringRateEnabled = false;
    float g_firingRateMultiplier = 1.0f;
    std::unordered_map<SDK::ACrabWeapon *, FireRateLayerState> g_fireRateLayers;
    bool g_isReloadTimeEnabled = false;
    float g_reloadTimeValue = 0.0f;
    std::unordered_map<SDK::UCrabWeaponDA *, ValueOverrideState> g_reloadTimeOverrides;
    bool g_isAmmoEnabled = false;
    int g_ammoValue = 0;
    std::unordered_map<SDK::UCrabWeaponDA *, AmmoOverrideState> g_ammoOverrides;
    std::unordered_map<SDK::ACrabWeapon *, AmmoRefreshState> g_ammoRefreshStates;
    bool g_isNoAbilityMeleeCooldownEnabled = false;
    std::unordered_map<SDK::UCrabAbilityDA *, ValueOverrideState> g_abilityCooldownOverrides;
    SDK::ACrabPlayerC *g_lastMeleeInputCharacter = nullptr;
    bool g_meleeInputLatched = false;
    ULONGLONG g_lastMeleeInputAt = 0;

    // Unreal context and common validation
    SDK::UWorld *GetWorld()
    {
        const std::uintptr_t imageBase =
            reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
        if (!imageBase)
            return nullptr;

        return *reinterpret_cast<SDK::UWorld **>(imageBase + SDK::Offsets::GWorld);
    }

    PlayerContext ResolvePlayerContext()
    {
        PlayerContext context{};
        SDK::UWorld *world = GetWorld();
        if (!world || !world->OwningGameInstance)
            return {};

        SDK::UGameInstance *baseGameInstance = world->OwningGameInstance;
        if (baseGameInstance->IsA(SDK::UCrabGI::StaticClass()))
            context.gameInstance = static_cast<SDK::UCrabGI *>(baseGameInstance);

        if (baseGameInstance->LocalPlayers.Num() <= 0 || !baseGameInstance->LocalPlayers[0])
            return {};

        context.controller = baseGameInstance->LocalPlayers[0]->PlayerController;
        if (!context.controller || !context.controller->PlayerState)
            return {};

        if (!context.controller->PlayerState->IsA(SDK::ACrabPS::StaticClass()))
            return {};

        context.playerState = static_cast<SDK::ACrabPS *>(context.controller->PlayerState);

        SDK::APawn *pawn = context.controller->AcknowledgedPawn;
        if (pawn && pawn->IsA(SDK::ACrabPlayerC::StaticClass()))
        {
            context.character = static_cast<SDK::ACrabPlayerC *>(pawn);
            context.healthComponent = context.character->HC;
        }

        return context;
    }

    bool NearlyEqual(float left, float right)
    {
        const float scale = (std::max)(1.0f, (std::max)(std::fabs(left), std::fabs(right)));
        return std::fabs(left - right) <= 0.0001f * scale;
    }

    bool IsValidMultiplier(float value, bool allowZero = false)
    {
        return std::isfinite(value) && (allowZero ? value >= 0.0f : value > 0.0f);
    }

    // Why a cheat which needs the crab's health component cannot reach it;
    // empty when it can.
    std::string HealthComponentError(const PlayerContext &context)
    {
        if (!context.playerState || !context.character)
            return kNotInWorld;
        if (!context.healthComponent)
            return "The player's crab has no health component.";
        return {};
    }

    // Why the CrabGI cannot be reached; empty when it can. ResolvePlayerContext
    // drops the game instance along with everything else while there is no
    // player yet.
    std::string GameInstanceError(const PlayerContext &context)
    {
        if (!context.playerState)
            return kNotInWorld;
        if (!context.gameInstance)
            return "The game instance is not a CrabGI.";
        return {};
    }

    // Why the save object holding the account's ranks cannot be reached;
    // empty when it can.
    std::string SaveGameError(const PlayerContext &context)
    {
        std::string error = GameInstanceError(context);
        if (error.empty() && !context.gameInstance->SG)
            error = "The game instance has no save game (CrabSG) loaded.";
        return error;
    }

    // Why ApplyWeaponCheats found no weapon data to apply to.
    const char *NoWeaponError(const PlayerContext &context)
    {
        return context.character ? kNoWeapon : kNotInWorld;
    }

    // Why ApplyNoAbilityMeleeCooldown found no cooldown to clear.
    const char *NoCooldownSourceError(const PlayerContext &context)
    {
        return context.character ? kNoAbilityOrMelee : kNotInWorld;
    }

    // Layered session modifiers
    bool ApplyGodMode(const PlayerContext &context)
    {
        if (!context.character || !g_setInvulnerable)
            return false;

        SDK::ACrabPlayerC *character = context.character;
        g_godModeState.isClearing = false;
        g_godModeState.clearStablePasses = 0;
        g_setInvulnerable(character, true);
        return true;
    }

    void RestoreGodMode(const PlayerContext &context)
    {
        g_godModeState.isEnabled = false;
        g_godModeState.isClearing = context.character && g_setInvulnerable;
        g_godModeState.clearStablePasses = 0;
        if (g_godModeState.isClearing)
            g_setInvulnerable(context.character, false);
    }

    void MaintainGodModeClear(const PlayerContext &context)
    {
        if (!g_godModeState.isClearing || !context.character || !g_setInvulnerable)
            return;

        if (context.character->bIsInvulnerable)
        {
            // A replicated update can arrive after the toggle request. Clear
            // it through the native setter and restart the stability window.
            g_setInvulnerable(context.character, false);
            g_godModeState.clearStablePasses = 0;
            return;
        }

        ++g_godModeState.clearStablePasses;
        if (g_godModeState.clearStablePasses >= kGodModeClearStablePasses)
        {
            g_godModeState.isClearing = false;
            g_godModeState.clearStablePasses = 0;
        }
    }

    bool ApplyMovementSpeedLayer(const PlayerContext &context)
    {
        if (!context.character || !context.character->CharacterMovement)
            return false;

        auto *character = context.character;
        auto *movement = context.character->CharacterMovement;
        if (g_movementSpeedLayer.characterTarget != character ||
            g_movementSpeedLayer.movementTarget != movement ||
            !g_movementSpeedLayer.hasAppliedValue)
        {
            g_movementSpeedLayer.characterTarget = character;
            g_movementSpeedLayer.movementTarget = movement;
            g_movementSpeedLayer.gameBaseWalkSpeed = character->BaseWalkSpeed;
            g_movementSpeedLayer.gameWalkSpeed = movement->MaxWalkSpeed;
            g_movementSpeedLayer.gameCrouchedSpeed = movement->MaxWalkSpeedCrouched;
        }
        else
        {
            const bool baseSpeedWasLayered = NearlyEqual(
                character->BaseWalkSpeed,
                g_movementSpeedLayer.lastAppliedBaseWalkSpeed);
            if (!baseSpeedWasLayered)
                g_movementSpeedLayer.gameBaseWalkSpeed = character->BaseWalkSpeed;

            // BaseWalkSpeed is the game's authoritative grounded-speed input.
            // MaxWalkSpeed is also maintained for immediate and airborne
            // movement. If the game recalculates the component while the base
            // field is layered, divide our layer back out before composing it
            // again so native perks and ranks remain additive.
            if (!NearlyEqual(movement->MaxWalkSpeed, g_movementSpeedLayer.lastAppliedWalkSpeed))
            {
                float gameWalkSpeed = movement->MaxWalkSpeed;
                if (baseSpeedWasLayered)
                    gameWalkSpeed /= g_movementSpeedLayer.multiplier;
                g_movementSpeedLayer.gameWalkSpeed = gameWalkSpeed;
            }
            if (!NearlyEqual(movement->MaxWalkSpeedCrouched, g_movementSpeedLayer.lastAppliedCrouchedSpeed))
            {
                float gameCrouchedSpeed = movement->MaxWalkSpeedCrouched;
                if (baseSpeedWasLayered)
                    gameCrouchedSpeed /= g_movementSpeedLayer.multiplier;
                g_movementSpeedLayer.gameCrouchedSpeed = gameCrouchedSpeed;
            }
        }

        const float baseWalkSpeed =
            g_movementSpeedLayer.gameBaseWalkSpeed * g_movementSpeedLayer.multiplier;
        const float walkSpeed =
            g_movementSpeedLayer.gameWalkSpeed * g_movementSpeedLayer.multiplier;
        const float crouchedSpeed =
            g_movementSpeedLayer.gameCrouchedSpeed * g_movementSpeedLayer.multiplier;
        character->BaseWalkSpeed = baseWalkSpeed;
        movement->MaxWalkSpeed = walkSpeed;
        movement->MaxWalkSpeedCrouched = crouchedSpeed;
        g_movementSpeedLayer.lastAppliedBaseWalkSpeed = baseWalkSpeed;
        g_movementSpeedLayer.lastAppliedWalkSpeed = walkSpeed;
        g_movementSpeedLayer.lastAppliedCrouchedSpeed = crouchedSpeed;
        g_movementSpeedLayer.hasAppliedValue = true;
        return true;
    }

    void RestoreMovementSpeedLayer(const PlayerContext &context)
    {
        if (context.character && context.character->CharacterMovement &&
            context.character == g_movementSpeedLayer.characterTarget &&
            context.character->CharacterMovement == g_movementSpeedLayer.movementTarget &&
            g_movementSpeedLayer.hasAppliedValue)
        {
            auto *movement = context.character->CharacterMovement;
            if (NearlyEqual(
                    context.character->BaseWalkSpeed,
                    g_movementSpeedLayer.lastAppliedBaseWalkSpeed))
            {
                context.character->BaseWalkSpeed = g_movementSpeedLayer.gameBaseWalkSpeed;
            }
            if (NearlyEqual(movement->MaxWalkSpeed, g_movementSpeedLayer.lastAppliedWalkSpeed))
                movement->MaxWalkSpeed = g_movementSpeedLayer.gameWalkSpeed;
            if (NearlyEqual(movement->MaxWalkSpeedCrouched, g_movementSpeedLayer.lastAppliedCrouchedSpeed))
                movement->MaxWalkSpeedCrouched = g_movementSpeedLayer.gameCrouchedSpeed;
        }
        g_movementSpeedLayer = {};
    }

    float &GetWeaponRuntimeFloat(
        SDK::ACrabWeapon *weapon,
        std::size_t offset)
    {
        return *reinterpret_cast<float *>(
            reinterpret_cast<std::uint8_t *>(weapon) + offset);
    }

    void ApplyFiringRateLayer(SDK::ACrabWeapon *weapon)
    {
        if (!weapon || !g_isFiringRateEnabled)
            return;

        float &currentFireRate =
            GetWeaponRuntimeFloat(weapon, kCurrentWeaponFireRateOffset);
        float &currentFireInterval =
            GetWeaponRuntimeFloat(weapon, kCurrentWeaponFireIntervalOffset);
        float &currentBurstInterval =
            GetWeaponRuntimeFloat(weapon, kCurrentWeaponBurstIntervalOffset);
        FireRateLayerState &state = g_fireRateLayers[weapon];
        if (!state.hasAppliedValue)
        {
            state.gameFireRate = currentFireRate;
            state.gameFireInterval = currentFireInterval;
            state.gameBurstInterval = currentBurstInterval;
        }
        else
        {
            // A perk, rank, or other native recalculation can replace any of
            // these results. Treat each replacement as the new game-owned
            // baseline so this remains multiplicative on top of game buffs.
            if (!NearlyEqual(currentFireRate, state.lastAppliedFireRate))
                state.gameFireRate = currentFireRate;
            if (!NearlyEqual(currentFireInterval, state.lastAppliedFireInterval))
                state.gameFireInterval = currentFireInterval;
            if (!NearlyEqual(currentBurstInterval, state.lastAppliedBurstInterval))
                state.gameBurstInterval = currentBurstInterval;
        }

        const float fireRate = state.gameFireRate * g_firingRateMultiplier;
        const float fireInterval = state.gameFireInterval / g_firingRateMultiplier;
        const float burstInterval = state.gameBurstInterval / g_firingRateMultiplier;
        currentFireRate = fireRate;
        currentFireInterval = fireInterval;
        currentBurstInterval = burstInterval;
        state.lastAppliedFireRate = fireRate;
        state.lastAppliedFireInterval = fireInterval;
        state.lastAppliedBurstInterval = burstInterval;
        state.hasAppliedValue = true;
    }

    void RestoreFiringRateLayers(const PlayerContext &context)
    {
        // Weapon actors can be destroyed when swapping weapons or maps. Only
        // dereference actors which are still owned by the current character;
        // stale entries can simply be discarded with their dead actors.
        if (context.character)
        {
            for (SDK::ACrabWeapon *weapon : context.character->Weapons)
            {
                const auto stateIt = g_fireRateLayers.find(weapon);
                if (!weapon || stateIt == g_fireRateLayers.end() ||
                    !stateIt->second.hasAppliedValue)
                {
                    continue;
                }

                float &currentFireRate =
                    GetWeaponRuntimeFloat(weapon, kCurrentWeaponFireRateOffset);
                float &currentFireInterval =
                    GetWeaponRuntimeFloat(weapon, kCurrentWeaponFireIntervalOffset);
                float &currentBurstInterval =
                    GetWeaponRuntimeFloat(weapon, kCurrentWeaponBurstIntervalOffset);
                if (NearlyEqual(currentFireRate, stateIt->second.lastAppliedFireRate))
                    currentFireRate = stateIt->second.gameFireRate;
                if (NearlyEqual(
                        currentFireInterval,
                        stateIt->second.lastAppliedFireInterval))
                {
                    currentFireInterval = stateIt->second.gameFireInterval;
                }
                if (NearlyEqual(
                        currentBurstInterval,
                        stateIt->second.lastAppliedBurstInterval))
                {
                    currentBurstInterval = stateIt->second.gameBurstInterval;
                }
            }
        }
        g_fireRateLayers.clear();
    }

    void ApplyReloadTimeOverride(SDK::UCrabWeaponDA *weaponData)
    {
        if (!weaponData || !g_isReloadTimeEnabled)
            return;

        ValueOverrideState &state = g_reloadTimeOverrides[weaponData];
        if (!state.hasAppliedValue)
            state.gameValue = weaponData->ReloadDuration;
        else if (!NearlyEqual(weaponData->ReloadDuration, state.lastAppliedValue))
            state.gameValue = weaponData->ReloadDuration;

        weaponData->ReloadDuration = g_reloadTimeValue;
        state.lastAppliedValue = g_reloadTimeValue;
        state.hasAppliedValue = true;
    }

    void RestoreReloadTimeOverrides()
    {
        for (auto &[weaponData, state] : g_reloadTimeOverrides)
        {
            if (weaponData && state.hasAppliedValue &&
                NearlyEqual(weaponData->ReloadDuration, state.lastAppliedValue))
            {
                weaponData->ReloadDuration = state.gameValue;
            }
        }
        g_reloadTimeOverrides.clear();
    }

    void ApplyAmmoOverride(SDK::UCrabWeaponDA *weaponData)
    {
        if (!weaponData || !g_isAmmoEnabled)
            return;

        AmmoOverrideState &state = g_ammoOverrides[weaponData];
        if (!state.hasAppliedValue)
            state.gameClipSize = weaponData->BaseClipSize;
        else if (weaponData->BaseClipSize != state.lastAppliedClipSize)
            state.gameClipSize = weaponData->BaseClipSize;

        weaponData->BaseClipSize = g_ammoValue;
        state.lastAppliedClipSize = g_ammoValue;
        state.hasAppliedValue = true;
    }

    void RestoreAmmoOverrides()
    {
        for (auto &[weaponData, state] : g_ammoOverrides)
        {
            if (weaponData && state.hasAppliedValue &&
                weaponData->BaseClipSize == state.lastAppliedClipSize)
            {
                weaponData->BaseClipSize = state.gameClipSize;
            }
        }
        g_ammoOverrides.clear();
    }

    void RefreshWeaponAmmo(const PlayerContext &context)
    {
        if (!context.character)
            return;

        for (SDK::ACrabWeapon *weapon : context.character->Weapons)
        {
            if (!weapon)
                continue;
            weapon->OnRep_WeaponInfo();
            weapon->OnRep_TimesFired();
        }
    }

    bool ApplyWeaponCheats(const PlayerContext &context)
    {
        bool foundWeapon = false;
        auto applyWeaponData = [&](SDK::UCrabWeaponDA *weaponData)
        {
            if (!weaponData)
                return;
            foundWeapon = true;
            ApplyReloadTimeOverride(weaponData);
            ApplyAmmoOverride(weaponData);
        };

        if (context.playerState)
            applyWeaponData(context.playerState->WeaponDA);

        if (context.character)
        {
            for (SDK::ACrabWeapon *weapon : context.character->Weapons)
            {
                if (!weapon)
                    continue;
                ApplyFiringRateLayer(weapon);
                applyWeaponData(weapon->WeaponDA);

                // TimesFired is the replicated shots-consumed counter. Holding
                // it at zero keeps the configured clip full without relying on
                // an unknown native/private ammo offset. Refresh once when the
                // actor or requested clip changes so the HUD sees the new clip
                // immediately, even when TimesFired was already zero.
                if (g_isAmmoEnabled)
                {
                    const auto refreshIt = g_ammoRefreshStates.find(weapon);
                    const bool clipChanged =
                        refreshIt == g_ammoRefreshStates.end() ||
                        refreshIt->second.weaponData != weapon->WeaponDA ||
                        refreshIt->second.clipSize != g_ammoValue;
                    const bool consumedAmmo = weapon->TimesFired != 0;
                    if (consumedAmmo)
                        weapon->TimesFired = 0;

                    if (clipChanged)
                        weapon->OnRep_WeaponInfo();
                    if (clipChanged || consumedAmmo)
                        weapon->OnRep_TimesFired();

                    g_ammoRefreshStates[weapon] = {weapon->WeaponDA, g_ammoValue};
                }
            }

            // Drop state for weapon actors which were replaced. Their memory
            // is no longer safe to touch and the new actor gets a fresh native
            // baseline on the next pass.
            for (auto stateIt = g_fireRateLayers.begin();
                 stateIt != g_fireRateLayers.end();)
            {
                if (!context.character->Weapons.Contains(stateIt->first))
                {
                    stateIt = g_fireRateLayers.erase(stateIt);
                }
                else
                {
                    ++stateIt;
                }
            }
        }
        return foundWeapon;
    }

    void ApplyAbilityCooldownOverride(SDK::UCrabAbilityDA *abilityData)
    {
        if (!abilityData || !g_isNoAbilityMeleeCooldownEnabled)
            return;

        ValueOverrideState &state = g_abilityCooldownOverrides[abilityData];
        if (!state.hasAppliedValue)
            state.gameValue = abilityData->Cooldown;
        else if (!NearlyEqual(abilityData->Cooldown, state.lastAppliedValue))
            state.gameValue = abilityData->Cooldown;

        abilityData->Cooldown = 0.0f;
        state.lastAppliedValue = 0.0f;
        state.hasAppliedValue = true;
    }

    bool ApplyNoAbilityMeleeCooldown(const PlayerContext &context)
    {
        bool foundCooldownSource = false;
        if (context.playerState && context.playerState->AbilityDA)
        {
            ApplyAbilityCooldownOverride(context.playerState->AbilityDA);
            foundCooldownSource = true;
        }
        if (context.playerState && context.playerState->MeleeDA)
            foundCooldownSource = true;
        if (context.playerState)
        {
            for (SDK::FCrabInventoryCooldown &cooldown : context.playerState->InventoryCooldowns)
            {
                if (!cooldown.InventoryDA)
                    continue;

                if (cooldown.InventoryDA->IsA(SDK::UCrabAbilityDA::StaticClass()))
                {
                    cooldown.CurrentCooldown = 0;
                    foundCooldownSource = true;
                }
            }
        }
        if (context.character && context.character->AbilityDA)
        {
            ApplyAbilityCooldownOverride(context.character->AbilityDA);
            foundCooldownSource = true;
        }
        if (context.character && context.character->MeleeDA)
            foundCooldownSource = true;
        return foundCooldownSource;
    }

    void RestoreNoAbilityMeleeCooldown()
    {
        for (auto &[abilityData, state] : g_abilityCooldownOverrides)
        {
            if (abilityData && state.hasAppliedValue &&
                NearlyEqual(abilityData->Cooldown, state.lastAppliedValue))
            {
                abilityData->Cooldown = state.gameValue;
            }
        }
        g_abilityCooldownOverrides.clear();
        g_lastMeleeInputCharacter = nullptr;
        g_meleeInputLatched = false;
        g_lastMeleeInputAt = 0;
    }

    // Each request handler from here on returns why it refused, or an empty
    // string when it succeeded.
    std::string SetGodMode(bool isEnabled)
    {
        PlayerContext context = ResolvePlayerContext();
        std::lock_guard lock(g_sessionCheatMutex);
        if (!isEnabled)
        {
            // Without a crab there is nothing to clear, so switching off never fails.
            RestoreGodMode(context);
            return {};
        }
        if (!context.character)
            return kNotInWorld;

        g_godModeState.isEnabled = true;
        if (ApplyGodMode(context))
            return {};

        // The character was found above, so only the native setter is missing.
        RestoreGodMode(context);
        return "The game's SetInvulnerable function was not resolved.";
    }

    std::string SetMovementSpeedMultiplier(bool isEnabled, float multiplier)
    {
        PlayerContext context = ResolvePlayerContext();
        std::lock_guard lock(g_sessionCheatMutex);
        if (!isEnabled)
        {
            RestoreMovementSpeedLayer(context);
            return {};
        }
        if (!IsValidMultiplier(multiplier))
            return kMultiplierNotPositive;
        if (!context.character)
            return kNotInWorld;
        if (!context.character->CharacterMovement)
            return "The player's crab has no movement component.";

        g_movementSpeedLayer.isEnabled = true;
        g_movementSpeedLayer.multiplier = multiplier;
        if (ApplyMovementSpeedLayer(context))
            return {};

        RestoreMovementSpeedLayer(context);
        return "The player's crab has no movement component.";
    }

    void RefreshPlayerStatUI()
    {
        PlayerContext context = ResolvePlayerContext();
        if (context.controller && context.controller->IsA(SDK::ACrabPC::StaticClass()))
            static_cast<SDK::ACrabPC *>(context.controller)->ClientRefreshPSUI();
    }

    std::string SetStatMultiplier(
        bool isEnabled,
        float multiplier,
        std::atomic_bool &enabledState,
        std::atomic<float> &multiplierState)
    {
        if (isEnabled && !IsValidMultiplier(multiplier, true))
            return kNegativeValue;

        multiplierState.store(isEnabled ? multiplier : 1.0f);
        enabledState.store(isEnabled);
        RefreshPlayerStatUI();
        return {};
    }

    std::string SetWeaponDamageMultiplier(bool isEnabled, float multiplier)
    {
        return SetStatMultiplier(
            isEnabled,
            multiplier,
            g_isWeaponDamageEnabled,
            g_weaponDamageMultiplier);
    }

    std::string SetAbilityDamageMultiplier(bool isEnabled, float multiplier)
    {
        return SetStatMultiplier(
            isEnabled,
            multiplier,
            g_isAbilityDamageEnabled,
            g_abilityDamageMultiplier);
    }

    std::string SetMeleeDamageMultiplier(bool isEnabled, float multiplier)
    {
        return SetStatMultiplier(
            isEnabled,
            multiplier,
            g_isMeleeDamageEnabled,
            g_meleeDamageMultiplier);
    }

    std::string SetCriticalHitChanceMultiplier(bool isEnabled, float multiplier)
    {
        return SetStatMultiplier(
            isEnabled,
            multiplier,
            g_isCriticalHitChanceEnabled,
            g_criticalHitChanceMultiplier);
    }

    std::string SetCriticalHitDamageMultiplier(bool isEnabled, float multiplier)
    {
        return SetStatMultiplier(
            isEnabled,
            multiplier,
            g_isCriticalHitDamageEnabled,
            g_criticalHitDamageMultiplier);
    }

    std::string SetFiringRateMultiplier(bool isEnabled, float multiplier)
    {
        PlayerContext context = ResolvePlayerContext();
        std::lock_guard lock(g_sessionCheatMutex);
        if (!isEnabled)
        {
            g_isFiringRateEnabled = false;
            RestoreFiringRateLayers(context);
            RefreshPlayerStatUI();
            return {};
        }
        if (!IsValidMultiplier(multiplier))
            return kMultiplierNotPositive;

        g_firingRateMultiplier = multiplier;
        g_isFiringRateEnabled = true;
        if (ApplyWeaponCheats(context))
        {
            RefreshPlayerStatUI();
            return {};
        }

        g_isFiringRateEnabled = false;
        RestoreFiringRateLayers(context);
        return NoWeaponError(context);
    }

    std::string SetReloadTime(bool isEnabled, float reloadTime)
    {
        PlayerContext context = ResolvePlayerContext();
        std::lock_guard lock(g_sessionCheatMutex);
        if (!isEnabled)
        {
            g_isReloadTimeEnabled = false;
            RestoreReloadTimeOverrides();
            return {};
        }
        if (!std::isfinite(reloadTime) || reloadTime < 0.0f)
            return kNegativeValue;

        g_reloadTimeValue = reloadTime;
        g_isReloadTimeEnabled = true;
        if (ApplyWeaponCheats(context))
            return {};

        g_isReloadTimeEnabled = false;
        RestoreReloadTimeOverrides();
        return NoWeaponError(context);
    }

    std::string SetAmmo(bool isEnabled, int ammo)
    {
        PlayerContext context = ResolvePlayerContext();
        std::lock_guard lock(g_sessionCheatMutex);
        if (!isEnabled)
        {
            g_isAmmoEnabled = false;
            RestoreAmmoOverrides();
            g_ammoRefreshStates.clear();
            RefreshWeaponAmmo(context);
            return {};
        }
        if (ammo < 0)
            return kNegativeValue;

        if (!g_isAmmoEnabled || g_ammoValue != ammo)
            g_ammoRefreshStates.clear();
        g_ammoValue = ammo;
        g_isAmmoEnabled = true;
        if (ApplyWeaponCheats(context))
            return {};

        g_isAmmoEnabled = false;
        RestoreAmmoOverrides();
        g_ammoRefreshStates.clear();
        return NoWeaponError(context);
    }

    std::string SetNoAbilityMeleeCooldown(bool isEnabled)
    {
        PlayerContext context = ResolvePlayerContext();
        std::lock_guard lock(g_sessionCheatMutex);
        if (!isEnabled)
        {
            g_isNoAbilityMeleeCooldownEnabled = false;
            RestoreNoAbilityMeleeCooldown();
            return {};
        }

        g_isNoAbilityMeleeCooldownEnabled = true;
        if (ApplyNoAbilityMeleeCooldown(context))
            return {};

        g_isNoAbilityMeleeCooldownEnabled = false;
        RestoreNoAbilityMeleeCooldown();
        return NoCooldownSourceError(context);
    }

    // Persistent weapon, ability, and melee ranks
    SDK::UEnum *GetCrabRankEnum()
    {
        return SDK::UObject::FindObjectFast<SDK::UEnum>(
            "ECrabRank",
            SDK::EClassCastFlags::Enum);
    }

    std::string GetRankName(SDK::UEnum *rankEnum, SDK::ECrabRank rank)
    {
        if (!rankEnum)
            return {};

        const auto rankValue = static_cast<SDK::int64>(rank);
        for (const auto &entry : rankEnum->Names)
        {
            if (entry.Value() != rankValue)
                continue;

            std::string name = entry.Key().ToString();
            const std::size_t separator = name.rfind("::");
            if (separator != std::string::npos)
                name.erase(0, separator + 2);
            return name;
        }

        return {};
    }

    const char *GetRankablePickupTypeName(SDK::ECrabPickupType pickupType)
    {
        switch (pickupType)
        {
        case SDK::ECrabPickupType::Weapon:
            return "Weapon";
        case SDK::ECrabPickupType::Ability:
            return "Ability";
        case SDK::ECrabPickupType::Melee:
            return "Melee";
        default:
            return nullptr;
        }
    }

    // Writes "<item id>><type>><name>><rank>" per line into list.
    std::string WriteWeaponAbilityMeleeList(std::string &list)
    {
        list.clear();

        PlayerContext context = ResolvePlayerContext();
        const std::string saveGameError = SaveGameError(context);
        if (!saveGameError.empty())
            return saveGameError;

        SDK::UEnum *rankEnum = GetCrabRankEnum();
        if (!rankEnum)
            return "The game's ECrabRank enum was not found.";

        bool foundItem = false;
        auto &rankedWeapons = context.gameInstance->SG->RankedWeapons;
        for (int index = 0; index < rankedWeapons.Num(); ++index)
        {
            const SDK::FCrabRankedWeapon &entry = rankedWeapons[index];
            if (!entry.Weapon)
                continue;

            const char *typeName = GetRankablePickupTypeName(entry.Weapon->PickupType);
            if (!typeName)
                continue;

            std::string itemName = entry.Weapon->Name_0.ToString();
            for (char &character : itemName)
            {
                if (character == '>' || character == '\r' || character == '\n')
                    character = ' ';
            }

            const std::string rankName = GetRankName(rankEnum, entry.Rank);
            if (rankName.empty())
                continue;

            list += std::to_string(index);
            list += '>';
            list += typeName;
            list += '>';
            list += itemName;
            list += '>';
            list += rankName;
            list += '\n';
            foundItem = true;
        }

        return foundItem ? std::string() : kNoRankedItems;
    }

    // Writes "<rank value>><rank name>" per line into list.
    std::string WriteRankList(std::string &list)
    {
        list.clear();

        SDK::UEnum *rankEnum = GetCrabRankEnum();
        if (!rankEnum)
            return "The game's ECrabRank enum was not found.";

        for (int rankValue = static_cast<int>(SDK::ECrabRank::Bronze);
             rankValue <= static_cast<int>(SDK::ECrabRank::Prismatic);
             ++rankValue)
        {
            const std::string rankName = GetRankName(
                rankEnum,
                static_cast<SDK::ECrabRank>(rankValue));
            if (rankName.empty())
            {
                list.clear();
                return "The game's ECrabRank enum has no name for rank " +
                       std::to_string(rankValue) + ".";
            }

            list += std::to_string(rankValue);
            list += '>';
            list += rankName;
            list += '\n';
        }

        return {};
    }

    std::string SetWeaponAbilityMeleeRank(int itemId, int rankValue, bool applyToAll)
    {
        if (rankValue < static_cast<int>(SDK::ECrabRank::Bronze) ||
            rankValue > static_cast<int>(SDK::ECrabRank::Prismatic))
        {
            return kRankNotInList;
        }

        PlayerContext context = ResolvePlayerContext();
        const std::string saveGameError = SaveGameError(context);
        if (!saveGameError.empty())
            return saveGameError;

        auto *saveGame = context.gameInstance->SG;
        auto &rankedWeapons = saveGame->RankedWeapons;
        const SDK::ECrabRank rank = static_cast<SDK::ECrabRank>(rankValue);
        std::vector<std::pair<SDK::FCrabRankedWeapon *, SDK::ECrabRank>> previousRanks;

        auto applyRank = [&](SDK::FCrabRankedWeapon &entry)
        {
            if (!entry.Weapon || !GetRankablePickupTypeName(entry.Weapon->PickupType))
                return false;
            previousRanks.emplace_back(&entry, entry.Rank);
            entry.Rank = rank;
            return true;
        };

        if (applyToAll)
        {
            previousRanks.reserve(rankedWeapons.Num());
            for (SDK::FCrabRankedWeapon &entry : rankedWeapons)
                applyRank(entry);
        }
        else
        {
            // The list leaves out every entry applyRank refuses, so an id it
            // refuses was never offered there.
            if (!rankedWeapons.IsValidIndex(itemId) || !applyRank(rankedWeapons[itemId]))
                return kItemNotInList;
        }

        if (previousRanks.empty())
            return kNoRankedItems;

        // RankedWeapons is the account-progression array. Persist the modified
        // live save object synchronously on the game thread to the game's slot.
        if (SDK::UGameplayStatics::SaveGameToSlot(
                saveGame,
                SDK::FString(L"SaveSlot"),
                0))
            return {};

        // Do not leave an unsaved mutation behind if serialization failed.
        for (const auto &[entry, previousRank] : previousRanks)
            entry->Rank = previousRank;
        return "The game could not write the new ranks to its save slot, so they were put back.";
    }

    // One-shot player values and session unlocks
    std::string SetCrystals(int value)
    {
        if (value < 0)
            return kNegativeValue;

        PlayerContext context = ResolvePlayerContext();
        if (!context.playerState)
            return kNotInWorld;

        const std::uint32_t crystals = static_cast<std::uint32_t>(value);
        context.playerState->Crystals = crystals;

        // Keep a pending run autosave consistent with the live player state.
        if (context.gameInstance && context.gameInstance->SG)
            context.gameInstance->SG->AutoSave.Crystals = crystals;

        context.playerState->OnRep_Crystals();
        return {};
    }

    std::string SetKeys(int value)
    {
        if (value < 0)
            return kNegativeValue;

        PlayerContext context = ResolvePlayerContext();
        if (!context.playerState)
            return kNotInWorld;

        // This is the game's reflected, reliable server RPC for refreshing the
        // account rank, level, and key balance. Preserve the first two values.
        context.playerState->ServerRefreshAccount(
            context.playerState->AccountRank,
            context.playerState->AccountLevel,
            value);

        // Apply the local mirror immediately so the UI does not need to wait for
        // a replication round trip. The save-game object is what the game uses
        // when it next persists account data.
        context.playerState->Keys = value;
        if (context.gameInstance && context.gameInstance->SG)
            context.gameInstance->SG->Keys = value;

        context.playerState->OnRep_Keys();
        return {};
    }

    std::string SetCurrentHealth(int value)
    {
        if (value < 0)
            return kNegativeValue;

        PlayerContext context = ResolvePlayerContext();
        const std::string healthError = HealthComponentError(context);
        if (!healthError.empty())
            return healthError;

        const float desiredHealth = static_cast<float>(value);
        SDK::FCrabHealthInfo &health = context.healthComponent->HealthInfo;

        health.PreviousHealth = health.CurrentHealth;
        health.CurrentHealth = desiredHealth;

        // CrabPS contains a transient replicated mirror used by UI elements.
        // Do not touch CrabSG here: the lock is deliberately limited to the
        // current live run and must not alter saved health data.
        context.playerState->HealthInfo = health;
        context.healthComponent->OnRep_HealthInfo();
        return {};
    }

    std::string SetHealth(bool isEnabled, int value)
    {
        if (!isEnabled)
        {
            g_isHealthLockEnabled.store(false);
            return {};
        }

        if (value < 0)
            return kNegativeValue;
        const std::string healthError = SetCurrentHealth(value);
        if (!healthError.empty())
            return healthError;

        g_lockedHealth.store(value);
        g_lastSessionMaintenance.store(GetTickCount64());
        g_isHealthLockEnabled.store(true);
        return {};
    }

    std::string SetMaxHealth(int value)
    {
        if (value < 0)
            return kNegativeValue;

        PlayerContext context = ResolvePlayerContext();
        const std::string healthError = HealthComponentError(context);
        if (!healthError.empty())
            return healthError;

        const float desiredMaxHealth = static_cast<float>(value);
        const float currentMaxHealthMultiplier = context.playerState->MaxHealthMultiplier;
        const float effectiveMaxHealthMultiplier =
            std::isfinite(currentMaxHealthMultiplier) &&
                    std::fabs(currentMaxHealthMultiplier) > 0.0001f
                ? currentMaxHealthMultiplier
                : 1.0f;
        const float authoritativeBaseHealth =
            desiredMaxHealth / effectiveMaxHealthMultiplier;

        // Damage handling rebuilds CurrentMaxHealth from these authoritative
        // base values. Keep the game's existing multiplier intact so perks and
        // other legitimate max-health bonuses still stack on top of this base.
        context.playerState->BaseMaxHealth = authoritativeBaseHealth;
        context.playerState->MaxHealthMultiplier = effectiveMaxHealthMultiplier;
        context.healthComponent->BaseMaxHealth = authoritativeBaseHealth;

        SDK::FCrabHealthInfo &health = context.healthComponent->HealthInfo;
        health.PreviousMaxHealth = health.CurrentMaxHealth;
        health.CurrentMaxHealth = desiredMaxHealth;

        // Keep both the replicated mirror and the current-run autosave source
        // synchronized. CurrentHealth remains independent except for clamping
        // an otherwise invalid value above the newly selected maximum.
        if (health.CurrentHealth > desiredMaxHealth)
        {
            health.PreviousHealth = health.CurrentHealth;
            health.CurrentHealth = desiredMaxHealth;
        }
        context.playerState->HealthInfo = health;
        if (context.gameInstance && context.gameInstance->SG)
        {
            auto &autoSave = context.gameInstance->SG->AutoSave;
            autoSave.BaseMaxHealth = authoritativeBaseHealth;
            autoSave.MaxHealthMultiplier = effectiveMaxHealthMultiplier;
            autoSave.HealthInfo = health;
        }
        context.healthComponent->OnRep_HealthInfo();
        return {};
    }

    template <typename PickupType>
    int UnlockPickupArray(SDK::TArray<PickupType *> &pickups)
    {
        int unlockedCount = 0;
        for (PickupType *pickup : pickups)
        {
            if (!pickup)
                continue;

            pickup->bRequiresUnlock = false;
            ++unlockedCount;
        }
        return unlockedCount;
    }

    // When nothing of the category is found, the reason names it as what.
    template <typename PickupType>
    std::string UnlockPickupCategory(
        SDK::TArray<PickupType *> SDK::UCrabSpawnablesDA::*category,
        const char *what)
    {
        int unlockedCount = 0;
        SDK::UClass *spawnablesClass = SDK::UCrabSpawnablesDA::StaticClass();

        // SpawnablesDA owns the complete loadout lists and keeps all referenced
        // data assets loaded. Clearing bRequiresUnlock affects only these live
        // asset instances and cannot be serialized into CrabSG.
        for (int index = 0; index < SDK::UObject::GObjects->Num(); ++index)
        {
            SDK::UObject *object = SDK::UObject::GObjects->GetByIndex(index);
            if (!object || !object->IsA(spawnablesClass) || object->IsDefaultObject())
                continue;

            auto *spawnables = static_cast<SDK::UCrabSpawnablesDA *>(object);
            unlockedCount += UnlockPickupArray(spawnables->*category);
        }

        // Fall back to loaded objects if the current map does not own a level
        // manager yet. The loadout menu normally loads the same asset set.
        if (unlockedCount == 0)
        {
            SDK::UClass *pickupClass = PickupType::StaticClass();
            for (int index = 0; index < SDK::UObject::GObjects->Num(); ++index)
            {
                SDK::UObject *object = SDK::UObject::GObjects->GetByIndex(index);
                if (!object || !object->IsA(pickupClass) || object->IsDefaultObject())
                    continue;

                static_cast<PickupType *>(object)->bRequiresUnlock = false;
                ++unlockedCount;
            }
        }

        if (unlockedCount > 0)
            return {};
        return std::string("No ") + what + " were found among the game's loaded data assets.";
    }

    std::string UnlockAllWeapons()
    {
        return UnlockPickupCategory(&SDK::UCrabSpawnablesDA::Weapons, "weapons");
    }

    std::string UnlockAllMelee()
    {
        return UnlockPickupCategory(&SDK::UCrabSpawnablesDA::MeleeWeapons, "melee weapons");
    }

    std::string UnlockAllAbilities()
    {
        return UnlockPickupCategory(&SDK::UCrabSpawnablesDA::Abilities, "abilities");
    }

    void CompleteCosmeticChallenge(SDK::FCrabChallenge &challenge)
    {
        challenge.ChallengeProgress = (std::max)(
            challenge.ChallengeProgress,
            challenge.ChallengeGoal);
        challenge.bChallengeCompleted = true;
    }

    void CompleteLoadedCosmeticSlots()
    {
        SDK::UClass *slotClass = SDK::UCrabCosmeticSlotUI::StaticClass();
        for (int index = 0; index < SDK::UObject::GObjects->Num(); ++index)
        {
            SDK::UObject *object = SDK::UObject::GObjects->GetByIndex(index);
            if (!object || !object->IsA(slotClass) || object->IsDefaultObject())
                continue;

            auto *slot = static_cast<SDK::UCrabCosmeticSlotUI *>(object);
            CompleteCosmeticChallenge(slot->ChallengeToUnlock);
        }
    }

    std::string UnlockAllCosmetics()
    {
        PlayerContext context = ResolvePlayerContext();
        const std::string gameInstanceError = GameInstanceError(context);
        if (!gameInstanceError.empty())
            return gameInstanceError;

        // CrabGI holds the live challenge definitions used to populate the
        // cosmetics menu. CrabSG holds persistent progress and is intentionally
        // not modified.
        for (SDK::FCrabChallenge &challenge : context.gameInstance->Challenges)
            CompleteCosmeticChallenge(challenge);

        CompleteLoadedCosmeticSlots();
        g_areCosmeticsUnlocked.store(true);
        return {};
    }

    // Game-thread maintenance and request dispatch
    void MaintainSessionCheats(const SDK::UObject *eventObject)
    {
        bool hasTimedCheat = g_isHealthLockEnabled.load();
        {
            std::lock_guard lock(g_sessionCheatMutex);
            hasTimedCheat = hasTimedCheat ||
                            g_godModeState.isEnabled ||
                            g_godModeState.isClearing ||
                            g_movementSpeedLayer.isEnabled ||
                            g_isFiringRateEnabled ||
                            g_isReloadTimeEnabled ||
                            g_isAmmoEnabled ||
                            g_isNoAbilityMeleeCooldownEnabled;
        }

        if (hasTimedCheat)
        {
            const ULONGLONG now = GetTickCount64();
            ULONGLONG lastUpdate = g_lastSessionMaintenance.load();
            if (now - lastUpdate >= 16 &&
                g_lastSessionMaintenance.compare_exchange_strong(
                    lastUpdate,
                    now))
            {
                PlayerContext context = ResolvePlayerContext();
                if (g_isHealthLockEnabled.load() && context.healthComponent)
                {
                    const float desiredHealth = static_cast<float>(g_lockedHealth.load());
                    if (context.healthComponent->HealthInfo.CurrentHealth != desiredHealth)
                        SetCurrentHealth(g_lockedHealth.load());
                }

                std::lock_guard lock(g_sessionCheatMutex);
                if (g_godModeState.isEnabled)
                    ApplyGodMode(context);
                else if (g_godModeState.isClearing)
                    MaintainGodModeClear(context);
                if (g_movementSpeedLayer.isEnabled)
                    ApplyMovementSpeedLayer(context);
                if (g_isFiringRateEnabled || g_isReloadTimeEnabled || g_isAmmoEnabled)
                    ApplyWeaponCheats(context);
                if (g_isNoAbilityMeleeCooldownEnabled)
                    ApplyNoAbilityMeleeCooldown(context);
            }
        }

        // Cosmetic slot widgets copy their challenge record. Complete newly
        // constructed copies as they begin receiving events, so the session
        // unlock also applies to menus opened after the trainer button is used.
        if (g_areCosmeticsUnlocked.load() && eventObject &&
            eventObject->IsA(SDK::UCrabCosmeticSlotUI::StaticClass()))
        {
            auto *slot = const_cast<SDK::UCrabCosmeticSlotUI *>(
                static_cast<const SDK::UCrabCosmeticSlotUI *>(eventObject));
            CompleteCosmeticChallenge(slot->ChallengeToUnlock);
        }
    }

    // Native hooks and bridge lifecycle
    float ApplyStatMultiplier(
        float gameValue,
        const std::atomic_bool &enabledState,
        const std::atomic<float> &multiplierState)
    {
        return enabledState.load()
                   ? gameValue * multiplierState.load()
                   : gameValue;
    }

    float __fastcall HookedWeaponDamageGetter(SDK::ACrabPS *playerState)
    {
        const float gameValue = g_originalWeaponDamageGetter
                                    ? g_originalWeaponDamageGetter(playerState)
                                    : 0.0f;
        return ApplyStatMultiplier(
            gameValue,
            g_isWeaponDamageEnabled,
            g_weaponDamageMultiplier);
    }

    float __fastcall HookedAbilityDamageGetter(SDK::ACrabPS *playerState)
    {
        const float gameValue = g_originalAbilityDamageGetter
                                    ? g_originalAbilityDamageGetter(playerState)
                                    : 0.0f;
        const std::uintptr_t imageBase =
            reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
        const bool isStatsPanelCall =
            imageBase &&
            reinterpret_cast<std::uintptr_t>(_ReturnAddress()) ==
                imageBase + kAbilityDamageStatsReturnRva;
        return isStatsPanelCall
                   ? ApplyStatMultiplier(
                         gameValue,
                         g_isAbilityDamageEnabled,
                         g_abilityDamageMultiplier)
                   : gameValue;
    }

    float __fastcall HookedMeleeDamageGetter(SDK::APlayerController *controller)
    {
        const float gameValue = g_originalMeleeDamageGetter
                                    ? g_originalMeleeDamageGetter(controller)
                                    : 0.0f;
        return ApplyStatMultiplier(
            gameValue,
            g_isMeleeDamageEnabled,
            g_meleeDamageMultiplier);
    }

    float __fastcall HookedCriticalHitChanceGetter(SDK::ACrabPS *playerState)
    {
        const float gameValue = g_originalCriticalHitChanceGetter
                                    ? g_originalCriticalHitChanceGetter(playerState)
                                    : 0.0f;
        return ApplyStatMultiplier(
            gameValue,
            g_isCriticalHitChanceEnabled,
            g_criticalHitChanceMultiplier);
    }

    float __fastcall HookedCriticalHitDamageGetter(SDK::ACrabPS *playerState)
    {
        const float gameValue = g_originalCriticalHitDamageGetter
                                    ? g_originalCriticalHitDamageGetter(playerState)
                                    : 0.0f;
        return ApplyStatMultiplier(
            gameValue,
            g_isCriticalHitDamageEnabled,
            g_criticalHitDamageMultiplier);
    }

    void __fastcall HookedFinalizeDamageInfo(
        SDK::ACrabPS *playerState,
        SDK::FCrabDamageInfo *damageInfo)
    {
        if (!g_originalFinalizeDamageInfo)
            return;

        g_originalFinalizeDamageInfo(playerState, damageInfo);
        if (!damageInfo)
            return;

        float trainerMultiplier = 1.0f;
        if (g_isAbilityDamageEnabled.load() &&
            damageInfo->CrabDamageType == SDK::ECrabDamageType::Ability)
        {
            trainerMultiplier *= g_abilityDamageMultiplier.load();
        }

        if (g_isCriticalHitDamageEnabled.load() &&
            damageInfo->DamageTags.Contains(
                SDK::ECrabDamageTagType::CriticalHit))
        {
            trainerMultiplier *= g_criticalHitDamageMultiplier.load();
        }

        damageInfo->Damage *= trainerMultiplier;
    }

    void __fastcall HookedMeleeInput(SDK::ACrabPlayerC *character)
    {
        if (!g_originalMeleeInput || !character)
            return;

        if (!g_isNoAbilityMeleeCooldownEnabled)
        {
            g_lastMeleeInputCharacter = nullptr;
            g_meleeInputLatched = false;
            g_lastMeleeInputAt = 0;
            g_originalMeleeInput(character);
            return;
        }

        const ULONGLONG now = GetTickCount64();
        const bool isNewPress =
            character != g_lastMeleeInputCharacter ||
            !g_meleeInputLatched ||
            now - g_lastMeleeInputAt >= kMeleeReleaseGapMilliseconds;
        g_lastMeleeInputCharacter = character;
        g_lastMeleeInputAt = now;
        if (!isNewPress)
        {
            // The engine samples this input while the button remains held. A
            // zero data-asset cooldown therefore made one press execute the
            // attack several times. Preserve exactly one native call per edge.
            return;
        }

        g_meleeInputLatched = true;
        *reinterpret_cast<float *>(
            reinterpret_cast<std::uint8_t *>(character) +
            kCurrentMeleeCooldownOffset) = 0.0f;
        g_originalMeleeInput(character);
    }

    void __fastcall HookedProcessEvent(const SDK::UObject *object, SDK::UFunction *function, void *parameters)
    {
        if (!g_isProcessingRequest)
        {
            g_isProcessingRequest = true;
            gcm::RunQueued();
            g_isProcessingRequest = false;
        }

        MaintainSessionCheats(object);

        g_originalProcessEvent(object, function, parameters);
    }

    bool CreateAndEnableHook(
        void *target,
        void *detour,
        void **original,
        const char *name,
        std::string &error)
    {
        const MH_STATUS createStatus = MH_CreateHook(target, detour, original);
        if (createStatus != MH_OK && createStatus != MH_ERROR_ALREADY_CREATED)
        {
            error = std::string("Failed to hook the game's ") + name + ": " +
                    MH_StatusToString(createStatus);
            return false;
        }

        const MH_STATUS enableStatus = MH_EnableHook(target);
        if (enableStatus != MH_OK && enableStatus != MH_ERROR_ENABLED)
        {
            error = std::string("Failed to enable the hook on the game's ") + name + ": " +
                    MH_StatusToString(enableStatus);
            return false;
        }
        return true;
    }

    void *GetNativeTarget(std::uintptr_t imageBase, std::uintptr_t rva)
    {
        return reinterpret_cast<void *>(imageBase + rva);
    }

    template <std::size_t Size>
    bool HasExpectedPrologue(
        const void *target,
        const std::uint8_t (&expected)[Size])
    {
        return target && std::memcmp(target, expected, Size) == 0;
    }

    // Names the routine whose code differs from the build the RVAs were taken
    // from, so a game update says which offset went stale.
    template <std::size_t Size>
    bool CheckPrologue(
        const void *target,
        const std::uint8_t (&expected)[Size],
        const char *name,
        std::uintptr_t rva,
        std::string &error)
    {
        if (HasExpectedPrologue(target, expected))
            return true;

        char text[256];
        std::snprintf(
            text,
            sizeof(text),
            "The game's %s (RVA 0x%llX) does not match Steam build 26671791, "
            "the build this trainer supports. The game may have been updated.",
            name,
            static_cast<unsigned long long>(rva));
        error = text;
        return false;
    }

    bool InstallHooks(std::string &error)
    {
        SDK::UWorld *world = GetWorld();
        if (!world)
        {
            error = kGameStillLoading;
            return false;
        }

        void *processEvent = SDK::InSDKUtils::GetVirtualFunction<void *>(
            world,
            SDK::Offsets::ProcessEventIdx);
        if (!processEvent)
        {
            error = "ProcessEvent was not found in the world's virtual table.";
            return false;
        }

        const MH_STATUS initializeStatus = MH_Initialize();
        if (initializeStatus != MH_OK && initializeStatus != MH_ERROR_ALREADY_INITIALIZED)
        {
            error = std::string("Failed to initialize MinHook: ") +
                    MH_StatusToString(initializeStatus);
            return false;
        }

        const std::uintptr_t imageBase =
            reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
        if (!imageBase)
        {
            error = "The game's module base address was not found.";
            return false;
        }

        constexpr std::uint8_t expectedWeaponDamagePrologue[] = {
            0x48, 0x89, 0x6C, 0x24, 0x20, 0x57,
            0x48, 0x81, 0xEC, 0xC0, 0x00, 0x00, 0x00};
        constexpr std::uint8_t expectedAbilityDamagePrologue[] = {
            0x48, 0x8B, 0xC4, 0x53, 0x48, 0x81, 0xEC, 0xA0, 0x00, 0x00, 0x00};
        constexpr std::uint8_t expectedMeleeDamagePrologue[] = {
            0x40, 0x53, 0x48, 0x83, 0xEC, 0x60,
            0x48, 0x8B, 0x99, 0x40, 0x02, 0x00, 0x00};
        constexpr std::uint8_t expectedCriticalChancePrologue[] = {
            0x40, 0x57, 0x48, 0x83, 0xEC, 0x40, 0x0F, 0x29, 0x74, 0x24, 0x30};
        constexpr std::uint8_t expectedCriticalDamagePrologue[] = {
            0x48, 0x89, 0x5C, 0x24, 0x08, 0x57, 0x48, 0x83, 0xEC, 0x40};
        constexpr std::uint8_t expectedFinalizeDamageInfoPrologue[] = {
            0x40, 0x55, 0x53, 0x41, 0x54, 0x41, 0x56,
            0x48, 0x8D, 0xAC, 0x24, 0x78, 0xFF, 0xFF, 0xFF};
        constexpr std::uint8_t expectedSetInvulnerablePrologue[] = {
            0x48, 0x89, 0x5C, 0x24, 0x10, 0x57, 0x48, 0x83, 0xEC, 0x20};
        constexpr std::uint8_t expectedMeleeInputPrologue[] = {
            0x40, 0x55, 0x53, 0x48, 0x8D, 0x6C, 0x24, 0xB1,
            0x48, 0x81, 0xEC, 0xE8, 0x00, 0x00, 0x00};
        void *weaponDamageTarget = GetNativeTarget(imageBase, kWeaponDamageGetterRva);
        void *abilityDamageTarget = GetNativeTarget(imageBase, kAbilityDamageGetterRva);
        void *meleeDamageTarget = GetNativeTarget(imageBase, kMeleeDamageGetterRva);
        void *criticalChanceTarget = GetNativeTarget(imageBase, kCriticalHitChanceGetterRva);
        void *criticalDamageTarget = GetNativeTarget(imageBase, kCriticalHitDamageGetterRva);
        void *finalizeDamageInfoTarget = GetNativeTarget(imageBase, kFinalizeDamageInfoRva);
        void *setInvulnerableTarget = GetNativeTarget(imageBase, kSetInvulnerableRva);
        void *meleeInputTarget = GetNativeTarget(imageBase, kMeleeInputRva);
        if (!CheckPrologue(weaponDamageTarget, expectedWeaponDamagePrologue,
                           "weapon damage getter", kWeaponDamageGetterRva, error) ||
            !CheckPrologue(abilityDamageTarget, expectedAbilityDamagePrologue,
                           "ability damage getter", kAbilityDamageGetterRva, error) ||
            !CheckPrologue(meleeDamageTarget, expectedMeleeDamagePrologue,
                           "melee damage getter", kMeleeDamageGetterRva, error) ||
            !CheckPrologue(criticalChanceTarget, expectedCriticalChancePrologue,
                           "critical hit chance getter", kCriticalHitChanceGetterRva, error) ||
            !CheckPrologue(criticalDamageTarget, expectedCriticalDamagePrologue,
                           "critical hit damage getter", kCriticalHitDamageGetterRva, error) ||
            !CheckPrologue(finalizeDamageInfoTarget, expectedFinalizeDamageInfoPrologue,
                           "damage finalizer", kFinalizeDamageInfoRva, error) ||
            !CheckPrologue(setInvulnerableTarget, expectedSetInvulnerablePrologue,
                           "SetInvulnerable", kSetInvulnerableRva, error) ||
            !CheckPrologue(meleeInputTarget, expectedMeleeInputPrologue,
                           "melee input handler", kMeleeInputRva, error))
        {
            // Do not detour an unknown game build at stale RVAs.
            return false;
        }

        g_setInvulnerable =
            reinterpret_cast<SetInvulnerableFn>(setInvulnerableTarget);

        if (!CreateAndEnableHook(
                weaponDamageTarget,
                reinterpret_cast<void *>(&HookedWeaponDamageGetter),
                reinterpret_cast<void **>(&g_originalWeaponDamageGetter),
                "weapon damage getter",
                error) ||
            !CreateAndEnableHook(
                abilityDamageTarget,
                reinterpret_cast<void *>(&HookedAbilityDamageGetter),
                reinterpret_cast<void **>(&g_originalAbilityDamageGetter),
                "ability damage getter",
                error) ||
            !CreateAndEnableHook(
                meleeDamageTarget,
                reinterpret_cast<void *>(&HookedMeleeDamageGetter),
                reinterpret_cast<void **>(&g_originalMeleeDamageGetter),
                "melee damage getter",
                error) ||
            !CreateAndEnableHook(
                criticalChanceTarget,
                reinterpret_cast<void *>(&HookedCriticalHitChanceGetter),
                reinterpret_cast<void **>(&g_originalCriticalHitChanceGetter),
                "critical hit chance getter",
                error) ||
            !CreateAndEnableHook(
                criticalDamageTarget,
                reinterpret_cast<void *>(&HookedCriticalHitDamageGetter),
                reinterpret_cast<void **>(&g_originalCriticalHitDamageGetter),
                "critical hit damage getter",
                error) ||
            !CreateAndEnableHook(
                finalizeDamageInfoTarget,
                reinterpret_cast<void *>(&HookedFinalizeDamageInfo),
                reinterpret_cast<void **>(&g_originalFinalizeDamageInfo),
                "damage finalizer",
                error) ||
            !CreateAndEnableHook(
                meleeInputTarget,
                reinterpret_cast<void *>(&HookedMeleeInput),
                reinterpret_cast<void **>(&g_originalMeleeInput),
                "melee input handler",
                error) ||
            !CreateAndEnableHook(
                processEvent,
                reinterpret_cast<void *>(&HookedProcessEvent),
                reinterpret_cast<void **>(&g_originalProcessEvent),
                "ProcessEvent",
                error))
        {
            // Takes out the hooks that did go in, so the next attempt finds the
            // game's own code again rather than failing the prologue checks.
            MH_Uninitialize();
            return false;
        }

        g_hookReady.store(true);
        return true;
    }

    // The first call can come right after injection, before InitializeBridge
    // has the hooks in, so it waits a moment for them. Returns why they are
    // not in, or an empty string once they are.
    std::string WaitForHooks()
    {
        const auto hookDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
        while (!g_hookReady.load() &&
               std::chrono::steady_clock::now() < hookDeadline)
            Sleep(20);

        if (g_hookReady.load())
            return "";

        // InitializeBridge keeps retrying in the background; what stopped
        // its last attempt is what stops this request.
        std::lock_guard hookErrorLock(g_hookErrorMutex);
        return g_hookError.empty()
                   ? "The trainer's hooks were not installed within 3 seconds."
                   : g_hookError;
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
}

// Exports (called by the trainer on remote threads; see NativePayload.h)
//
// Every cheat runs on the game thread, from ProcessEvent, through
// gcm::RunCheat(), and answers with an empty string when it succeeded. Each
// export has the name of the cheat it runs, which takes the arguments rather
// than the call - so inside each body, that name is the cheat.

namespace
{
    // Takes Args from the call and runs cheat(args) - or cheat() without
    // Args - on the game thread once the hooks are in.
    template <class Args = void, class Cheat>
    DWORD ServeOnGameThread(LPVOID call, Cheat cheat)
    {
        if constexpr (std::is_void_v<Args>)
        {
            return gcm::Serve(call, [&]() -> std::string
            {
                const std::string error = WaitForHooks();
                return error.empty() ? gcm::RunCheat(cheat) : error;
            });
        }
        else
        {
            return gcm::Serve<Args>(call, [&](const Args &args) -> std::string
            {
                const std::string error = WaitForHooks();
                return error.empty() ? gcm::RunCheat([cheat, args] { return cheat(args); }) : error;
            });
        }
    }

    // What each list read the last time the game thread ran it.
    gcm::Snapshot g_weaponAbilityMeleeList;
    gcm::Snapshot g_rankList;

    // Answers "OK:<rows>", the rows one per line as write put them.
    DWORD ServeList(LPVOID call, gcm::Snapshot &snapshot, std::string (*write)(std::string &))
    {
        return gcm::Serve(call, [&]() -> std::string
        {
            const std::string error = WaitForHooks();
            if (!error.empty())
                return error;

            return gcm::ReadFromGame(snapshot, [write]
            {
                std::string rows;
                const std::string refusal = write(rows);
                return refusal.empty() ? "OK:" + rows : refusal;
            });
        });
    }
}

extern "C" __declspec(dllexport) DWORD WINAPI SetCrystals(LPVOID call)
{
    return ServeOnGameThread<int>(call, [](int value) { return SetCrystals(value); });
}

extern "C" __declspec(dllexport) DWORD WINAPI SetKeys(LPVOID call)
{
    return ServeOnGameThread<int>(call, [](int value) { return SetKeys(value); });
}

extern "C" __declspec(dllexport) DWORD WINAPI SetHealth(LPVOID call)
{
    return ServeOnGameThread<ToggleIntArgument>(
        call, [](const ToggleIntArgument &a) { return SetHealth(a.isEnabled != 0, a.value); });
}

extern "C" __declspec(dllexport) DWORD WINAPI SetMaxHealth(LPVOID call)
{
    return ServeOnGameThread<int>(call, [](int value) { return SetMaxHealth(value); });
}

extern "C" __declspec(dllexport) DWORD WINAPI SetGodMode(LPVOID call)
{
    return ServeOnGameThread<int>(call, [](int isEnabled) { return SetGodMode(isEnabled != 0); });
}

extern "C" __declspec(dllexport) DWORD WINAPI UnlockAllWeapons(LPVOID call)
{
    return ServeOnGameThread(call, [] { return UnlockAllWeapons(); });
}

extern "C" __declspec(dllexport) DWORD WINAPI UnlockAllMelee(LPVOID call)
{
    return ServeOnGameThread(call, [] { return UnlockAllMelee(); });
}

extern "C" __declspec(dllexport) DWORD WINAPI UnlockAllAbilities(LPVOID call)
{
    return ServeOnGameThread(call, [] { return UnlockAllAbilities(); });
}

extern "C" __declspec(dllexport) DWORD WINAPI UnlockAllCosmetics(LPVOID call)
{
    return ServeOnGameThread(call, [] { return UnlockAllCosmetics(); });
}

extern "C" __declspec(dllexport) DWORD WINAPI SetMovementSpeedMultiplier(LPVOID call)
{
    return ServeOnGameThread<ToggleFloatArgument>(
        call, [](const ToggleFloatArgument &a) { return SetMovementSpeedMultiplier(a.isEnabled != 0, a.value); });
}

extern "C" __declspec(dllexport) DWORD WINAPI SetWeaponDamageMultiplier(LPVOID call)
{
    return ServeOnGameThread<ToggleFloatArgument>(
        call, [](const ToggleFloatArgument &a) { return SetWeaponDamageMultiplier(a.isEnabled != 0, a.value); });
}

extern "C" __declspec(dllexport) DWORD WINAPI SetAbilityDamageMultiplier(LPVOID call)
{
    return ServeOnGameThread<ToggleFloatArgument>(
        call, [](const ToggleFloatArgument &a) { return SetAbilityDamageMultiplier(a.isEnabled != 0, a.value); });
}

extern "C" __declspec(dllexport) DWORD WINAPI SetMeleeDamageMultiplier(LPVOID call)
{
    return ServeOnGameThread<ToggleFloatArgument>(
        call, [](const ToggleFloatArgument &a) { return SetMeleeDamageMultiplier(a.isEnabled != 0, a.value); });
}

extern "C" __declspec(dllexport) DWORD WINAPI SetCriticalHitChanceMultiplier(LPVOID call)
{
    return ServeOnGameThread<ToggleFloatArgument>(
        call, [](const ToggleFloatArgument &a) { return SetCriticalHitChanceMultiplier(a.isEnabled != 0, a.value); });
}

extern "C" __declspec(dllexport) DWORD WINAPI SetCriticalHitDamageMultiplier(LPVOID call)
{
    return ServeOnGameThread<ToggleFloatArgument>(
        call, [](const ToggleFloatArgument &a) { return SetCriticalHitDamageMultiplier(a.isEnabled != 0, a.value); });
}

extern "C" __declspec(dllexport) DWORD WINAPI SetFiringRateMultiplier(LPVOID call)
{
    return ServeOnGameThread<ToggleFloatArgument>(
        call, [](const ToggleFloatArgument &a) { return SetFiringRateMultiplier(a.isEnabled != 0, a.value); });
}

extern "C" __declspec(dllexport) DWORD WINAPI SetReloadTime(LPVOID call)
{
    return ServeOnGameThread<ToggleFloatArgument>(
        call, [](const ToggleFloatArgument &a) { return SetReloadTime(a.isEnabled != 0, a.value); });
}

extern "C" __declspec(dllexport) DWORD WINAPI SetAmmo(LPVOID call)
{
    return ServeOnGameThread<ToggleIntArgument>(
        call, [](const ToggleIntArgument &a) { return SetAmmo(a.isEnabled != 0, a.value); });
}

extern "C" __declspec(dllexport) DWORD WINAPI SetNoAbilityMeleeCooldown(LPVOID call)
{
    return ServeOnGameThread<int>(call, [](int isEnabled) { return SetNoAbilityMeleeCooldown(isEnabled != 0); });
}

extern "C" __declspec(dllexport) DWORD WINAPI GetWeaponAbilityMeleeList(LPVOID call)
{
    return ServeList(call, g_weaponAbilityMeleeList, WriteWeaponAbilityMeleeList);
}

extern "C" __declspec(dllexport) DWORD WINAPI GetRankList(LPVOID call)
{
    return ServeList(call, g_rankList, WriteRankList);
}

extern "C" __declspec(dllexport) DWORD WINAPI SetWeaponAbilityMeleeRank(LPVOID call)
{
    return ServeOnGameThread<WeaponAbilityMeleeRankArgument>(
        call, [](const WeaponAbilityMeleeRankArgument &a)
        { return SetWeaponAbilityMeleeRank(a.itemId, a.rank, a.applyToAll != 0); });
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
            // Without the thread the hooks never go in, and every request
            // would give up on them with nothing better to say.
            const DWORD lastError = GetLastError();
            std::lock_guard lock(g_hookErrorMutex);
            g_hookError = "The payload could not start the thread that installs its hooks. Error: " +
                          std::to_string(lastError);
        }
    }

    return TRUE;
}
