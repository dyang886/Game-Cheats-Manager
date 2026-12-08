#include "TrainerApp.h"

void register_cheats(TrainerUI &ui)
{
    ui.toggle(
        "God Mode",
        [](Trainer &t, bool enable, const Value &, std::string &message)
        { return t.toggleGodMode(enable, message); }
    );

    ui.toggle(
        "Set Health", IntInput("10", "0", "999999999"),
        [](Trainer &t, bool enable, const Value &value, std::string &message)
        { return t.setHealth(enable, value.i(), message); }
    );

    ui.toggle(
        "Infinite Energy",
        [](Trainer &t, bool enable, const Value &, std::string &message)
        { return t.toggleInfiniteEnergy(enable, message); }
    );

    ui.toggle(
        "Movement Speed Multiplier", FloatInput("5", "0", "999999999"),
        [](Trainer &t, bool enable, const Value &value, std::string &message)
        { return t.setMovementSpeedMultiplier(enable, value.f(), message); }
    );

    ui.toggle(
        "Damage Multiplier", FloatInput("5", "0", "999999999"),
        [](Trainer &t, bool enable, const Value &value, std::string &message)
        { return t.setDamageMultiplier(enable, value.f(), message); }
    );

    ui.toggle(
        "Fire Rate Multiplier", FloatInput("5", "0", "999999999"),
        [](Trainer &t, bool enable, const Value &value, std::string &message)
        { return t.setFireRateMultiplier(enable, value.f(), message); }
    );

    ui.toggle(
        "Bullet Speed Multiplier", FloatInput("5", "0", "999999999"),
        [](Trainer &t, bool enable, const Value &value, std::string &message)
        { return t.setBulletSpeedMultiplier(enable, value.f(), message); }
    );

    ui.toggle(
        "Fire Range Multiplier", FloatInput("5", "0", "999999999"),
        [](Trainer &t, bool enable, const Value &value, std::string &message)
        { return t.setFireRangeMultiplier(enable, value.f(), message); }
    );

    ui.toggle(
        "Spirit Fire Rate and Speed Multiplier", FloatInput("2", "0", "999"),
        [](Trainer &t, bool enable, const Value &value, std::string &message)
        { return t.setSpiritPowerMultiplier(enable, value.f(), message); }
    );

    ui.toggle(
        "Float Over Void/Water",
        [](Trainer &t, bool enable, const Value &, std::string &message)
        { return t.toggleFloatOverVoidWater(enable, message); }
    );

    ui.toggle(
        "No Power Cooldown",
        [](Trainer &t, bool enable, const Value &, std::string &message)
        { return t.toggleNoPowerCooldown(enable, message); }
    );

    ui.apply(
        "Set Stats Points", IntInput("999", "0", "999999999"),
        [](Trainer &t, const Value &value, std::string &message)
        { return t.setStatsPoints(value.i(), message); }
    );

    ui.apply(
        "Set Super Crystals", IntInput("9999", "0", "999999999"),
        [](Trainer &t, const Value &value, std::string &message)
        { return t.setSuperCrystals(value.i(), message); }
    );
}
