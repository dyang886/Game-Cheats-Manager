#include "TrainerApp.h"

void register_cheats(TrainerUI &ui)
{
    ui.toggle(
        "God Mode",
        [](Trainer &t, bool enable, const Value &, std::string &message)
        { return t.setGodMode(enable, message); }
    );

    ui.toggle(
        "Set Health", IntInput("9999", "0", "999999999"),
        [](Trainer &t, bool enable, const Value &value, std::string &message)
        { return t.setHealth(enable, value.i(), message); }
    );

    ui.apply(
        "Set Max Health", IntInput("9999", "0", "999999999"),
        [](Trainer &t, const Value &value, std::string &message)
        { return t.setMaxHealth(value.i(), message); }
    );

    ui.toggle(
        "Weapon Damage Multiplier", FloatInput("10", "0", "99999999999999999999999999999999999999"),
        [](Trainer &t, bool enable, const Value &value, std::string &message)
        { return t.setWeaponDamageMultiplier(enable, value.f(), message); }
    );

    ui.toggle(
        "Ability Damage Multiplier", FloatInput("10", "0", "99999999999999999999999999999999999999"),
        [](Trainer &t, bool enable, const Value &value, std::string &message)
        { return t.setAbilityDamageMultiplier(enable, value.f(), message); }
    );

    ui.toggle(
        "Melee Damage Multiplier", FloatInput("10", "0", "99999999999999999999999999999999999999"),
        [](Trainer &t, bool enable, const Value &value, std::string &message)
        { return t.setMeleeDamageMultiplier(enable, value.f(), message); }
    );

    ui.toggle(
        "Critical Hit Chance Multiplier", FloatInput("10", "0", "99999999999999999999999999999999999999"),
        [](Trainer &t, bool enable, const Value &value, std::string &message)
        { return t.setCriticalHitChanceMultiplier(enable, value.f(), message); }
    );

    ui.toggle(
        "Critical Hit Damage Multiplier", FloatInput("10", "0", "99999999999999999999999999999999999999"),
        [](Trainer &t, bool enable, const Value &value, std::string &message)
        { return t.setCriticalHitDamageMultiplier(enable, value.f(), message); }
    );

    ui.toggle(
        "Firing Rate Multiplier", FloatInput("5", "0.01", "99999999999999999999999999999999999999"),
        [](Trainer &t, bool enable, const Value &value, std::string &message)
        { return t.setFiringRateMultiplier(enable, value.f(), message); }
    );

    ui.toggle(
        "Reload Time", FloatInput("0", "0", "999999999"),
        [](Trainer &t, bool enable, const Value &value, std::string &message)
        { return t.setReloadTime(enable, value.f(), message); }
    );

    ui.toggle(
        "Set Ammo", IntInput("999", "0", "999999999"),
        [](Trainer &t, bool enable, const Value &value, std::string &message)
        { return t.setAmmo(enable, value.i(), message); }
    );

    ui.toggle(
        "Movement Speed Multiplier", FloatInput("5", "0.01", "99999999999999999999999999999999999999"),
        [](Trainer &t, bool enable, const Value &value, std::string &message)
        { return t.setMovementSpeedMultiplier(enable, value.f(), message); }
    );

    ui.toggle(
        "No Ability / Melee Cooldown",
        [](Trainer &t, bool enable, const Value &, std::string &message)
        { return t.setNoAbilityMeleeCooldown(enable, message); }
    );

    ui.column(2);

    ui.apply(
        "Set Crystals", IntInput("99999", "0", "999999999"),
        [](Trainer &t, const Value &value, std::string &message)
        { return t.setCrystals(value.i(), message); }
    );

    ui.apply(
        "Set Keys", IntInput("999", "0", "999999999"),
        [](Trainer &t, const Value &value, std::string &message)
        { return t.setKeys(value.i(), message); }
    );

    {
        static SubInput rank;
        static SubToggle every_item;

        ui.apply(
            "Set Weapon / Ability Rank", IntInput("0", "0", "999999999"),
            [](Trainer &t, const Value &value, std::string &message)
            { return t.setWeaponAbilityMeleeRank(every_item.on() ? 0 : value.i(), rank.i(), every_item.on(), message); },
            InfoTable("Weapon / Ability / Melee List", {"Item ID", "Type", "Name", "Current Rank"}, {70, 80, 200, 110},
                      &Trainer::getWeaponAbilityMeleeList)
        );

        rank = ui.subInput("Rank", IntInput("1", "1", "8"),
                           InfoTable("Rank List", {"Rank ID", "Rank"}, {100, 234}, &Trainer::getRankList));
        every_item = ui.subToggle("Apply to All Weapons / Abilities / Melee");
    }

    ui.apply(
        "Unlock All Weapons (Non Permanent)",
        [](Trainer &t, const Value &, std::string &message)
        { return t.unlockAllWeapons(message); }
    );

    ui.apply(
        "Unlock All Melee (Non Permanent)",
        [](Trainer &t, const Value &, std::string &message)
        { return t.unlockAllMelee(message); }
    );

    ui.apply(
        "Unlock All Abilities (Non Permanent)",
        [](Trainer &t, const Value &, std::string &message)
        { return t.unlockAllAbilities(message); }
    );

    ui.apply(
        "Unlock All Cosmetics (Non Permanent)",
        [](Trainer &t, const Value &, std::string &message)
        { return t.unlockAllCosmetics(message); }
    );
}
