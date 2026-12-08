// Trainer.h
#pragma once

#include "MonoBase.h"

class Trainer : public MonoBase
{
public:
    Trainer() : MonoBase(L"DREDGE.exe") {} // x86
    ~Trainer() override = default;

    bool godMode(bool enable, std::string &message)
    {
        return invokeCheat("SetGodMode", {enable}, message);
    }

    // Sanity is computed on the x87 stack and stored to [edi+18] in two JIT-compiled places. Both
    // caves drop the computed value and load the cheat's instead.
    inline bool setSanity(float newVal)
    {
        // fstp dword ptr [edi+18] ; fld dword ptr [edi+18]
        if (!hookCode("SetSanity_1", CodeSite::aob(nullptr, "D9 5F 18 D9 47 18 D9 1C 24 8D"), 6,
                      [newVal](CaveBuilder &cave)
                      {
                          cave.bytes({0xDD, 0xD8})                   // fstp st(0)
                              .bytes({0xD9, 0x05}).address("sanity") // fld dword ptr [sanity]
                              .original()                            // fstp dword ptr [edi+18] ; fld dword ptr [edi+18]
                              .jmpBack()
                              .label("sanity")
                              .value(newVal);
                      }))
            return false;

        // call <compute sanity> - the call is relocated into the cave
        if (!hookCode("SetSanity_2", CodeSite::aob(nullptr, "E8 ?? ?? ?? ?? D9 5F 18 8B 05"), 5,
                      [newVal](CaveBuilder &cave)
                      {
                          cave.call(cave.originalBranchTarget(1))
                              .bytes({0xDD, 0xD8})                   // fstp st(0)
                              .bytes({0xD9, 0x05}).address("sanity") // fld dword ptr [sanity]
                              .jmpBack()
                              .label("sanity")
                              .value(newVal);
                      }))
        {
            disable("SetSanity_1");
            return false;
        }
        return true;
    }

    // Movement multiplies by [edi+48] (fld dword ptr [edi+48] ; fmulp); the cave sets it first.
    inline bool setMovementSpeed(float newVal)
    {
        return hookCode("SetMovementSpeed", CodeSite::aob(nullptr, "D9 47 48 DE C9 D9 9D"), 5,
                        [newVal](CaveBuilder &cave)
                        {
                            cave.bytes({0x50})                        // push eax
                                .bytes({0xA1}).address("speed")       // mov eax,[speed]
                                .bytes({0x89, 0x47, 0x48})            // mov [edi+48],eax
                                .bytes({0x58})                        // pop eax
                                .original()                           // fld dword ptr [edi+48] ; fmulp st(1),st(0)
                                .jmpBack()
                                .label("speed")
                                .value(newVal);
                        });
    }

    // DLL injection methods

    /// Feeds the Spawn Item lookup table: one row per line, '>'-separated, named in the game's
    /// current language.
    bool getItemList(std::string &rows, std::string &message)
    {
        return invokeCheat("GetItemList", message, &rows);
    }

    bool spawnItem(int itemIndex, std::string &message)
    {
        return invokeCheat("SpawnItem", {itemIndex}, message);
    }

    bool addFunds(float amount, std::string &message)
    {
        return invokeCheat("AddFunds", {amount}, message);
    }

    bool repairAll(std::string &message)
    {
        return invokeCheat("RepairAll", message);
    }

    bool restockAll(std::string &message)
    {
        return invokeCheat("RestockAll", message);
    }

    bool clearWeather(std::string &message)
    {
        return invokeCheat("ClearWeather", message);
    }

    bool freezeTime(bool freeze, std::string &message)
    {
        return invokeCheat("FreezeTime", {freeze}, message);
    }
};
