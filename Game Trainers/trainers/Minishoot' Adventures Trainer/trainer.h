// trainer.h
#pragma once

#include "MonoBase.h"

class Trainer : public MonoBase
{
public:
    Trainer() : MonoBase(L"Minishoot.exe") {} // x64
    ~Trainer() override = default;

    bool toggleGodMode(bool enable, std::string &message)
    {
        return invokeCheat("ToggleGodMode", {enable}, message);
    }

    bool setHealth(bool enable, int value, std::string &message)
    {
        return invokeCheat("SetHealth", {enable, value}, message);
    }

    bool toggleInfiniteEnergy(bool enable, std::string &message)
    {
        return invokeCheat("ToggleInfiniteEnergy", {enable}, message);
    }

    bool setMovementSpeedMultiplier(bool enable, float value, std::string &message)
    {
        return invokeCheat("SetMovementSpeedMultiplier", {enable, value}, message);
    }

    bool setDamageMultiplier(bool enable, float value, std::string &message)
    {
        return invokeCheat("SetDamageMultiplier", {enable, value}, message);
    }

    bool setFireRateMultiplier(bool enable, float value, std::string &message)
    {
        return invokeCheat("SetFireRateMultiplier", {enable, value}, message);
    }

    bool setBulletSpeedMultiplier(bool enable, float value, std::string &message)
    {
        return invokeCheat("SetBulletSpeedMultiplier", {enable, value}, message);
    }

    bool setFireRangeMultiplier(bool enable, float value, std::string &message)
    {
        return invokeCheat("SetFireRangeMultiplier", {enable, value}, message);
    }

    bool setSpiritPowerMultiplier(bool enable, float value, std::string &message)
    {
        return invokeCheat("SetSpiritPowerMultiplier", {enable, value}, message);
    }

    bool toggleFloatOverVoidWater(bool enable, std::string &message)
    {
        return invokeCheat("ToggleFloatOverVoidWater", {enable}, message);
    }

    bool toggleNoPowerCooldown(bool enable, std::string &message)
    {
        return invokeCheat("ToggleNoPowerCooldown", {enable}, message);
    }

    bool setStatsPoints(int value, std::string &message)
    {
        return invokeCheat("SetStatsPoints", {value}, message);
    }

    bool setSuperCrystals(int value, std::string &message)
    {
        return invokeCheat("SetSuperCrystals", {value}, message);
    }
};
