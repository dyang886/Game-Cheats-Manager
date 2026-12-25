#include "TrainerApp.h"

void register_cheats(TrainerUI &ui)
{
    ui.toggle(
        "Invincible Tower",
        [](Trainer &t, bool enable, const Value &, std::string &message)
        { return t.invincibleTower(enable, message); }
    );

    ui.toggle(
        "Set Coins", IntInput("99999999", "0", "999999999"),
        [](Trainer &t, bool enable, const Value &value, std::string &message)
        { return t.setCoins(enable, value.i(), message); }
    );

    ui.toggle(
        "Set Mastery", IntInput("99999999", "0", "999999999"),
        [](Trainer &t, bool enable, const Value &value, std::string &message)
        { return t.setMastery(enable, value.i(), message); }
    );

    ui.toggle(
        "Set Foilium", IntInput("99999999", "0", "999999999"),
        [](Trainer &t, bool enable, const Value &value, std::string &message)
        { return t.setFoilium(enable, value.i(), message); }
    );

    ui.toggle(
        "Set Skulls", IntInput("99999999", "0", "999999999"),
        [](Trainer &t, bool enable, const Value &value, std::string &message)
        { return t.setSkulls(enable, value.i(), message); }
    );

    ui.toggle(
        "Set Fruits", IntInput("99999999", "0", "999999999"),
        [](Trainer &t, bool enable, const Value &value, std::string &message)
        { return t.setFruits(enable, value.i(), message); }
    );

    ui.toggle(
        "Set Shards", IntInput("99999999", "0", "999999999"),
        [](Trainer &t, bool enable, const Value &value, std::string &message)
        { return t.setShards(enable, value.i(), message); }
    );

    ui.toggle(
        "Set Zenith", IntInput("99999999", "0", "999999999"),
        [](Trainer &t, bool enable, const Value &value, std::string &message)
        { return t.setZenith(enable, value.i(), message); }
    );

    ui.apply(
        "Spawn Booster Pack", IntInput("1", "1", "15"),
        [](Trainer &t, const Value &value, std::string &message)
        { return t.spawnPack(value.i(), message); },
        InfoTable("Booster Pack List", {"ID", "Booster Pack"}, {60, 200}, &Trainer::packList)
    );

    ui.toggle(
        "Auto Open Packs",
        [](Trainer &t, bool enable, const Value &, std::string &message)
        { return t.autoOpenPacks(enable, message); }
    );

    {
        static SubInput rarity;
        static SubInput buff;

        ui.toggle(
            "Set Pack Contents",
            [](Trainer &t, bool enable, const Value &, std::string &message)
            { return t.setPackContents(enable, rarity.i(), buff.i(), message); },
            "Set Pack Contents Info"
        );

        rarity = ui.subInput("Card Rarity", IntInput("3", "0", "5"),
                             InfoTable("Rarity List", {"ID", "Rarity"}, {60, 200}, &Trainer::rarityList));
        buff = ui.subInput("Card Buff", IntInput("1", "0", "5"),
                           InfoTable("Buff List", {"ID", "Buff"}, {60, 200}, &Trainer::buffList));
    }

    ui.toggle(
        "Enemies Always Foil",
        [](Trainer &t, bool enable, const Value &, std::string &message)
        { return t.foilEnemies(enable, message); },
        "Enemies Always Foil Info"
    );

    ui.toggle(
        "Invincible Heroes",
        [](Trainer &t, bool enable, const Value &, std::string &message)
        { return t.invincibleHeroes(enable, message); },
        "Invincible Heroes Info"
    );

    ui.toggle(
        "Cursor Damage/Healing Multiplier", FloatInput("10", "0", "999999999"),
        [](Trainer &t, bool enable, const Value &value, std::string &message)
        { return t.cursorMultiplier(enable, value.f(), message); }
    );
}
