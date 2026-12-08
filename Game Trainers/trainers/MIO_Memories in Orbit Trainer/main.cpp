#include "TrainerApp.h"

void register_cheats(TrainerUI &ui)
{
    ui.toggle(
        "Infinite Health",
        [](Trainer &t, bool enable, const Value &, std::string &)
        { return enable ? t.infiniteHealth() : t.disable("InfiniteHealth"); }
    );

    ui.toggle(
        "Infinite Jumps",
        [](Trainer &t, bool enable, const Value &, std::string &)
        { return enable ? t.infiniteJumps() : t.disable("InfiniteJumps"); }
    );

    ui.toggle(
        "Infinite Stamina",
        [](Trainer &t, bool enable, const Value &, std::string &)
        { return enable ? t.infiniteStamina() : t.disable("InfiniteStamina"); }
    );

    ui.toggle(
        "Unlimited Modifier Allocation",
        [](Trainer &t, bool enable, const Value &, std::string &)
        { return enable ? t.unlimitedModifierAllocation() : t.disable("UnlimitedModifierAllocation"); }
    );

    ui.toggle(
        "Movement Speed Multiplier", FloatInput("2", "0", "100"),
        [](Trainer &t, bool enable, const Value &value, std::string &)
        {
            if (enable)
                return t.movementSpeedMultiplier(value.f());
            bool d1 = t.disable("MovementSpeedMultiplierH1");
            bool d2 = t.disable("MovementSpeedMultiplierH2");
            return d1 && d2;
        }
    );

    ui.apply(
        "Set Nacre Droplets", IntInput("99999", "0", "999999999"),
        [](Trainer &t, const Value &value, std::string &)
        { return t.setNacreDroplets(value.i()); }
    );

    ui.apply(
        "Set Crystallized Nacre", IntInput("99999", "0", "999999999"),
        [](Trainer &t, const Value &value, std::string &)
        { return t.setCrystallizedNacre(value.i()); }
    );

    ui.apply(
        "Set Old Core", IntInput("99", "0", "999999999"),
        [](Trainer &t, const Value &value, std::string &)
        { return t.setOldCore(value.i()); }
    );
}
