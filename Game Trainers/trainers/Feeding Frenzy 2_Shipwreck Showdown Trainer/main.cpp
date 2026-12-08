#include "TrainerApp.h"

void register_cheats(TrainerUI &ui)
{
    ui.toggle(
        "Set Lives", IntInput("99", "0", "999999999"),
        [](Trainer &t, bool enable, const Value &value, std::string &)
        { return enable ? t.setLives(value.i()) : t.disable("SetLives"); }
    );

    ui.apply(
        "Set Growth", IntInput("600", "0", "9999"),
        [](Trainer &t, const Value &value, std::string &)
        { return t.setGrowth(value.i()); }
    );
}
