#include "TrainerApp.h"

void register_cheats(TrainerUI &ui)
{
    ui.toggle(
        "Set Health", IntInput("5", "1", "12"),
        [](Trainer &t, bool enable, const Value &value, std::string &)
        { return enable ? t.setHealth(value.f()) : t.disable("SetHealth"); }
    );

    ui.toggle(
        "Set Maximum Health", IntInput("5", "1", "12"),
        [](Trainer &t, bool enable, const Value &value, std::string &)
        { return enable ? t.setMaxHealth(value.f()) : t.disable("SetMaxHealth"); }
    );

    ui.toggle(
        "Set Coins", IntInput("999999", "0", "999999999"),
        [](Trainer &t, bool enable, const Value &value, std::string &)
        { return enable ? t.setCoins(value.i()) : t.disable("SetCoins"); }
    );
}
