#include "TrainerApp.h"

void register_cheats(TrainerUI &ui)
{
    ui.toggle(
        "Set Coins", IntInput("9999", "0", "99999999"),
        [](Trainer &t, bool enable, const Value &value, std::string &)
        { return enable ? t.setCoin(value.i()) : t.disable("Coin"); }
    );

    ui.toggle(
        "Set Health", IntInput("9999999999", "0", "99999999999999999999999999999999999999"),
        [](Trainer &t, bool enable, const Value &value, std::string &)
        { return enable ? t.setHealth(value.f()) : t.disable("Health"); }
    );

    ui.toggle(
        "Set Horizontal Speed", IntInput("30", "0", "99"),
        [](Trainer &t, bool enable, const Value &value, std::string &)
        { return enable ? t.setHorizontalSpeed(value.i()) : t.disable("HorizontalSpeed"); }
    );

    ui.toggle(
        "Set Arrow Damage", IntInput("99", "1", "9999"),
        [](Trainer &t, bool enable, const Value &value, std::string &)
        { return enable ? t.setArrowDamage(value.f()) : t.disable("ArrowDamage"); }
    );

    ui.toggle(
        "Set Arrow Frequency", IntInput("99", "1", "999"),
        [](Trainer &t, bool enable, const Value &value, std::string &)
        { return enable ? t.setArrowFrequency(value.f() / 10.0) : t.disable("ArrowFrequency"); }
    );

    ui.toggle(
        "Set Arrow Speed", IntInput("99", "1", "999"),
        [](Trainer &t, bool enable, const Value &value, std::string &)
        { return enable ? t.setArrowSpeed(value.f()) : t.disable("ArrowSpeed"); }
    );

    ui.toggle(
        "Set Arrow Distance", IntInput("99", "1", "999"),
        [](Trainer &t, bool enable, const Value &value, std::string &)
        { return enable ? t.setArrowDistance(value.f()) : t.disable("ArrowDistance"); }
    );

    ui.toggle(
        "Set Arrow Count", IntInput("99", "1", "999"),
        [](Trainer &t, bool enable, const Value &value, std::string &)
        { return enable ? t.setArrowCount(value.i()) : t.disable("ArrowCount"); }
    );

    ui.toggle(
        "Set Sword Damage", IntInput("99", "1", "999"),
        [](Trainer &t, bool enable, const Value &value, std::string &)
        { return enable ? t.setSwordDamage(value.f()) : t.disable("SwordDamage"); }
    );

    ui.toggle(
        "Set Sword Cooldown", IntInput("0", "0", "999"),
        [](Trainer &t, bool enable, const Value &value, std::string &)
        { return enable ? t.setSwordCoolDown(value.f()) : t.disable("SwordCoolDown"); }
    );

    ui.toggle(
        "Set Sword Speed", IntInput("99", "1", "999"),
        [](Trainer &t, bool enable, const Value &value, std::string &)
        { return enable ? t.setSwordSpeed(value.f()) : t.disable("SwordSpeed"); }
    );

    ui.toggle(
        "Set Sword Distance", IntInput("99", "1", "999"),
        [](Trainer &t, bool enable, const Value &value, std::string &)
        { return enable ? t.setSwordDistance(value.f() * 0.7000122 - 0.0000085) : t.disable("SwordDistance"); }
    );
}
