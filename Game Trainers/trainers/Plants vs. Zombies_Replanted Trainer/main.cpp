#include "TrainerApp.h"

void register_cheats(TrainerUI &ui)
{
    ui.toggle(
        "No Plant Cooldown",
        [](Trainer &t, bool enable, const Value &, std::string &)
        {
            if (enable)
                return t.noPlantCooldown();
            return t.disable("NoPlantCooldown");
        }
    );

    ui.toggle(
        "No Plant Cost",
        [](Trainer &t, bool enable, const Value &, std::string &)
        {
            if (enable)
                return t.noPlantCost();
            return t.disable("NoPlantCost1") && t.disable("NoPlantCost2") && t.disable("NoPlantCost3");
        }
    );

    ui.toggle(
        "Add Sun", IntInput("999", "0", "9990"),
        [](Trainer &t, bool enable, const Value &value, std::string &)
        {
            if (enable)
                return t.addSun(value.i());
            return t.disable("AddSun");
        }
    );

    ui.toggle(
        "Set Coins", IntInput("9999999", "0", "999999990"),
        [](Trainer &t, bool enable, const Value &value, std::string &)
        {
            if (enable)
                return t.setCoin(value.i() / 10);
            return t.disable("SetCoin");
        }
    );

    ui.toggle(
        "Set Fertilizer and Bug Spray", IntInput("99", "0", "999999999"),
        [](Trainer &t, bool enable, const Value &value, std::string &)
        {
            if (enable)
                return t.setFertilizerAndBugSpray(value.i() + 1000);
            return t.disable("SetFertilizerAndBugSprayInc") && t.disable("SetFertilizerDec") &&
                   t.disable("SetBugSprayDec");
        }
    );

    ui.toggle(
        "Set Chocolate", IntInput("99", "0", "999999999"),
        [](Trainer &t, bool enable, const Value &value, std::string &)
        {
            if (enable)
                return t.setChocolate(value.i() + 1000);
            return t.disable("SetChocolateInc") && t.disable("SetChocolateDec");
        }
    );

    ui.toggle(
        "Set Tree Food", IntInput("99", "0", "999999999"),
        [](Trainer &t, bool enable, const Value &value, std::string &)
        {
            if (enable)
                return t.setTreeFood(value.i() + 1000);
            return t.disable("TreeFoodInc") && t.disable("TreeFoodDec");
        }
    );

    {
        static SubToggle facing_left;

        ui.apply(
            "Add Plant to Garden", IntInput("0", "0", "39"),
            [](Trainer &t, const Value &value, std::string &message)
            { return t.addPlantToGarden(value.i(), facing_left.on() ? 1 : 0, message); },
            InfoTable("Plant List", {"Plant ID", "Plant Name"}, {100, 234}, &Trainer::getPlantList)
        );

        facing_left = ui.subToggle("Facing Left");
    }

    {
        static SubInput row;
        static SubToggle every_row;

        ui.apply(
            "Spawn Zombie", IntInput("0", "0", "99"),
            [](Trainer &t, const Value &value, std::string &message)
            { return t.spawnZombie(value.i(), row.i() - 1, every_row.on(), message); },
            InfoTable("Zombie List", {"Zombie ID", "Zombie Name"}, {100, 234}, &Trainer::getZombieList)
        );

        row = ui.subInput("Which Row", IntInput("1", "1", "6"));
        every_row = ui.subToggle("Spawn in Every Row");
    }

    ui.apply(
        "Full Screen Jalapeno",
        [](Trainer &t, const Value &, std::string &message)
        { return t.fullScreenJalapeno(message); }
    );

    ui.apply(
        "Instant Complete Level",
        [](Trainer &t, const Value &, std::string &message)
        { return t.instantCompleteLevel(message); }
    );
}
