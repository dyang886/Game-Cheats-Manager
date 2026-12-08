#pragma once

#include "UEBase.h"

#include <iostream>
#include <string>

// Each argument struct mirrors the one of the same name in UE.cpp, which
// receives it byte for byte as its thread parameter.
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

class Trainer : public UEBase
{
public:
    Trainer() : UEBase(L"CrabChampions-Win64-Shipping.exe") {}
    ~Trainer() override = default;

    bool setCrystals(int value, std::string &message)
    {
        return invokeCheat("SetCrystals", value, message);
    }

    bool setKeys(int value, std::string &message)
    {
        return invokeCheat("SetKeys", value, message);
    }

    bool setHealth(bool isEnabled, int value, std::string &message)
    {
        return invokeCheat("SetHealth", ToggleIntArgument{isEnabled ? 1 : 0, value}, message);
    }

    bool setMaxHealth(int value, std::string &message)
    {
        return invokeCheat("SetMaxHealth", value, message);
    }

    bool setGodMode(bool isEnabled, std::string &message)
    {
        return invokeCheat("SetGodMode", isEnabled ? 1 : 0, message);
    }

    bool setMovementSpeedMultiplier(bool isEnabled, float value, std::string &message)
    {
        return invokeCheat("SetMovementSpeedMultiplier", ToggleFloatArgument{isEnabled ? 1 : 0, value}, message);
    }

    bool setWeaponDamageMultiplier(bool isEnabled, float value, std::string &message)
    {
        return invokeCheat("SetWeaponDamageMultiplier", ToggleFloatArgument{isEnabled ? 1 : 0, value}, message);
    }

    bool setAbilityDamageMultiplier(bool isEnabled, float value, std::string &message)
    {
        return invokeCheat("SetAbilityDamageMultiplier", ToggleFloatArgument{isEnabled ? 1 : 0, value}, message);
    }

    bool setMeleeDamageMultiplier(bool isEnabled, float value, std::string &message)
    {
        return invokeCheat("SetMeleeDamageMultiplier", ToggleFloatArgument{isEnabled ? 1 : 0, value}, message);
    }

    bool setCriticalHitChanceMultiplier(bool isEnabled, float value, std::string &message)
    {
        return invokeCheat("SetCriticalHitChanceMultiplier", ToggleFloatArgument{isEnabled ? 1 : 0, value}, message);
    }

    bool setCriticalHitDamageMultiplier(bool isEnabled, float value, std::string &message)
    {
        return invokeCheat("SetCriticalHitDamageMultiplier", ToggleFloatArgument{isEnabled ? 1 : 0, value}, message);
    }

    bool setFiringRateMultiplier(bool isEnabled, float value, std::string &message)
    {
        return invokeCheat("SetFiringRateMultiplier", ToggleFloatArgument{isEnabled ? 1 : 0, value}, message);
    }

    bool setReloadTime(bool isEnabled, float value, std::string &message)
    {
        return invokeCheat("SetReloadTime", ToggleFloatArgument{isEnabled ? 1 : 0, value}, message);
    }

    bool setAmmo(bool isEnabled, int value, std::string &message)
    {
        return invokeCheat("SetAmmo", ToggleIntArgument{isEnabled ? 1 : 0, value}, message);
    }

    bool setNoAbilityMeleeCooldown(bool isEnabled, std::string &message)
    {
        return invokeCheat("SetNoAbilityMeleeCooldown", isEnabled ? 1 : 0, message);
    }

    /// "<item id>><type>><name>><rank>" per line, for the Weapon / Ability / Melee List.
    bool getWeaponAbilityMeleeList(std::string &rows, std::string &message)
    {
        return invokeCheat("GetWeaponAbilityMeleeList", message, &rows);
    }

    /// "<rank id>><rank>" per line, for the Rank List.
    bool getRankList(std::string &rows, std::string &message)
    {
        return invokeCheat("GetRankList", message, &rows);
    }

    bool setWeaponAbilityMeleeRank(int itemId, int rank, bool applyToAll, std::string &message)
    {
        return invokeCheat("SetWeaponAbilityMeleeRank", WeaponAbilityMeleeRankArgument{itemId, rank, applyToAll ? 1 : 0}, message);
    }

    bool unlockAllWeapons(std::string &message)
    {
        return invokeCheat("UnlockAllWeapons", message);
    }

    bool unlockAllMelee(std::string &message)
    {
        return invokeCheat("UnlockAllMelee", message);
    }

    bool unlockAllAbilities(std::string &message)
    {
        return invokeCheat("UnlockAllAbilities", message);
    }

    bool unlockAllCosmetics(std::string &message)
    {
        return invokeCheat("UnlockAllCosmetics", message);
    }
};
