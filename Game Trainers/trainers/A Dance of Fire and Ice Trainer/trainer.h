// trainer.h
#pragma once

#include "MonoBase.h"

class Trainer : public MonoBase
{
public:
    Trainer() : MonoBase(L"A Dance of Fire and Ice.exe") {} // x64
    ~Trainer() override = default;

    bool toggleAutoPlay(bool enable, std::string &message)
    {
        return invokeCheat("ToggleAutoPlay", {enable}, message);
    }

    bool toggleGodMode(bool enable, std::string &message)
    {
        return invokeCheat("ToggleGodMode", {enable}, message);
    }

    bool setGameSpeedMultiplier(bool enable, float value, std::string &message)
    {
        return invokeCheat("SetGameSpeedMultiplier", {enable, value}, message);
    }

    bool finishLevel(std::string &message)
    {
        return invokeCheat("FinishLevel", message);
    }

    bool finishLevelPerfectly(std::string &message)
    {
        return invokeCheat("FinishLevelPerfectly", message);
    }
};
