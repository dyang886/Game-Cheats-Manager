#pragma once

#include "UEBase.h"

#include <string>

// Mirrors the struct of the same name in UE.cpp, which receives it byte for
// byte as its thread parameter.
struct ToggleIntArgument
{
    int isEnabled;
    int value;
};

class Trainer : public UEBase
{
public:
    Trainer() : UEBase(L"WOL2-Win64-Shipping.exe") {}
    ~Trainer() override = default;

    bool setHealth(bool isEnabled, int value, std::string &message)
    {
        return invokeCheat("SetHealth", ToggleIntArgument{isEnabled ? 1 : 0, value}, message);
    }

    bool setMaxHealth(bool isEnabled, int value, std::string &message)
    {
        return invokeCheat("SetMaxHealth", ToggleIntArgument{isEnabled ? 1 : 0, value}, message);
    }

    bool setMovementSpeed(bool isEnabled, int value, std::string &message)
    {
        return invokeCheat("SetMovementSpeed", ToggleIntArgument{isEnabled ? 1 : 0, value}, message);
    }

    bool setCoins(bool isEnabled, int value, std::string &message)
    {
        return invokeCheat("SetCoins", ToggleIntArgument{isEnabled ? 1 : 0, value}, message);
    }

    bool setGems(bool isEnabled, int value, std::string &message)
    {
        return invokeCheat("SetGems", ToggleIntArgument{isEnabled ? 1 : 0, value}, message);
    }

    bool setArcaneChromo(bool isEnabled, int value, std::string &message)
    {
        return invokeCheat("SetArcaneChromo", ToggleIntArgument{isEnabled ? 1 : 0, value}, message);
    }
};
