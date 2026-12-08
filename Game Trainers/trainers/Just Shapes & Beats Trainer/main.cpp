#include "TrainerApp.h"

void register_cheats(TrainerUI &ui)
{
    ui.toggle(
        "God Mode",
        [](Trainer &t, bool enable, const Value &, std::string &message)
        { return t.godMode(enable, message); }
    );

    ui.apply(
        "Add Beat Points", IntInput("5000", "1", "999999999"),
        [](Trainer &t, const Value &value, std::string &message)
        { return t.addBeatPoints(value.i(), message); }
    );

    ui.apply(
        "Finish Level",
        [](Trainer &t, const Value &, std::string &message)
        { return t.finishLevel(message); }
    );
}
