// GodotBase.h
// The base for trainers whose cheats run as GDScript inside a Godot 4 game (RUNTIME godot): Godot.gd,
// carried as the GODOT_GD resource and joined with the shared GodotPayload.gd (GODOTPAYLOAD_GD), with
// GodotBridge.dll (GODOTBRIDGE_DLL, built from GodotBridge.cpp) to run it.
//
// On the first call the trainer loads the bridge into the game and hands it the script, which the
// bridge compiles there and adds to the game's scene tree as a node of its own. A game that is still
// starting refuses that call with "The game is still loading. Try again in a moment.", and the next
// one tries again.
//
// Every cheat is then a function of that script that returns its answer - "OK", "OK:<data>" or the
// reason it refused - which invokeCheat() passes on. What the script says later, through log_line()
// and report_frame_failure(), arrives through takePayloadEvents() like any payload's.
#pragma once

#include "GodotCall.h"
#include "TrainerBase.h"
#include <algorithm>

class GodotBase : public TrainerBase
{
public:
    using Param = GodotCall::Value;

    explicit GodotBase(const std::wstring &processIdentifier, bool useWindowTitle = false)
        : TrainerBase(processIdentifier, useWindowTitle)
    {
    }

    ~GodotBase() override
    {
        release();
    }

protected:
    /// The bridge and the script went with the game, so a restarted game is set up afresh on the
    /// next call.
    void detach() override
    {
        release();
        TrainerBase::detach();
    }

    /// As below, for a function that takes no arguments.
    bool invokeCheat(const std::string &function, std::string &message, std::string *data = nullptr)
    {
        return invokeCheat(function, {}, message, data);
    }

    /// Calls Godot.gd's function(params...) on the game's main thread and passes its answer on: true
    /// for "OK", or for "OK:<data>" with the data in *data; otherwise false with the answer in
    /// message. A call that could not be made leaves message empty and its reason on stderr.
    bool invokeCheat(const std::string &function, const std::vector<Param> &params, std::string &message, std::string *data = nullptr)
    {
        std::vector<Param> call{function};
        call.insert(call.end(), params.begin(), params.end());

        for (bool again = false;; again = true)
        {
            message.clear();
            if (!ready && !setUp(message))
                return false;
            if (invoke("CallCheat", call, message, data))
                return true;
            if (message != GodotCall::kNotLoaded || again)
                return false;
            ready = false;
        }
    }

private:
    bool ready = false; // the bridge is in and the script runs
    Payload bridge;

    bool setUp(std::string &message)
    {
        if (!hProcess)
        {
            std::cerr << "[!] The game is not running.\n";
            return false;
        }
        if (!bridge.base && !injectPayload("GODOTBRIDGE_DLL", L"GodotBridge.dll", bridge))
            return false;

        // One script, the trainer's part first, so that the line an error names is Godot.gd's.
        std::string script(resourceData("GODOT_GD"));
        const std::string_view shared = resourceData("GODOTPAYLOAD_GD");
        if (script.empty() || shared.empty())
        {
            std::cerr << "[!] The trainer has no script for the game.\n";
            return false;
        }
        script += "\n\n";
        script += shared;
        script.erase(std::remove(script.begin(), script.end(), '\r'), script.end());

        ready = invoke("LoadCheats", {script}, message, nullptr);
        return ready;
    }

    bool invoke(const char *exportName, const std::vector<Param> &params, std::string &message, std::string *data)
    {
        const std::string block = GodotCall::Write(params);
        std::string reply;
        return callPayload(bridge, exportName, block.data(), block.size(), reply) && acceptReply(reply, message, data);
    }

    void release()
    {
        ready = false;
        releasePayload(bridge);
    }
};
