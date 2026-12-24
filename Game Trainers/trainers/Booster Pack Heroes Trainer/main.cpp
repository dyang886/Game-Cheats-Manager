#include "TrainerApp.h"

void register_cheats(TrainerUI &ui)
{
    ui.toggle(
        "Invincible Tower",
        [](Trainer &t, bool enable, const Value &, std::string &message)
        { return t.invincibleTower(enable, message); }
    );

    ui.toggle(
        "Set Coins", IntInput("99999", "0", "999999999"),
        [](Trainer &t, bool enable, const Value &value, std::string &message)
        { return t.setCoins(enable, value.i(), message); }
    );

    ui.toggle(
        "Set Mastery", IntInput("99999", "0", "999999999"),
        [](Trainer &t, bool enable, const Value &value, std::string &message)
        { return t.setMastery(enable, value.i(), message); }
    );

    ui.toggle(
        "Set Foilium", IntInput("99999", "0", "999999999"),
        [](Trainer &t, bool enable, const Value &value, std::string &message)
        { return t.setFoilium(enable, value.i(), message); }
    );

    ui.toggle(
        "Set Skulls", IntInput("99999", "0", "999999999"),
        [](Trainer &t, bool enable, const Value &value, std::string &message)
        { return t.setSkulls(enable, value.i(), message); }
    );

    ui.toggle(
        "Set Fruits", IntInput("99999", "0", "999999999"),
        [](Trainer &t, bool enable, const Value &value, std::string &message)
        { return t.setFruits(enable, value.i(), message); }
    );

    ui.toggle(
        "Set Shards", IntInput("99999", "0", "999999999"),
        [](Trainer &t, bool enable, const Value &value, std::string &message)
        { return t.setShards(enable, value.i(), message); }
    );

    ui.toggle(
        "Set Zenith", IntInput("99999", "0", "999999999"),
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

    ui.toggle(
        "Invincible Heroes",
        [](Trainer &t, bool enable, const Value &, std::string &message)
        { return t.invincibleHeroes(enable, message); },
        "Invincible Heroes Info"
    );

    ui.toggle(
        "Cursor Damage Multiplier", FloatInput("5", "0", "999999999"),
        [](Trainer &t, bool enable, const Value &value, std::string &message)
        { return t.cursorDamage(enable, value.f(), message); }
    );
}
