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

    bool freeCrafting(bool enable, std::string &message)
    {
        return invokeCheat("SetFreeCrafting", {enable}, message);
    }

    bool instantRecruitAlly(bool enable, std::string &message)
    {
        return invokeCheat("SetInstantRecruitAlly", {enable}, message);
    }

    bool forceSexButton(bool enable, std::string &message)
    {
        return invokeCheat("SetForceSexButton", {enable}, message);
    }

    bool alwaysDay(bool enable, std::string &message)
    {
        return invokeCheat("SetAlwaysDay", {enable}, message);
    }
};
