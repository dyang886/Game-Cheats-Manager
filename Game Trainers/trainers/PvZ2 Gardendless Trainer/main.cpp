#include "TrainerApp.h"

void register_cheats(TrainerUI &ui)
{
    ui.apply(
        "Instant Win",
        [](Trainer &t, const Value &, std::string &message)
        { return t.instantWin(message); }
    );

    ui.apply(
        "Set Sun", IntInput("9900", "0", "99999"),
        [](Trainer &t, const Value &value, std::string &message)
        { return t.setSun(value.str(), message); }
    );

    ui.apply(
        "Set Plant Food", IntInput("10", "0", "999"),
        [](Trainer &t, const Value &value, std::string &message)
        { return t.setPlantFood(value.str(), message); }
    );

    ui.apply(
        "Kill All Zombies",
        [](Trainer &t, const Value &, std::string &message)
        { return t.killAllZombies(message); }
    );

    ui.apply(
        "Unlock All Plants",
        [](Trainer &t, const Value &, std::string &message)
        { return t.unlockAllPlants(message); }
    );

    ui.apply(
        "Set All Plant Boosts", IntInput("5", "0", "999999999"),
        [](Trainer &t, const Value &value, std::string &message)
        { return t.setPlantBoost(value.str(), message); }
    );

    ui.separator();

    ui.apply(
        "Plant All Garden Slots",
        [](Trainer &t, const Value &, std::string &message)
        { return t.plantAllGardenPlants(message); }
    );

    ui.apply(
        "Mature All Garden Plants",
        [](Trainer &t, const Value &, std::string &message)
        { return t.matureAllGardenPlants(message); }
    );

    ui.apply(
        "Shovel All Garden Plants",
        [](Trainer &t, const Value &, std::string &message)
        { return t.shovelAllGardenPlants(message); }
    );

    ui.separator();

    ui.apply(
        "Add Coins", IntInput("99999", "-999999999", "999999999"),
        [](Trainer &t, const Value &value, std::string &message)
        { return t.addCoins(value.str(), message); }
    );

    ui.apply(
        "Add Gems", IntInput("999", "-999999999", "999999999"),
        [](Trainer &t, const Value &value, std::string &message)
        { return t.addGems(value.str(), message); }
    );

    ui.apply(
        "Add Tickets", IntInput("99", "-999999999", "999999999"),
        [](Trainer &t, const Value &value, std::string &message)
        { return t.addTickets(value.str(), message); }
    );

    ui.apply(
        "Add Sprouts", IntInput("999", "-999999999", "999999999"),
        [](Trainer &t, const Value &value, std::string &message)
        { return t.addSprouts(value.str(), message); }
    );

    ui.apply(
        "Add World Keys", IntInput("10", "-999999999", "999999999"),
        [](Trainer &t, const Value &value, std::string &message)
        { return t.addWorldKeys(value.str(), message); }
    );
}
