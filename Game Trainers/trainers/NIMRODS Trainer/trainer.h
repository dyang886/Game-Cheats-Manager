// trainer.h
#pragma once

#include <cstdint>

#include "Il2CppBase.h"

// NIMRODS 0.13.1. Gameplay runs on Unity's ECS, so the payload (IL2CPP.cpp) changes components
// through the game's EntityManager rather than managed fields; every cheat here is a value it holds
// each frame. See the payload for where each one lives.
class Trainer : public Il2CppBase
{
public:
    Trainer() : Il2CppBase(L"NIMRODS.exe") {} // x64
    ~Trainer() override = default;

    /// The game's own invulnerability, held on: damage stops before it reaches shields or health,
    /// while enemies go on attacking. Health is kept full as well.
    bool toggleGodMode(bool enable, std::string &message)
    {
        return invokeCheat("GodMode", {enable}, message);
    }

    /// Health held at the value, no higher than the hero's maximum.
    bool setHealth(bool enable, int value, std::string &message)
    {
        return invokeCheat("SetHealth", {enable, value}, message);
    }

    /// The hero walks through terrain - walls, trenches, mushrooms - and enemies alike; only the edge
    /// of the map still stops it.
    bool toggleNoClip(bool enable, std::string &message)
    {
        return invokeCheat("NoClip", {enable}, message);
    }

    /// The gun in hand keeps a full magazine and reloads instantly should it run dry within a frame.
    bool toggleInfiniteAmmo(bool enable, std::string &message)
    {
        return invokeCheat("InfiniteAmmo", {enable}, message);
    }

    /// Every ability - the character's and the underbarrel's - stays at full charges.
    bool toggleNoAbilityRecharge(bool enable, std::string &message)
    {
        return invokeCheat("NoAbilityRecharge", {enable}, message);
    }

    /// The upgrade screen's Reroll and Banish cost nothing: the count stays where it was, and one
    /// already used up still shows one, so its button stays.
    bool toggleInfiniteRerolls(bool enable, std::string &message)
    {
        return invokeCheat("InfiniteRerolls", {enable}, message);
    }

    bool toggleInfiniteBanishes(bool enable, std::string &message)
    {
        return invokeCheat("InfiniteBanishes", {enable}, message);
    }

    /// A run launched while this is on starts with a copy of a stored gun's whole build, at its own
    /// level: the gun carried up to the deploy console - which drops it on the homeship floor - or
    /// the drone platform's gun when none is carried. The original stays on the ship, so the drone
    /// keeps its gun either way.
    bool toggleStartWithStoredGun(bool enable, std::string &message)
    {
        return invokeCheat("StartWithStoredGun", {enable}, message);
    }

    /// Coins are the currency the game calls Creds.
    bool setCoins(bool enable, int value, std::string &message)
    {
        return invokeCheat("SetCoins", {enable, value}, message);
    }

    bool setNux(bool enable, int value, std::string &message)
    {
        return invokeCheat("SetNux", {enable, value}, message);
    }

    bool setAdamantite(bool enable, int value, std::string &message)
    {
        return invokeCheat("SetAdamantite", {enable, value}, message);
    }

    bool setFirestone(bool enable, int value, std::string &message)
    {
        return invokeCheat("SetFirestone", {enable, value}, message);
    }

    // The multipliers each add one Multiplier modifier to the hero's stats - the game's own buff
    // mechanism - so the Gun Stats screen shows the result, and the game's caps still apply.

    /// Bullet Damage, Auxiliary Damage and melee damage alike.
    bool setDamageMultiplier(bool enable, float value, std::string &message)
    {
        return invokeCheat("DamageMultiplier", {enable, 0, value}, message);
    }

    bool setFireRateMultiplier(bool enable, float value, std::string &message)
    {
        return invokeCheat("FireRateMultiplier", {enable, 0, value}, message);
    }

    bool setBulletCountMultiplier(bool enable, float value, std::string &message)
    {
        return invokeCheat("BulletCountMultiplier", {enable, 0, value}, message);
    }

    bool setBulletSizeMultiplier(bool enable, float value, std::string &message)
    {
        return invokeCheat("BulletSizeMultiplier", {enable, 0, value}, message);
    }

    bool setCritChanceMultiplier(bool enable, float value, std::string &message)
    {
        return invokeCheat("CritChanceMultiplier", {enable, 0, value}, message);
    }

    bool setMoveSpeedMultiplier(bool enable, float value, std::string &message)
    {
        return invokeCheat("MoveSpeedMultiplier", {enable, 0, value}, message);
    }

    bool setVisionRangeMultiplier(bool enable, float value, std::string &message)
    {
        return invokeCheat("VisionRangeMultiplier", {enable, 0, value}, message);
    }

    bool setCollectionRangeMultiplier(bool enable, float value, std::string &message)
    {
        return invokeCheat("CollectionRangeMultiplier", {enable, 0, value}, message);
    }

    bool setXPGainMultiplier(bool enable, float value, std::string &message)
    {
        return invokeCheat("XPGainMultiplier", {enable, 0, value}, message);
    }

    /// Not a stat: every zone filled by standing in it - capture crates, the Havoc fuel cell's
    /// among them, drop zone beacons and upgrade shrine pillars - completes this many times faster.
    bool setCaptureSpeedMultiplier(bool enable, float value, std::string &message)
    {
        return invokeCheat("CaptureSpeedMultiplier", {enable, 0, value}, message);
    }

private:
    /// Mirrors CheatArgs in IL2CPP.cpp, which receives it byte for byte as its thread parameter.
    struct CheatArgs
    {
        int32_t enable = 0;
        int32_t i = 0;
        float f = 0.0f;
    };

    /// Every export answers "OK" or the reason it refused, which is passed on as it is.
    bool invokeCheat(const char *name, CheatArgs args, std::string &message)
    {
        message.clear();

        if (!initializeDllInjection())
            return false;

        const std::string response = invokeMethodReturn(name, args);
        if (response == "OK")
            return true;

        message = response;
        return false;
    }
};
