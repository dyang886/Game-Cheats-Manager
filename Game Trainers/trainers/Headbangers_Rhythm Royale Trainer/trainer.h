// trainer.h
#pragma once

#include <cstdint>

#include "Il2CppBase.h"

class Trainer : public Il2CppBase
{
public:
    Trainer() : Il2CppBase(L"Headbangers.exe") {} // x64
    ~Trainer() override = default;

    /// The bread (crumbs) balance. Set through the game's own setter, so the counters on screen and
    /// the save follow.
    bool setBread(bool enable, int value, std::string &message)
    {
        return invokeCheat("SetBread", {enable, value}, message);
    }

    /// The current season's pass XP, kept at least at the value and never past the season's cap. The
    /// game unlocks the rewards of every level it passes. It never lowers XP, so a value below what
    /// the save already has is refused.
    bool setSeasonPassXP(bool enable, int value, std::string &message)
    {
        return invokeCheat("SetSeasonPassXP", {enable, value}, message);
    }

    /// The player's wins, the stat the belt on the profile is picked by. Applied while signed in.
    bool setWins(bool enable, int value, std::string &message)
    {
        return invokeCheat("SetWins", {enable, value}, message);
    }

private:
    /// Mirrors CheatArgs in IL2CPP.cpp, which receives it byte for byte as its thread parameter.
    struct CheatArgs
    {
        int32_t enable = 0;
        int32_t i = 0;
        float f = 0.0f;
    };

    /// Lets the cheats above pass CheatArgs as a braced list; the base sends it and passes the
    /// payload's answer on.
    bool invokeCheat(const char *name, const CheatArgs &args, std::string &message)
    {
        return Il2CppBase::invokeCheat(name, args, message);
    }
};
