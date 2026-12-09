// trainer.h
// The UI demo's Trainer: no game, no process, nothing injected. It has what TrainerApp.h asks of a
// trainer, answers every handler from here, and reports the game as always running.
//
// Because it has launchGame(), the window shows a cdp trainer's Launch Game and game path too. Two
// environment variables show that launcher's other states:
//
//   GCM_DEMO_PATH=<path>   the game path shown; "-" for none set yet, which shows the prompt
//   GCM_DEMO_NO_PATH=1     a launch that needs no path: Launch Game alone
#pragma once
#include <windows.h>
#include <chrono>
#include <cstdint>
#include <string>
#include <vector>
#include "Reading.h"

class Trainer
{
public:
    struct PayloadEvent
    {
        bool failure;
        uint64_t origin;
        std::string text;
    };

    std::string gamePath = []
    {
        char value[1024];
        const DWORD n = GetEnvironmentVariableA("GCM_DEMO_PATH", value, sizeof(value));
        if (n == 0 || n >= sizeof(value))
            return std::string("C:\\Program Files (x86)\\Steam\\steamapps\\common\\Example Game\\ExampleGame.exe");
        return value[0] == '-' ? std::string() : std::string(value, n);
    }();

    bool isProcessRunning() { return true; }
    unsigned getGameInstance() const { return 1; }
    std::wstring getProcessName() const { return L"ExampleGame.exe"; }
    DWORD getProcessId() const { return 4242; }
    void setCallOrigin(uint64_t origin) { callOrigin = origin; }

    /// What a payload reports after it answered: here, the late failure armed by lateFailure().
    std::vector<PayloadEvent> takePayloadEvents()
    {
        std::vector<PayloadEvent> events;
        if (lateDue && std::chrono::steady_clock::now() >= lateAt)
        {
            events.push_back({true, lateOrigin, "The game undid the change."});
            lateDue = false;
        }
        return events;
    }

    bool needsGamePath() const
    {
        char value[4];
        return GetEnvironmentVariableA("GCM_DEMO_NO_PATH", value, sizeof(value)) == 0;
    }
    bool launchGame() { return true; }
    void saveSettings() {}

    bool succeed(std::string &) { return true; }

    /// A refusal: the alert shows the generic line with this under it.
    bool refuse(std::string &message)
    {
        message = "The game refused the change.";
        return false;
    }

    /// Succeeds now, then fails 1.5 seconds later, as a held cheat whose upkeep stops working.
    bool lateFailure(bool enable, std::string &)
    {
        if (enable)
        {
            lateDue = true;
            lateOrigin = callOrigin;
            lateAt = std::chrono::steady_clock::now() + std::chrono::milliseconds(1500);
        }
        return true;
    }

    /// Fills whichever readings the watch has: a good one, a count that changes on every read, and
    /// a bad one.
    bool watch(Readings &readings, std::string &)
    {
        ++reads;
        readings[0] = {"Alive", Tone::Good};
        if (readings.size() > 1)
            readings[1] = {std::to_string(reads), Tone::Neutral};
        if (readings.size() > 2)
            readings[2] = {"Hostile", Tone::Bad};
        return true;
    }

    /// A lookup table's rows: one per line, fields separated by '>'.
    bool itemList(std::string &rows, std::string &)
    {
        for (int i = 0; i < 40; ++i)
            rows += std::to_string(100 + i) + ">Item " + std::to_string(i) + ">" + (i % 2 ? "Weapon" : "Armor") + "\n";
        return true;
    }

    bool levelList(std::string &rows, std::string &)
    {
        for (int i = 1; i <= 8; ++i)
            rows += std::to_string(i) + "\n";
        return true;
    }

private:
    uint64_t callOrigin = 0;
    bool lateDue = false;
    uint64_t lateOrigin = 0;
    std::chrono::steady_clock::time_point lateAt;
    int reads = 0;
};
