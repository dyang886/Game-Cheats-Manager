#include "TrainerApp.h"

void register_cheats(TrainerUI &ui)
{
    ui.toggle(
        "God Mode",
        [](Trainer &t, bool enable, const Value &, std::string &message)
        { return t.toggleGodMode(enable, message); }
    );

    ui.toggle(
        "Set Health", IntInput("100", "1", "999999"),
        [](Trainer &t, bool enable, const Value &value, std::string &message)
        { return t.setHealth(enable, value.i(), message); }
    );

    ui.toggle(
        "No Clip",
        [](Trainer &t, bool enable, const Value &, std::string &message)
        { return t.toggleNoClip(enable, message); }
    );

    ui.toggle(
        "Infinite Ammo",
        [](Trainer &t, bool enable, const Value &, std::string &message)
        { return t.toggleInfiniteAmmo(enable, message); }
    );

    ui.toggle(
        "No Ability Recharge",
        [](Trainer &t, bool enable, const Value &, std::string &message)
        { return t.toggleNoAbilityRecharge(enable, message); }
    );

    ui.toggle(
        "Infinite Rerolls",
        [](Trainer &t, bool enable, const Value &, std::string &message)
        { return t.toggleInfiniteRerolls(enable, message); }
    );

    ui.toggle(
        "Infinite Banishes",
        [](Trainer &t, bool enable, const Value &, std::string &message)
        { return t.toggleInfiniteBanishes(enable, message); }
    );

    ui.toggle(
        "Start Run With Stored Gun",
        [](Trainer &t, bool enable, const Value &, std::string &message)
        { return t.toggleStartWithStoredGun(enable, message); },
        "Start Run With Stored Gun Info"
    );

    ui.toggle(
        "Set Coins", IntInput("99999", "0", "999999999"),
        [](Trainer &t, bool enable, const Value &value, std::string &message)
        { return t.setCoins(enable, value.i(), message); }
    );

    ui.toggle(
        "Set Nux", IntInput("99999", "0", "999999999"),
        [](Trainer &t, bool enable, const Value &value, std::string &message)
        { return t.setNux(enable, value.i(), message); }
    );

    ui.toggle(
        "Set Adamantite", IntInput("99999", "0", "999999999"),
        [](Trainer &t, bool enable, const Value &value, std::string &message)
        { return t.setAdamantite(enable, value.i(), message); }
    );

    ui.toggle(
        "Set Firestone", IntInput("99999", "0", "999999999"),
        [](Trainer &t, bool enable, const Value &value, std::string &message)
        { return t.setFirestone(enable, value.i(), message); }
    );

    ui.column(2);

    ui.toggle(
        "Damage Multiplier", FloatInput("2", "0.1", "100"),
        [](Trainer &t, bool enable, const Value &value, std::string &message)
        { return t.setDamageMultiplier(enable, value.f(), message); }
    );

    ui.toggle(
        "Fire Rate Multiplier", FloatInput("2", "0.1", "100"),
        [](Trainer &t, bool enable, const Value &value, std::string &message)
        { return t.setFireRateMultiplier(enable, value.f(), message); }
    );

    ui.toggle(
        "Bullet Count Multiplier", FloatInput("2", "0.1", "100"),
        [](Trainer &t, bool enable, const Value &value, std::string &message)
        { return t.setBulletCountMultiplier(enable, value.f(), message); }
    );

    ui.toggle(
        "Bullet Size Multiplier", FloatInput("2", "0.1", "100"),
        [](Trainer &t, bool enable, const Value &value, std::string &message)
        { return t.setBulletSizeMultiplier(enable, value.f(), message); }
    );

    ui.toggle(
        "Critical Chance Multiplier", FloatInput("2", "0.1", "100"),
        [](Trainer &t, bool enable, const Value &value, std::string &message)
        { return t.setCritChanceMultiplier(enable, value.f(), message); }
    );

    ui.toggle(
        "Move Speed Multiplier", FloatInput("2", "0.1", "100"),
        [](Trainer &t, bool enable, const Value &value, std::string &message)
        { return t.setMoveSpeedMultiplier(enable, value.f(), message); }
    );

    ui.toggle(
        "Vision Range Multiplier", FloatInput("2", "0.1", "100"),
        [](Trainer &t, bool enable, const Value &value, std::string &message)
        { return t.setVisionRangeMultiplier(enable, value.f(), message); }
    );

    ui.toggle(
        "Collection Range Multiplier", FloatInput("2", "0.1", "100"),
        [](Trainer &t, bool enable, const Value &value, std::string &message)
        { return t.setCollectionRangeMultiplier(enable, value.f(), message); }
    );

    ui.toggle(
        "XP Gain Multiplier", FloatInput("2", "0.1", "100"),
        [](Trainer &t, bool enable, const Value &value, std::string &message)
        { return t.setXPGainMultiplier(enable, value.f(), message); }
    );

    ui.toggle(
        "Capture Speed Multiplier", FloatInput("2", "0.1", "100"),
        [](Trainer &t, bool enable, const Value &value, std::string &message)
        { return t.setCaptureSpeedMultiplier(enable, value.f(), message); },
        "Capture Speed Multiplier Info"
    );
}
