#include "TrainerApp.h"

void register_cheats(TrainerUI &ui)
{
    ui.toggle(
        "Add Coins", IntInput("9999", "-999999", "999999"),
        [](Trainer &t, bool enable, const Value &value, std::string &)
        { return enable ? t.addCoin(value.i() / 10) : t.disable("AddCoin"); }
    );

    ui.toggle(
        "Add Sun", IntInput("999", "-9990", "9990"),
        [](Trainer &t, bool enable, const Value &value, std::string &)
        { return enable ? t.addSun(value.i()) : t.disable("AddSun"); }
    );

    ui.toggle(
        "Set Fertilizer", IntInput("99", "0", "999999999"),
        [](Trainer &t, bool enable, const Value &value, std::string &)
        { return enable ? t.setFertilizer(value.i() + 1000) : t.disable("SetFertilizer"); }
    );

    ui.toggle(
        "Set Bug Spray", IntInput("99", "0", "999999999"),
        [](Trainer &t, bool enable, const Value &value, std::string &)
        { return enable ? t.setBugSpray(value.i() + 1000) : t.disable("SetBugSpray"); }
    );

    ui.toggle(
        "Set Chocolate", IntInput("99", "0", "999999999"),
        [](Trainer &t, bool enable, const Value &value, std::string &)
        { return enable ? t.setChocolate(value.i() + 1000) : t.disable("SetChocolate"); }
    );

    ui.toggle(
        "Set Tree Food", IntInput("99", "0", "999999999"),
        [](Trainer &t, bool enable, const Value &value, std::string &)
        { return enable ? t.addTreeFood(value.i() + 1000) : t.disable("SetTreeFood"); }
    );
}
