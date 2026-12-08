#include "TrainerApp.h"

void register_cheats(TrainerUI &ui)
{
    ui.toggle(
        "God Mode",
        [](Trainer &t, bool enable, const Value &, std::string &message)
        { return t.toggleGodMode(enable, message); }
    );

    ui.toggle(
        "Infinite Health",
        [](Trainer &t, bool enable, const Value &, std::string &message)
        { return t.toggleInfiniteHealth(enable, message); }
    );

    ui.toggle(
        "Move Speed", FloatInput("7", "0.1", "100"),
        [](Trainer &t, bool enable, const Value &value, std::string &message)
        { return t.setMoveSpeed(enable, value.f(), message); }
    );

    ui.toggle(
        "Damage Multiplier", FloatInput("5", "0", "10000"),
        [](Trainer &t, bool enable, const Value &value, std::string &message)
        { return t.setDamageMultiplier(enable, value.f(), message); }
    );

    ui.toggle(
        "Talisman Slots", IntInput("10", "1", "10"),
        [](Trainer &t, bool enable, const Value &value, std::string &message)
        { return t.setTalismanSlots(enable, value.i(), message); }
    );

    ui.apply(
        "Set Blood Dust", IntInput("99999", "0", "999999999"),
        [](Trainer &t, const Value &value, std::string &message)
        { return t.setBloodDust(value.i(), message); }
    );

    ui.apply(
        "Set Impure Crystal", IntInput("99", "0", "999999999"),
        [](Trainer &t, const Value &value, std::string &message)
        { return t.setImpureCrystal(value.i(), message); }
    );
}
