// trainer.h
#pragma once

#include <cstdint>

#include "NativeBase.h"

class Trainer : public NativeBase
{
public:
    Trainer() : NativeBase(L"OilRush.exe") {} // x86
    ~Trainer() override = default;

    /// Holds the player's oil at value, over the storage limit too. Switched off, what is left is at
    /// most what the storage holds.
    bool setOil(bool enable, int value, std::string &message)
    {
        return invokeCheat("SetOil", CheatArgs{enable, value}, message);
    }

    /// Holds the points the Tech Tree spends at value.
    bool setAbilityPoints(bool enable, int value, std::string &message)
    {
        return invokeCheat("SetAbilityPoints", CheatArgs{enable, value}, message);
    }

    /// The game limits each unit type, not each base: every base a player owns adds its share to its
    /// type's limit, and they all work against that one number. This makes it value for every type
    /// the player has a limit for, so also for a base captured while it is on. The other players keep
    /// theirs, and the game's own limits are back as soon as it is off.
    bool setUnitLimit(bool enable, int value, std::string &message)
    {
        return invokeCheat("SetUnitLimit", CheatArgs{enable, value}, message);
    }

private:
    /// Mirrors CheatArgs in Native.cpp, which receives it byte for byte as its thread parameter.
    struct CheatArgs
    {
        int32_t enable = 0;
        int32_t value = 0;
    };
};
