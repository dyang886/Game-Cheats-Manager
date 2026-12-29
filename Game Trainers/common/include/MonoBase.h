// MonoBase.h
// The base for trainers whose cheats run in a C# payload inside a Unity Mono game (RUNTIME mono):
// Mono.cs, compiled with MonoPayload.cs to Mono.dll and carried as the MONO_DLL resource, with
// MonoBridge.dll (the MONOBRIDGE_DLL resource, built from MonoBridge.cpp) to load and call it.
//
// On the first call the trainer loads the bridge into the game, has it load the payload, and calls
// GCMInjection.Initialize(), both on the game's main thread. A game that is still starting refuses that
// call with "The game is still loading. Try again in a moment.", and the next one tries again.
//
// Every cheat is then a static method of GCMInjection that returns its answer - "OK", "OK:<data>" or
// the reason it refused - which the bridge hands back as the call's answer (see PayloadChannel.h) and
// invokeCheat() passes on. The payload's log, and any failure that comes after an answer, arrive
// through takePayloadEvents() like any payload's.
#pragma once

#include "TrainerBase.h"
#include <variant>

class MonoBase : public TrainerBase
{
public:
    using Param = std::variant<int, float, std::string>;

    explicit MonoBase(const std::wstring &processIdentifier, bool useWindowTitle = false)
        : TrainerBase(processIdentifier, useWindowTitle)
    {
    }

    ~MonoBase() override
    {
        release();
    }

protected:
    /// The bridge and the payload went with the game, so a restarted game is set up afresh on the
    /// next call.
    void detach() override
    {
        release();
        TrainerBase::detach();
    }

    /// As below, for a method that takes no arguments.
    bool invokeCheat(const std::string &method, std::string &message, std::string *data = nullptr)
    {
        return invokeCheat(method, {}, message, data);
    }

    /// Calls GCMInjection.<method>(params...) and passes its answer on: true for "OK", or for
    /// "OK:<data>" with the data in *data; otherwise false with the answer in message. A call that
    /// could not be made leaves message empty and its reason on stderr.
    bool invokeCheat(const std::string &method, const std::vector<Param> &params, std::string &message, std::string *data = nullptr)
    {
        message.clear();
        if (!ready && !setUp(message))
            return false;

        std::string reply;
        return invokeMethod("InvokeMethodThread", method, params, reply) && acceptReply(reply, message, data);
    }

private:
    static constexpr const char *PAYLOAD_CLASS = "GCMInjection";

    // These mirror MonoBridge.cpp, which reads them in the game. Each opens with the call's
    // PayloadChannel::Call; the strings and values they point to follow them in the same block.

    struct LoadAssemblyParams
    {
        PayloadChannel::Call call;
        const char *path; // UTF-8
    };

    struct ParamValue
    {
        enum Type
        {
            INT,
            FLOAT,
            STRING
        } type;
        union
        {
            int i;
            float f;
            const char *s;
        };
    };

    struct InvokeMethodParams
    {
        PayloadChannel::Call call;
        const char *namespaceName;
        const char *className;
        const char *methodName;
        int paramCount;
        ParamValue *paramValues;
    };

    bool ready = false; // the bridge and the payload are in, and Initialize() has run
    Payload bridge;
    std::wstring assemblyPath;

    /// Each step once: a step that failed is tried again on the next call, the ones before it are
    /// kept. False with the reason in message when the game refused, or on stderr.
    bool setUp(std::string &message)
    {
        if (!hProcess)
        {
            std::cerr << "[!] The game is not running.\n";
            return false;
        }
        if (!bridge.base && !injectPayload("MONOBRIDGE_DLL", L"MonoBridge.dll", bridge))
            return false;
        if (assemblyPath.empty() && !loadAssembly(message))
            return false;

        std::string reply;
        if (!invokeMethod("InvokeMethodOnMainThread", "Initialize", {}, reply) || !acceptReply(reply, message))
            return false;

        ready = true;
        return true;
    }

    void release()
    {
        ready = false;
        releasePayload(bridge);
        removeExtracted(assemblyPath);
        assemblyPath.clear();
    }

