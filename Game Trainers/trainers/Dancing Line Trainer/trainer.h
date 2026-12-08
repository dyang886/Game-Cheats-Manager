// trainer.h
#pragma once

#include "Il2CppBase.h"

class Trainer : public Il2CppBase
{
public:
    Trainer() : Il2CppBase(L"Dancing Line.exe") {} // x64
    ~Trainer() override = default;

    bool setStars(int value, std::string &message)
    {
        return invokeCheat("SetStars", value, message);
    }

    bool setNotes(int value, std::string &message)
    {
        return invokeCheat("SetNotes", value, message);
    }

    bool finishLevelPerfectly(std::string &message)
    {
        return invokeCheat("FinishLevelPerfectly", message);
    }

    bool unlockAllSkinsAndDecorations(std::string &message)
    {
        return invokeCheat("UnlockAllSkinsAndDecorations", message);
    }

    bool toggleNoCollision(bool enable, std::string &message)
    {
        return invokeCheat("ToggleNoCollision", enable, message);
    }
};
