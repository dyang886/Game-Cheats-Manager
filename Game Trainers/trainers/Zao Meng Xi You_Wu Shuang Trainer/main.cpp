#include "TrainerApp.h"

void register_cheats(TrainerUI &ui)
{
    ui.toggle(
        "Infinite HP",
        [](Trainer &t, bool enable, const Value &, std::string &message)
        { return t.toggleInfiniteHp(enable, message); }
    );

    ui.toggle(
        "Infinite MP",
        [](Trainer &t, bool enable, const Value &, std::string &message)
        { return t.toggleInfiniteMp(enable, message); }
    );

    ui.toggle(
        "Invincibility Mode",
        [](Trainer &t, bool enable, const Value &, std::string &message)
        { return t.toggleInvincibilityMode(enable, message); }
    );

    ui.toggle(
        "Damage Received Multiplier", IntInput("10", "0", "999999999"),
        [](Trainer &t, bool enable, const Value &value, std::string &message)
        { return t.toggleDamageReceivedMultiplier(enable, value.str(), message); }
    );

    ui.toggle(
        "Attack Damage Multiplier", IntInput("10", "0", "999999999"),
        [](Trainer &t, bool enable, const Value &value, std::string &message)
        { return t.toggleAttackDamageMultiplier(enable, value.str(), message); }
    );
}
