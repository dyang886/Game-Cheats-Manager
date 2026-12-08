#include "TrainerApp.h"

void register_cheats(TrainerUI &ui)
{
    ui.toggle(
        "Set Health", IntInput("9999", "0", "999999999"),
        [](Trainer &t, bool enable, const Value &value, std::string &message)
        { return t.setHealth(enable, value.i(), message); }
    );

    ui.toggle(
        "Set Max Health", IntInput("9999", "0", "999999999"),
        [](Trainer &t, bool enable, const Value &value, std::string &message)
        { return t.setMaxHealth(enable, value.i(), message); }
    );

    ui.toggle(
        "Set Movement Speed", IntInput("5000", "1100", "999999999"),
        [](Trainer &t, bool enable, const Value &value, std::string &message)
        { return t.setMovementSpeed(enable, value.i(), message); }
    );

    ui.toggle(
        "Set Coins", IntInput("9999", "0", "999999999"),
        [](Trainer &t, bool enable, const Value &value, std::string &message)
        { return t.setCoins(enable, value.i(), message); }
    );

    ui.toggle(
        "Set Gems", IntInput("999999", "0", "999999999"),
        [](Trainer &t, bool enable, const Value &value, std::string &message)
        { return t.setGems(enable, value.i(), message); }
    );

    ui.toggle(
        "Set Arcane Chromo", IntInput("999", "0", "999999999"),
        [](Trainer &t, bool enable, const Value &value, std::string &message)
        { return t.setArcaneChromo(enable, value.i(), message); }
    );
}
