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
    /// cursor had. Ice around one breaks by itself too, once it has slid onto the screen. Ice around a
    /// hero or a monster stays up to the player.
    bool autoOpenPacks(bool enable, std::string &message)
    {
        return invokeCheat("AutoOpenPacks", {enable, 0, 0.0f}, message);
    }

    /// Packs draw only cards of one rarity, and what they give comes out buffed. Either half can be left
    /// to the game. Rarity 5 makes an Interloper of every pack that can hold one, also where the game
    /// has none left to show: it counts as found, as any other. A foil still needs its card discovered.
    bool setPackContents(bool enable, int rarity, int buff, std::string &message)
    {
        return invokeCheat("SetPackContents", {enable, rarity, 0.0f, buff}, message);
    }

    /// Both lists give the numbers IL2CPP.cpp's Rarity and Buff have.
    bool rarityList(std::string &rows, std::string &)
    {
        rows = "0>Any\n1>Common\n2>Rare\n3>Epic\n4>Legendary\n5>Interloper\n";
        return true;
    }

    bool buffList(std::string &rows, std::string &)
    {
        rows = "0>None\n1>Foil\n2>Giant\n3>Charged\n4>3 Legacy Stars\n5>All\n";
        return true;
    }

    /// One pack per line, as id>asset name; translations.json has the name the game shows.
    bool packList(std::string &rows, std::string &message)
    {
        return Il2CppBase::invokeCheat("GetPackList", message, &rows);
    }

    /// Every enemy that spawns or changes form while on is foil. One already there stays as it is, and so
    /// do bosses. A foil enemy drops Foilium only until its kind has dropped it a few times, as always.
    bool foilEnemies(bool enable, std::string &message)
    {
        return invokeCheat("FoilEnemies", {enable, 0, 0.0f}, message);
    }

    /// Hits, poison and the other effects that drain health take nothing from a hero or its shield,
    /// and a boss that would turn a grabbed hero into an egg, or a black hole that would devour one,
    /// lets it go instead. A hero can still be sacrificed, and a summon that lives for a set time still
    /// expires.
    bool invincibleHeroes(bool enable, std::string &message)
    {
        return invokeCheat("InvincibleHeroes", {enable, 0, 0.0f}, message);
    }

    /// Everything the cursor damages, monsters and packs alike, and what it heals heroes for where it
    /// heals them instead of damaging monsters. Its damage to confused heroes stays as it is.
    bool cursorMultiplier(bool enable, float multiplier, std::string &message)
    {
        return invokeCheat("CursorMultiplier", {enable, 0, multiplier}, message);
    }

private:
    /// Mirrors CheatArgs in IL2CPP.cpp, which receives it byte for byte as its thread parameter.
    struct CheatArgs
    {
        int32_t enable = 0;
        int32_t value = 0;
        float multiplier = 0.0f;
        int32_t buff = 0; // Set Pack Contents has two numbers: the rarity is its value
    };

    /// Lets the cheats above pass CheatArgs as a braced list; the base sends it and passes the
    /// payload's answer on.
    bool invokeCheat(const char *name, const CheatArgs &args, std::string &message)
    {
        return Il2CppBase::invokeCheat(name, args, message);
    }
};
