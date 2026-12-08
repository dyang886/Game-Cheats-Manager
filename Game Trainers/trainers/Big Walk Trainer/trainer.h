// trainer.h
#pragma once

#include "Il2CppBase.h"

class Trainer : public Il2CppBase
{
public:
    Trainer() : Il2CppBase(L"Big Walk.exe") {} // x64
    ~Trainer() override = default;

    bool toggleAlwaysDay(bool enable, std::string &message)
    {
        return invokeCheat("ToggleAlwaysDay", enable, message);
    }

    bool toggleNoTripping(bool enable, std::string &message)
    {
        return invokeCheat("ToggleNoTripping", enable, message);
    }

    bool setMovementSpeedMultiplier(bool enable, float value, std::string &message)
    {
        return invokeCheat("SetMovementSpeedMultiplier", MultiplierArgs{enable, value}, message);
    }

    bool setJumpHeightMultiplier(bool enable, float value, std::string &message)
    {
        return invokeCheat("SetJumpHeightMultiplier", MultiplierArgs{enable, value}, message);
    }

private:
    /// Layout must match MultiplierArgs in IL2CPP.cpp
    struct MultiplierArgs
    {
        bool enable;
        float multiplier;
    };
};
