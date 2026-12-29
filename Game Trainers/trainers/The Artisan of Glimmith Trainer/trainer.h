#pragma once

#include "UEBase.h"

#include <string>

// Mirrors the struct of the same name in UE.cpp, which receives it byte for
// byte as its thread parameter.
struct ToggleArgument
{
    int isEnabled;
};

class Trainer : public UEBase
{
public:
    Trainer() : UEBase(L"Geri-Win64-Shipping.exe") {}
    ~Trainer() override = default;

    bool autoSolvePuzzles(bool isEnabled, std::string &message)
    {
        return invokeCheat("AutoSolvePuzzles", ToggleArgument{isEnabled ? 1 : 0}, message);
    }
};
