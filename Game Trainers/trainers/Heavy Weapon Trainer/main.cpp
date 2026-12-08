#include "TrainerApp.h"

void register_cheats(TrainerUI &ui)
{
    ui.toggle(
        "Set Life Count", IntInput("2", "0", "2"),
        [](Trainer &t, bool enable, const Value &value, std::string &)
        { return enable ? t.setLife(value.i()) : t.disable("Life"); }
    );

    ui.toggle(
        "Set Shield Level", IntInput("4", "0", "4"),
        [](Trainer &t, bool enable, const Value &value, std::string &)
        { return enable ? t.setShield(value.f()) : t.disable("Shield"); }
    );

    ui.toggle(
        "Set Nuke Amount", IntInput("3", "0", "3"),
        [](Trainer &t, bool enable, const Value &value, std::string &)
        { return enable ? t.setNuke(value.f()) : t.disable("Nuke"); }
    );

    ui.toggle(
        "Set Defense Orbs Level", IntInput("3", "0", "3"),
        [](Trainer &t, bool enable, const Value &value, std::string &)
        { return enable ? t.setDefenseOrbs(value.f()) : t.disable("DefenseOrbs"); }
    );

    ui.toggle(
        "Set Homing Missile Level", IntInput("3", "0", "3"),
        [](Trainer &t, bool enable, const Value &value, std::string &)
        { return enable ? t.setHomingMissile(value.f()) : t.disable("HomingMissile"); }
    );

    ui.toggle(
        "Set Laser Level", IntInput("3", "0", "3"),
        [](Trainer &t, bool enable, const Value &value, std::string &)
        { return enable ? t.setLaser(value.f()) : t.disable("Laser"); }
    );

    ui.toggle(
        "Set Rockets Level", IntInput("3", "0", "3"),
        [](Trainer &t, bool enable, const Value &value, std::string &)
        { return enable ? t.setRockets(value.f()) : t.disable("Rockets"); }
    );

    ui.toggle(
        "Set Flak Cannon Level", IntInput("3", "0", "3"),
        [](Trainer &t, bool enable, const Value &value, std::string &)
        { return enable ? t.setFlakCannon(value.f()) : t.disable("FlakCannon"); }
    );

    ui.toggle(
        "Set Thunder Strike Level", IntInput("3", "0", "3"),
        [](Trainer &t, bool enable, const Value &value, std::string &)
        { return enable ? t.setThunderStrike(value.f()) : t.disable("ThunderStrike"); }
    );
}
