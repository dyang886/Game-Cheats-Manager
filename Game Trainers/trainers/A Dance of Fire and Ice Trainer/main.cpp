#include "TrainerApp.h"

void register_cheats(TrainerUI &ui)
{
    ui.toggle(
        "Auto Play",
        [](Trainer &t, bool enable, const Value &, std::string &message)
        { return t.toggleAutoPlay(enable, message); }
    );

    ui.toggle(
        "God Mode",
        [](Trainer &t, bool enable, const Value &, std::string &message)
        { return t.toggleGodMode(enable, message); }
    );

    ui.toggle(
        "Game Speed Multiplier", FloatInput("1", "0.01", "100"),
        [](Trainer &t, bool enable, const Value &value, std::string &message)
        { return t.setGameSpeedMultiplier(enable, value.f(), message); },
        "Restart Level"
    );

    ui.apply(
        "Finish Level 100%",
        [](Trainer &t, const Value &, std::string &message)
        { return t.finishLevel(message); }
    );

    ui.apply(
        "Finish Level Perfectly",
        [](Trainer &t, const Value &, std::string &message)
        { return t.finishLevelPerfectly(message); }
    );
}
