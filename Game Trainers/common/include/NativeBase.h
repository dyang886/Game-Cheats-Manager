// NativeBase.h
// The base for trainers whose cheats run in a C++ payload inside a game that is neither IL2CPP nor
// Unreal (RUNTIME native): Native.cpp, built to Native.dll and carried as the NATIVE_DLL resource.
// The trainer loads it into the game on the first call and calls its exports, which NativePayload.h
// answers - see "Payloads" in TrainerBase.h. For a cheat that has to follow the game's own data
// structures; one that only changes an instruction needs no payload (RUNTIME none, TrainerBase).
#pragma once

#include "TrainerBase.h"

class NativeBase : public TrainerBase
{
public:
    explicit NativeBase(const std::wstring &processIdentifier, bool useWindowTitle = false)
        : TrainerBase(processIdentifier, useWindowTitle)
    {
    }

    ~NativeBase() override
    {
        releasePayload(payload);
    }

protected:
    /// The payload went with the game, so a restarted game is given a fresh one on the next call.
    void detach() override
    {
        releasePayload(payload);
        TrainerBase::detach();
    }

    /// Calls the export name with args - a plain struct the export reads as its thread parameter,
    /// copied into the game for the call - and passes its answer on: true for "OK", or for
    /// "OK:<data>" with the data in *data; otherwise false with the answer in message. A call that
    /// could not be made leaves message empty and its reason on stderr.
    template <typename Args>
    bool invokeCheat(const char *name, const Args &args, std::string &message, std::string *data = nullptr)
    {
        static_assert(std::is_trivially_copyable_v<Args>, "the arguments are copied into the game byte for byte");
        return invoke(name, &args, sizeof(Args), message, data);
    }

    /// As above, for an export that takes no arguments.
    bool invokeCheat(const char *name, std::string &message, std::string *data = nullptr)
    {
        return invoke(name, nullptr, 0, message, data);
    }

private:
    Payload payload;

    bool invoke(const char *name, const void *args, size_t size, std::string &message, std::string *data)
    {
        message.clear();
        if (!payload.base && !injectPayload("NATIVE_DLL", L"Native.dll", payload))
            return false;

        std::string reply;
        return callPayload(payload, name, args, size, reply) && acceptReply(reply, message, data);
    }
};