    bool loadAssembly(std::string &message)
    {
        assemblyPath = extractResource("MONO_DLL", L"Mono.dll");
        if (assemblyPath.empty())
            return false;

        // Mono takes a path as UTF-8; the path follows the block.
        const std::string path = toUtf8(assemblyPath);
        std::vector<BYTE> block(sizeof(LoadAssemblyParams) + path.size() + 1);
        LPVOID remote = allocInGame(block.size());
        if (!remote)
            return false;

        auto *params = reinterpret_cast<LoadAssemblyParams *>(block.data());
        params->path = reinterpret_cast<const char *>(static_cast<BYTE *>(remote) + sizeof(LoadAssemblyParams));
        std::memcpy(block.data() + sizeof(LoadAssemblyParams), path.c_str(), path.size() + 1);

        std::string reply;
        if (!runBridge("LoadAssemblyOnMainThread", remote, block, "Loading the payload", reply) || !acceptReply(reply, message))
        {
            removeExtracted(assemblyPath);
            assemblyPath.clear();
            return false;
        }
        return true;
    }

    /// Calls GCMInjection.<method>(params...) through the bridge's exportName, which says on what
    /// thread, with its answer in reply. False, with the reason on stderr, when the method could not be
    /// found or run, or threw.
    bool invokeMethod(const char *exportName, const std::string &method, const std::vector<Param> &params, std::string &reply)
    {
        // The block, then the class and method names, the argument values, and the strings they
        // point to - all at the addresses they will have in the game.
        size_t size = sizeof(InvokeMethodParams) + 1 + std::strlen(PAYLOAD_CLASS) + 1 + method.size() + 1 + sizeof(ParamValue) * params.size();
        for (const Param &param : params)
            if (const std::string *text = std::get_if<std::string>(&param))
                size += text->size() + 1;

        std::vector<BYTE> block(size);
        LPVOID remote = allocInGame(size);
        if (!remote)
            return false;

        size_t offset = sizeof(InvokeMethodParams);
        auto place = [&](const void *data, size_t length)
        {
            std::memcpy(block.data() + offset, data, length);
            const auto address = reinterpret_cast<uintptr_t>(remote) + offset;
            offset += length;
            return address;
        };

        auto *invoke = reinterpret_cast<InvokeMethodParams *>(block.data());
        invoke->namespaceName = reinterpret_cast<const char *>(place("", 1));
        invoke->className = reinterpret_cast<const char *>(place(PAYLOAD_CLASS, std::strlen(PAYLOAD_CLASS) + 1));
        invoke->methodName = reinterpret_cast<const char *>(place(method.c_str(), method.size() + 1));
        invoke->paramCount = static_cast<int>(params.size());

        const size_t valuesOffset = offset;
        std::vector<ParamValue> values(params.size());
        offset += sizeof(ParamValue) * params.size();
        for (size_t i = 0; i < params.size(); ++i)
        {
            if (const int *number = std::get_if<int>(&params[i]))
            {
                values[i].type = ParamValue::INT;
                values[i].i = *number;
            }
            else if (const float *real = std::get_if<float>(&params[i]))
            {
                values[i].type = ParamValue::FLOAT;
                values[i].f = *real;
            }
            else
            {
                const std::string &text = std::get<std::string>(params[i]);
                values[i].type = ParamValue::STRING;
                values[i].s = reinterpret_cast<const char *>(place(text.c_str(), text.size() + 1));
            }
        }
        if (!values.empty())
            std::memcpy(block.data() + valuesOffset, values.data(), sizeof(ParamValue) * values.size());
        invoke->paramValues = reinterpret_cast<ParamValue *>(reinterpret_cast<uintptr_t>(remote) + valuesOffset);

        const std::string what = std::string(PAYLOAD_CLASS) + "." + method;
        if (!runBridge(exportName, remote, block, what, reply))
            return false;
        if (reply.empty())
        {
            std::cerr << "[!] " << what << " returned without an answer.\n";
            return false;
        }
        return true;
    }

    /// Runs the bridge's export on block at remote. The bridge returns 0 with the method's answer
    /// in reply, or 1 with the reason it could not make the call there instead, which goes to
    /// stderr - its first line; the console has the rest.
    bool runBridge(const char *exportName, LPVOID remote, std::vector<BYTE> &block, const std::string &what, std::string &reply)
    {
        const uintptr_t start = payloadExport(bridge, exportName);
        if (!start)
        {
            VirtualFreeEx(hProcess, remote, 0, MEM_RELEASE);
            return false;
        }

        DWORD exitCode = 0;
        if (!runCall(start, remote, block, what, exitCode, reply))
            return false;
        if (exitCode == 0)
            return true;

        const std::string reason = reply.substr(0, reply.find_first_of("\r\n"));
        std::cerr << "[!] " << what << " failed: " << (reason.empty() ? "the bridge gave no reason" : reason) << "\n";
        reply.clear();
        return false;
    }
};
