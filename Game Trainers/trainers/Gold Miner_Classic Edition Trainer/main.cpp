#include "TrainerApp.h"

void register_cheats(TrainerUI &ui)
{
    ui.toggle(
        "Set Money", IntInput("99999", "0", "2000000000"),
        [](Trainer &t, bool enable, const Value &value, std::string &message)
        { return t.setMoney(enable, value.i(), message); }
    );

    ui.toggle(
        "Set Coins", IntInput("99", "0", "9999"),
        [](Trainer &t, bool enable, const Value &value, std::string &message)
        { return t.setCoins(enable, value.i(), message); }
    );

    ui.toggle(
        "Set Dynamite", IntInput("10", "0", "99"),
        [](Trainer &t, bool enable, const Value &value, std::string &message)
        { return t.setDynamite(enable, value.i(), message); }
    );

    ui.toggle(
        "Set Miner Strength", IntInput("19", "10", "19"),
        [](Trainer &t, bool enable, const Value &value, std::string &message)
        { return t.setMinerStrength(enable, value.i(), message); },
        "Set Miner Strength Info"
    );

    ui.toggle(
        "Freeze Time",
        [](Trainer &t, bool enable, const Value &, std::string &message)
        { return t.freezeTime(enable, message); }
    );

    ui.toggle(
        "Reusable Saves",
        [](Trainer &t, bool enable, const Value &, std::string &message)
        { return t.reusableSaves(enable, message); },
        "Reusable Saves Info"
    );
}
