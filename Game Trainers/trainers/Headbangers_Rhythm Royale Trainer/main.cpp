#include "TrainerApp.h"

void register_cheats(TrainerUI &ui)
{
    ui.toggle(
        "Set Bread", IntInput("999999", "0", "999999999"),
        [](Trainer &t, bool enable, const Value &value, std::string &message)
        { return t.setBread(enable, value.i(), message); }
    );

    ui.toggle(
        "Set Season Pass XP", IntInput("26000", "0", "26000"),
        [](Trainer &t, bool enable, const Value &value, std::string &message)
        { return t.setSeasonPassXP(enable, value.i(), message); }
    );

    ui.toggle(
        "Set Number of Wins", IntInput("100", "0", "999999999"),
        [](Trainer &t, bool enable, const Value &value, std::string &message)
        { return t.setWins(enable, value.i(), message); }
    );
}
