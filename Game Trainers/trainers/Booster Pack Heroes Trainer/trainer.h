// trainer.h
#pragma once

#include <cstdint>

#include "Il2CppBase.h"

class Trainer : public Il2CppBase
{
public:
    Trainer() : Il2CppBase(L"Booster Pack Heroes.exe") {} // x64
    ~Trainer() override = default;

    /// Hits still land on the tower - their numbers, sounds and the spikes' reflection stay - and take
    /// nothing from it or its shield, and a crumbling tower stops crumbling. A day can still be lost
    /// in the ways that are not damage: giving up with R, or having no hero left.
    bool invincibleTower(bool enable, std::string &message)
    {
        return invokeCheat("InvincibleTower", {enable, 0, 0.0f}, message);
    }

    /// Every currency is held at its number while on, so spending never lowers it.
    /// While coins are held, the shop's automatic spending of leftover coins before a battle is
    /// skipped: it buys until the coins run out, which would never happen.
    bool setCoins(bool enable, int value, std::string &message)
    {
        return invokeCheat("SetCoins", {enable, value, 0.0f}, message);
    }

    bool setMastery(bool enable, int value, std::string &message)
    {
        return invokeCheat("SetMastery", {enable, value, 0.0f}, message);
    }

    bool setFoilium(bool enable, int value, std::string &message)
    {
        return invokeCheat("SetFoilium", {enable, value, 0.0f}, message);
    }

    /// Spent in the graveyard's skill tree and on cursed relic packs.
    bool setSkulls(bool enable, int value, std::string &message)
    {
        return invokeCheat("SetSkulls", {enable, value, 0.0f}, message);
    }

    /// Spent in the nature skill tree.
    bool setFruits(bool enable, int value, std::string &message)
    {
        return invokeCheat("SetFruits", {enable, value, 0.0f}, message);
    }

    /// Spent in the frozen skill tree.
    bool setShards(bool enable, int value, std::string &message)
    {
        return invokeCheat("SetShards", {enable, value, 0.0f}, message);
    }

    /// Dropped by the last chapters' monsters. Nothing in 1.0.68d costs any.
    bool setZenith(bool enable, int value, std::string &message)
    {
        return invokeCheat("SetZenith", {enable, value, 0.0f}, message);
    }

    /// Drops one pack of the list into the battle, as a pack that a wave spawns. Refused outside a battle.
    bool spawnPack(int id, std::string &message)
    {
        return invokeCheat("SpawnPack", {true, id, 0.0f}, message);
    }

    /// Every booster pack and box of packs in a battle opens by itself once it has landed, as if the
    /// cursor had. One frozen in ice opens when the ice breaks, which stays up to the player.
    bool autoOpenPacks(bool enable, std::string &message)
    {
        return invokeCheat("AutoOpenPacks", {enable, 0, 0.0f}, message);
    }

    /// One pack per line, as id>asset name; translations.json has the name the game shows.
    bool packList(std::string &rows, std::string &message)
    {
        return Il2CppBase::invokeCheat("GetPackList", message, &rows);
    }

    /// Hits, poison and the other effects that drain health take nothing from a hero or its shield,
    /// and a boss that would turn a grabbed hero into an egg, or a black hole that would devour one,
    /// lets it go instead. A hero can still be sacrificed, and a summon that lives for a set time still
    /// expires.
    bool invincibleHeroes(bool enable, std::string &message)
    {
        return invokeCheat("InvincibleHeroes", {enable, 0, 0.0f}, message);
    }

    /// Everything the cursor damages, monsters and packs alike. Its damage to confused heroes stays as it is.
    bool cursorDamage(bool enable, float multiplier, std::string &message)
    {
        return invokeCheat("CursorDamage", {enable, 0, multiplier}, message);
    }

private:
    /// Mirrors CheatArgs in IL2CPP.cpp, which receives it byte for byte as its thread parameter.
    struct CheatArgs
    {
        int32_t enable = 0;
        int32_t value = 0;
        float multiplier = 0.0f;
    };

    /// Lets the cheats above pass CheatArgs as a braced list; the base sends it and passes the
    /// payload's answer on.
    bool invokeCheat(const char *name, const CheatArgs &args, std::string &message)
    {
        return Il2CppBase::invokeCheat(name, args, message);
    }
};
