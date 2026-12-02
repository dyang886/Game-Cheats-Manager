// trainer.h
#pragma once

#include <cstdint>

#include "Il2CppBase.h"
#include "Reading.h"

class Trainer : public Il2CppBase
{
public:
    Trainer() : Il2CppBase(L"ShiftAtMidnight.exe") {} // x64
    ~Trainer() override = default;

    /// Stamina stays at the player's maximum.
    bool toggleInfiniteStamina(bool enable, std::string &message)
    {
        return invokeCheat("InfiniteStamina", {enable}, message);
    }

    /// Held at the value every frame, and every hit on the player lands for nothing - so enemies
    /// still attack and the flinch still plays, but no single blow can down the player in between.
    bool setHealth(bool enable, int value, std::string &message)
    {
        return invokeCheat("SetHealth", {enable, value}, message);
    }

    /// The token balance. Set through the game's own token RPC, so both counters on screen follow.
    bool setTokens(bool enable, int value, std::string &message)
    {
        return invokeCheat("SetTokens", {enable, value}, message);
    }

    /// The store's money - the balance the shop computer spends from.
    bool setStoreBalance(bool enable, int value, std::string &message)
    {
        return invokeCheat("SetStoreBalance", {enable, value}, message);
    }

    /// The shop's refreshes left, the count a refresh is spent from. Set through the game's own RPC,
    /// so the counter on the shop screen follows.
    bool setShopRefreshes(bool enable, int value, std::string &message)
    {
        return invokeCheat("SetShopRefreshes", {enable, value}, message);
    }

    /// The player's own wallet, apart from the store's money: what the night's earnings go into and
    /// the pet's vet bills come out of. Kept in the save slot as well, so it survives a reload.
    bool setPersonalFunds(bool enable, int value, std::string &message)
    {
        return invokeCheat("SetPersonalFunds", {enable, value}, message);
    }

    /// The gun in hand. A magazine is never filled past its own size, since the HUD has one icon per
    /// round; the shotgun and SMG keep their reserve at the value instead.
    bool setAmmo(bool enable, int value, std::string &message)
    {
        return invokeCheat("SetAmmo", {enable, value}, message);
    }

    /// Scales walking, running and crouching alike. Switching it off puts the game's own 1 back.
    bool setMovementSpeed(bool enable, float value, std::string &message)
    {
        return invokeCheat("SetMovementSpeed", {enable, 0, value}, message);
    }

    /// Fills every product slot on every shelf, as stocking them by hand would.
    bool instantRestock(std::string &message)
    {
        return invokeCheat("InstantRestock", {}, message);
    }

    /// Removes the body parts a kill leaves behind - the trash the pet eats.
    bool cleanLimbs(std::string &message)
    {
        return invokeCheat("CleanLimbs", {}, message);
    }

    /// Mops everything the mop can: blood, the bathroom stains, and roaches.
    bool cleanFloorMesses(std::string &message)
    {
        return invokeCheat("CleanFloorMesses", {}, message);
    }

    /// The customer at the counter - the one a transaction is open for - and the driver of a car
    /// waiting outside. The game checks this same flag on each as they are let go, to count a
    /// doppelganger let through. Should two cars wait at once, a doppelganger in either one shows.
    bool readCustomers(Reading &counter, Reading &car, std::string &message)
    {
        std::string answer;
        if (!invokeCheat("ReadCustomers", {}, message, &answer))
            return false;

        // "<counter>,<car>"
        const size_t comma = answer.find(',');
        if (comma == std::string::npos)
        {
            message = "Unexpected reply from the game: " + answer;
            return false;
        }

        counter = customerReading(answer.substr(0, comma));
        car = customerReading(answer.substr(comma + 1));
        return true;
    }

private:
    /// The payload's customer code: 0 nobody there, 1 a person, 2 a doppelganger.
    static Reading customerReading(const std::string &code)
    {
        if (code == "2")
            return {"Doppelganger", Tone::Bad};
        if (code == "1")
            return {"Not a Doppelganger", Tone::Good};
        return {"No Customer", Tone::Neutral};
    }

    /// Mirrors CheatArgs in IL2CPP.cpp, which receives it byte for byte as its thread parameter.
    struct CheatArgs
    {
        int32_t enable = 0;
        int32_t i = 0;
        float f = 0.0f;
    };

    /// Every export answers "OK", "OK:<reading>" for a read, or the reason it refused, which is
    /// passed on as it is.
    bool invokeCheat(const char *name, CheatArgs args, std::string &message, std::string *reading = nullptr)
    {
        message.clear();

        if (!initializeDllInjection())
            return false;

        const std::string response = invokeMethodReturn(name, args);
        if (response == "OK")
            return true;

        if (reading && response.rfind("OK:", 0) == 0)
        {
            *reading = response.substr(3);
            return true;
        }

        message = response;
        return false;
    }
};
