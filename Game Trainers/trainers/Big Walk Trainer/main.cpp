#include "TrainerApp.h"

void register_cheats(TrainerUI &ui)
{
    ui.toggle(
        "Always Day",
        [](Trainer &t, bool enable, const Value &, std::string &message)
        { return t.toggleAlwaysDay(enable, message); }
    );

    ui.toggle(
        "No Tripping",
        [](Trainer &t, bool enable, const Value &, std::string &message)
        { return t.toggleNoTripping(enable, message); }
    );

    ui.toggle(
        "Movement Speed Multiplier", FloatInput("1", "0.01", "100"),
        [](Trainer &t, bool enable, const Value &value, std::string &message)
        { return t.setMovementSpeedMultiplier(enable, value.f(), message); }
    );

    ui.toggle(
        "Jump Height Multiplier", FloatInput("1", "0.01", "100"),
        [](Trainer &t, bool enable, const Value &value, std::string &message)
        { return t.setJumpHeightMultiplier(enable, value.f(), message); }
    );
}
