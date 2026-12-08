// trainer.h
#pragma once

#include "MonoBase.h"

class Trainer : public MonoBase
{
public:
    Trainer() : MonoBase(L"Rubinite.exe") {} // x64
    ~Trainer() override = default;

    bool toggleGodMode(bool enable, std::string &message)
    {
        return invokeCheat("ToggleGodMode", {enable}, message);
    }

    bool toggleInfiniteHealth(bool enable, std::string &message)
    {
        return invokeCheat("ToggleInfiniteHealth", {enable}, message);
    }

    bool setMoveSpeed(bool enable, float value, std::string &message)
    {
        return invokeCheat("SetMoveSpeed", {enable, value}, message);
    }

    bool setDamageMultiplier(bool enable, float value, std::string &message)
    {
        return invokeCheat("SetDamageMultiplier", {enable, value}, message);
    }

    bool setTalismanSlots(bool enable, int value, std::string &message)
    {
        return invokeCheat("SetTalismanSlots", {enable, value}, message);
    }

    bool setBloodDust(int value, std::string &message)
    {
        return invokeCheat("SetBloodDust", {value}, message);
    }

    bool setImpureCrystal(int value, std::string &message)
    {
        return invokeCheat("SetImpureCrystal", {value}, message);
    }
};
