#include "TrainerApp.h"

void register_cheats(TrainerUI &ui)
{
    ui.toggle(
        "Set Money", IntInput("99999", "0", "99999"),
        [](Trainer &t, bool enable, const Value &value, std::string &message)
        { return t.setMoney(enable, value.i(), message); }
    );

    {
        static SubToggle perfect_misses;

        ui.toggle(
            "God Mode",
            [](Trainer &t, bool enable, const Value &, std::string &message)
            { return t.toggleGodMode(enable, perfect_misses.on(), message); }
        );

        perfect_misses = ui.subToggle("Count Misses as Perfect Hits");
    }

    ui.apply(
        "Finish Level Perfectly",
        [](Trainer &t, const Value &, std::string &message)
        { return t.finishLevel(message); }
    );
}
