#include "TrainerApp.h"

void register_cheats(TrainerUI &ui)
{
    ui.apply(
        "Set Stars", IntInput("999999", "0", "999999999"),
        [](Trainer &t, const Value &value, std::string &message)
        { return t.setStars(value.i(), message); }
    );

    ui.apply(
        "Set Notes", IntInput("999999", "0", "999999999"),
        [](Trainer &t, const Value &value, std::string &message)
        { return t.setNotes(value.i(), message); }
    );

    ui.apply(
        "Finish Level Perfectly",
        [](Trainer &t, const Value &, std::string &message)
        { return t.finishLevelPerfectly(message); }
    );

    ui.apply(
        "Unlock All Skins and Decorations",
        [](Trainer &t, const Value &, std::string &message)
        { return t.unlockAllSkinsAndDecorations(message); }
    );

    ui.toggle(
        "No Collision",
        [](Trainer &t, bool enable, const Value &, std::string &message)
        { return t.toggleNoCollision(enable, message); }
    );
}
