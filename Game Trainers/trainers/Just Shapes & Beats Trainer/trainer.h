// trainer.h
#pragma once

#include "Il2CppBase.h"

class Trainer : public Il2CppBase
{
public:
    Trainer() : Il2CppBase(L"JSB.exe") {} // x64
    ~Trainer() override = default;

    bool godMode(bool enable, std::string &message)
    {
        return invokeCheat("GodMode", enable, message);
    }

    bool addBeatPoints(int beatPoints, std::string &message)
    {
        return invokeCheat("AddBeatPoints", beatPoints, message);
    }

    bool finishLevel(std::string &message)
    {
        return invokeCheat("FinishLevel", message);
    }
};