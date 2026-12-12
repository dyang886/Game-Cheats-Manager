// trainer.h
#pragma once

#include <cstdint>

#include "Il2CppBase.h"

class Trainer : public Il2CppBase
{
public:
    Trainer() : Il2CppBase(L"Rizline.exe") {} // x64
    ~Trainer() override = default;

    /// The life bar never runs out, in normal play and in challenges, so a song cannot fail. Every
    /// judgement still counts as it would - a miss is a miss for the combo, the counts and the score -
    /// and the bar stays full. A result set while it is on cannot fail either.
    bool godMode(bool enable, std::string &message)
    {
        return invokeCheat("GodMode", {enable, 0, 0, 0}, message);
    }

    /// From the song list: plays the selected chart and ends its song as soon as it starts, as a run
    /// with this many Bads and Misses and every other note perfect. The game takes it from there as
    /// after any song - the result screen, the best score merged and saved, achievements and stats -
    /// so 0 and 0 is an all perfect. The rest follows from the game's judging rules with the misses
    /// and Bads spread evenly through the song; the run fails only if the life bar could not have
    /// lasted even with Riz Time healing it in time. Refused anywhere but the song list, with more
    /// misses than the chart has notes, and with the Auto Play mod on (an auto-played song records
    /// nothing). Other mods apply as they would to a played song. The game merges a run into the
    /// chart's best score by keeping the higher score and rate, and Hit, Bad and Miss only with a
    /// higher score; with overwrite, the run replaces the best score instead, so it can go down. A mod
    /// that lowers the score makes the game record nothing, and then the best score stays.
    bool setResult(int bad, int miss, bool overwrite, std::string &message)
    {
        return invokeCheat("SetResult", {true, bad, miss, overwrite}, message);
    }

private:
    /// Mirrors CheatArgs in IL2CPP.cpp, which receives it byte for byte as its thread parameter.
    struct CheatArgs
    {
        int32_t enable = 0;
        int32_t bad = 0;
        int32_t miss = 0;
        int32_t overwrite = 0;
    };

    /// Lets the cheats above pass CheatArgs as a braced list; the base sends it and passes the
    /// payload's answer on.
    bool invokeCheat(const char *name, const CheatArgs &args, std::string &message)
    {
        return Il2CppBase::invokeCheat(name, args, message);
    }
};
