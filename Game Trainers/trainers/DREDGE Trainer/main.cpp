#include "TrainerApp.h"

void register_cheats(TrainerUI &ui)
{
    ui.toggle(
        "God Mode",
        [](Trainer &t, bool enable, const Value &, std::string &message)
        { return t.godMode(enable, message); }
    );

    ui.toggle(
        "Set Sanity", IntInput("10", "0", "10"),
        [](Trainer &t, bool enable, const Value &value, std::string &)
        {
            if (enable)
                return t.setSanity(value.f() / 10.0f);
            return t.disable("SetSanity_1") && t.disable("SetSanity_2");
        }
    );

    ui.toggle(
        "Set Movement Speed", IntInput("50", "0", "999"),
        [](Trainer &t, bool enable, const Value &value, std::string &)
        {
            if (enable)
                return t.setMovementSpeed(value.f());
            return t.disable("SetMovementSpeed");
        }
    );

    ui.apply(
        "Spawn Item", IntInput("0", "0", "419"),
        [](Trainer &t, const Value &value, std::string &message)
        { return t.spawnItem(value.i(), message); },
        InfoTable("Item List", {"Item ID", "Item Name"}, {60, 274}, &Trainer::getItemList)
    );

    ui.apply(
        "Add Funds", IntInput("999999", "-999999999", "999999999"),
        [](Trainer &t, const Value &value, std::string &message)
        { return t.addFunds(value.f(), message); }
    );

    ui.apply(
        "Repair All",
        [](Trainer &t, const Value &, std::string &message)
        { return t.repairAll(message); }
    );

    ui.apply(
        "Restock All",
        [](Trainer &t, const Value &, std::string &message)
        { return t.restockAll(message); }
    );

    ui.apply(
        "Clear Weather",
        [](Trainer &t, const Value &, std::string &message)
        { return t.clearWeather(message); }
    );

    ui.toggle(
        "Freeze Time",
        [](Trainer &t, bool enable, const Value &, std::string &message)
        { return t.freezeTime(enable, message); }
    );
}
