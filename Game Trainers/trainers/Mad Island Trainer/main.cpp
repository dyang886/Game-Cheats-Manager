#include "TrainerApp.h"

void register_cheats(TrainerUI &ui)
{
    ui.toggle(
        "God Mode",
        [](Trainer &t, bool enable, const Value &, std::string &message)
        { return t.godMode(enable, message); }
    );

    ui.toggle(
        "Set Health", IntInput("100", "1", "999999999"),
        [](Trainer &t, bool enable, const Value &value, std::string &message)
        { return t.setHealth(enable, value.i(), message); },
        "Set Health Info"
    );

    ui.toggle(
        "Max Food",
        [](Trainer &t, bool enable, const Value &, std::string &message)
        { return t.maxFood(enable, message); }
    );

    ui.toggle(
        "Max Water",
        [](Trainer &t, bool enable, const Value &, std::string &message)
        { return t.maxWater(enable, message); }
    );

    ui.toggle(
        "Movement Speed Multiplier", FloatInput("2", "0.1", "20"),
        [](Trainer &t, bool enable, const Value &value, std::string &message)
        { return t.setSpeedMultiplier(enable, value.f(), message); }
    );

    ui.toggle(
        "Damage Multiplier", FloatInput("5", "0", "10000"),
        [](Trainer &t, bool enable, const Value &value, std::string &message)
        { return t.setDamageMultiplier(enable, value.f(), message); }
    );

    ui.toggle(
        "Infinite Tool Durability",
        [](Trainer &t, bool enable, const Value &, std::string &message)
        { return t.infiniteDurability(enable, message); }
    );

    ui.apply(
        "Set Status Points", IntInput("9999", "0", "999999999"),
        [](Trainer &t, const Value &value, std::string &message)
        { return t.setStatusPoints(value.i(), message); },
        "Set Status Points Info"
    );

    ui.apply(
        "Set Skill Points", IntInput("9999", "0", "999999999"),
        [](Trainer &t, const Value &value, std::string &message)
        { return t.setSkillPoints(value.i(), message); }
    );

    ui.toggle(
        "Free Crafting",
        [](Trainer &t, bool enable, const Value &, std::string &message)
        { return t.freeCrafting(enable, message); },
        "Free Crafting Info"
    );

    ui.toggle(
        "Instant Recruit Ally",
        [](Trainer &t, bool enable, const Value &, std::string &message)
        { return t.instantRecruitAlly(enable, message); },
        "Instant Recruit Ally Info"
    );

    ui.toggle(
        "Force Sex Button",
        [](Trainer &t, bool enable, const Value &, std::string &message)
        { return t.forceSexButton(enable, message); },
        "Force Sex Button Info"
    );

    ui.toggle(
        "Always Day",
        [](Trainer &t, bool enable, const Value &, std::string &message)
        { return t.alwaysDay(enable, message); }
    );
}
