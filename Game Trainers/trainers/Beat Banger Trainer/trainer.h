// trainer.h
#pragma once

#include "GodotBase.h"

/// The cheats themselves are GDScript, in Godot.gd.
class Trainer : public GodotBase
{
public:
    Trainer() : GodotBase(L"beatbanger.exe") {} // x64
    ~Trainer() override = default;

    /// Holds the money at value, so buying something does not lower it. The game itself keeps at
    /// most 99999 (Save.MONEY_CAP).
    bool setMoney(bool enable, int value, std::string &message)
    {
        return invokeCheat("set_money", {enable, value}, message);
    }

    /// A miss takes no hearts, and none ends a level, also with the modifier that allows no miss at
    /// all. Misses still count in the score and the grade, unless perfectMisses is set: then a note
    /// the player lets pass is a perfect hit, and a press with no note to hit costs nothing.
    bool toggleGodMode(bool enable, bool perfectMisses, std::string &message)
    {
        return invokeCheat("god_mode", {enable, perfectMisses}, message);
    }

    /// Ends the level being played as if every note in it had been hit perfectly.
    bool finishLevel(std::string &message)
    {
        return invokeCheat("finish_level", message);
    }
};
