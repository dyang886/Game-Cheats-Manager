// Trainer.h
#pragma once

#include "MonoBase.h"

// Every cheat lives in the payload, Mono.cs, which also explains how each one reaches the game.
class Trainer : public MonoBase
{
public:
    Trainer() : MonoBase(L"Mad Island.exe") {} // x64
    ~Trainer() override = default;

    bool godMode(bool enable, std::string &message)
    {
        return invokeCheat("SetGodMode", {enable}, message);
    }

    bool setHealth(bool enable, int health, std::string &message)
    {
        return invokeCheat("SetHealth", {enable, health}, message);
    }

    bool maxFood(bool enable, std::string &message)
    {
        return invokeCheat("SetMaxFood", {enable}, message);
    }

    bool maxWater(bool enable, std::string &message)
    {
        return invokeCheat("SetMaxWater", {enable}, message);
    }

    bool setSpeedMultiplier(bool enable, float multiplier, std::string &message)
    {
        return invokeCheat("SetSpeedMultiplier", {enable, multiplier}, message);
    }

    bool setDamageMultiplier(bool enable, float multiplier, std::string &message)
    {
        return invokeCheat("SetDamageMultiplier", {enable, multiplier}, message);
    }

    bool infiniteDurability(bool enable, std::string &message)
    {
        return invokeCheat("SetInfiniteDurability", {enable}, message);
    }

    bool setStatusPoints(int points, std::string &message)
    {
        return invokeCheat("SetStatusPoints", {points}, message);
    }

    bool setSkillPoints(int points, std::string &message)
    {
        return invokeCheat("SetSkillPoints", {points}, message);
    }

    // Pass the text through so a blank field stays distinct from an explicit zero.
    bool setNpcStats(const std::string &affection, const std::string &morale, const std::string &libido,
                     const std::string &pregnancy, std::string &message)
    {
        return invokeCheat("SetNpcStats", {affection, morale, libido, pregnancy}, message);
    }

    bool pregnancyList(std::string &rows, std::string &)
    {
        rows = "-1>Not pregnant\n12>New pregnancy\n9>25%\n6>50%\n3>75%\n0>Ready for delivery\n";
        return true;
    }

    bool freeCrafting(bool enable, std::string &message)
    {
        return invokeCheat("SetFreeCrafting", {enable}, message);
    }

    bool instantReviveAndRecruit(bool enable, std::string &message)
    {
        return invokeCheat("SetInstantReviveAndRecruit", {enable}, message);
    }

    bool forceSex(bool enable, std::string &message)
    {
        return invokeCheat("SetForceSex", {enable}, message);
    }

    bool forceNpcSex(bool mutualAffection, std::string &message)
    {
        return invokeCheat("ForceNpcSex", {mutualAffection}, message);
    }

    bool alwaysDay(bool enable, std::string &message)
    {
        return invokeCheat("SetAlwaysDay", {enable}, message);
    }
};
