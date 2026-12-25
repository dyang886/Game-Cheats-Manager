#include "TrainerApp.h"

void register_cheats(TrainerUI &ui)
{
    ui.toggle(
        "Set Oil", IntInput("500", "0", "999999999"),
        [](Trainer &t, bool enable, const Value &value, std::string &message)
        { return t.setOil(enable, value.i(), message); }
    );

    ui.toggle(
        "Set Ability Points", IntInput("99", "0", "999999999"),
        [](Trainer &t, bool enable, const Value &value, std::string &message)
        { return t.setAbilityPoints(enable, value.i(), message); }
    );

    ui.toggle(
        "Set Unit Limit", IntInput("50", "0", "999"),
        [](Trainer &t, bool enable, const Value &value, std::string &message)
        { return t.setUnitLimit(enable, value.i(), message); }
    );
}
