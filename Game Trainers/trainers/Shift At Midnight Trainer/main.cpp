#include "TrainerApp.h"

void register_cheats(TrainerUI &ui)
{
    ui.toggle(
        "Infinite Stamina",
        [](Trainer &t, bool enable, const Value &, std::string &message)
        { return t.toggleInfiniteStamina(enable, message); }
    );

    ui.toggle(
        "Set Health", IntInput("999", "1", "999999"),
        [](Trainer &t, bool enable, const Value &value, std::string &message)
        { return t.setHealth(enable, value.i(), message); }
    );

    ui.toggle(
        "Set Tokens", IntInput("99", "0", "999999"),
        [](Trainer &t, bool enable, const Value &value, std::string &message)
        { return t.setTokens(enable, value.i(), message); }
    );

    ui.toggle(
        "Set Store Balance", IntInput("99999", "0", "9999999"),
        [](Trainer &t, bool enable, const Value &value, std::string &message)
        { return t.setStoreBalance(enable, value.i(), message); }
    );

    ui.toggle(
        "Set Shop Refreshes", IntInput("99", "0", "9999"),
        [](Trainer &t, bool enable, const Value &value, std::string &message)
        { return t.setShopRefreshes(enable, value.i(), message); }
    );

    ui.toggle(
        "Set Personal Funds", IntInput("999", "0", "9999999"),
        [](Trainer &t, bool enable, const Value &value, std::string &message)
        { return t.setPersonalFunds(enable, value.i(), message); }
    );

    ui.toggle(
        "Set Ammo", IntInput("99", "1", "9999"),
        [](Trainer &t, bool enable, const Value &value, std::string &message)
        { return t.setAmmo(enable, value.i(), message); }
    );

    ui.toggle(
        "Movement Speed Multiplier", FloatInput("2", "0.1", "10"),
        [](Trainer &t, bool enable, const Value &value, std::string &message)
        { return t.setMovementSpeed(enable, value.f(), message); }
    );

    ui.apply(
        "Instant Restock",
        [](Trainer &t, const Value &, std::string &message)
        { return t.instantRestock(message); }
    );

    ui.apply(
        "Clean Limbs",
        [](Trainer &t, const Value &, std::string &message)
        { return t.cleanLimbs(message); }
    );

    ui.apply(
        "Clean Floor Messes",
        [](Trainer &t, const Value &, std::string &message)
        { return t.cleanFloorMesses(message); },
        "Clean Floor Messes Info"
    );

    ui.watch(
        "Detect Doppelganger", {"At the Counter", "In a Car"},
        [](Trainer &t, Readings &readings, std::string &message)
        { return t.readCustomers(readings[0], readings[1], message); }
    );
}
