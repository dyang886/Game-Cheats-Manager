#include "TrainerApp.h"

void register_cheats(TrainerUI &ui)
{
    ui.toggle(
        "Set Oil", IntInput("500", "0", "999999999"),
        [](Trainer &t, bool enable, const Value &value, std::string &)
        { return t.toggleOil(enable, value.i()); }
    );

    ui.toggle(
        "Set Ability Points", IntInput("99", "0", "999999999"),
        [](Trainer &t, bool enable, const Value &value, std::string &)
        { return t.toggleAbility(enable, value.i()); }
    );
}
