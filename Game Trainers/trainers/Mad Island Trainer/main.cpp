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
        "Infinite Tool Durability",
        [](Trainer &t, bool enable, const Value &, std::string &message)
        { return t.infiniteDurability(enable, message); }
    );

    ui.toggle(
        "Free Crafting",
        [](Trainer &t, bool enable, const Value &, std::string &message)
        { return t.freeCrafting(enable, message); },
        "Free Crafting Info"
    );

    ui.column(2);

    ui.toggle(
        "Always Day",
        [](Trainer &t, bool enable, const Value &, std::string &message)
        { return t.alwaysDay(enable, message); }
    );

    ui.toggle(
        "Instant Revive & Recruit",
        [](Trainer &t, bool enable, const Value &, std::string &message)
        { return t.instantReviveAndRecruit(enable, message); },
        "Instant Revive & Recruit Info"
    );

    {
        static SubInput affection, morale, libido, pregnancy;

        ui.apply(
            "Set NPC Stats",
            [](Trainer &t, const Value &, std::string &message)
            { return t.setNpcStats(affection.str(), morale.str(), libido.str(), pregnancy.str(), message); },
            "Set NPC Stats Info"
        );

        morale = ui.subInput("Morale", IntInput("", "-100", "100"));
        affection = ui.subInput("Affection", IntInput("", "-999999", "999999"), "Affection Info");
        libido = ui.subInput("Libido", IntInput("", "0", "100"));
        pregnancy = ui.subInput("Pregnancy (days left)", IntInput("", "-1", "12"),
                                InfoTable("Pregnancy Status", {"Days Left", "Status"}, {100, 200}, &Trainer::pregnancyList));
    }

    ui.toggle(
        "Force Sex",
        [](Trainer &t, bool enable, const Value &, std::string &message)
        { return t.forceSex(enable, message); },
        "Force Sex Info"
    );

    {
        static SubToggle mutualAffection;

        ui.apply(
            "Force NPC Sex",
            [](Trainer &t, const Value &, std::string &message)
            { return t.forceNpcSex(mutualAffection.on(), message); },
            "Force NPC Sex Info"
        );

        mutualAffection = ui.subToggle("Set Mutual Affection to 100");
    }
}
