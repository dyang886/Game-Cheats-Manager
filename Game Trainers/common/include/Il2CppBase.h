// Il2CppBase.h
// The base for trainers whose cheats run in a C++ payload inside an IL2CPP Unity game (RUNTIME
// il2cpp): IL2CPP.cpp, built to IL2CPP.dll and carried as the IL2CPP_DLL resource. The trainer loads
// it into the game on the first call and calls its exports, which NativePayload.h answers - see
// "Payloads" in TrainerBase.h.
#pragma once

#include "TrainerBase.h"

class Il2CppBase : public TrainerBase
{
public:
    explicit Il2CppBase(const std::wstring &processIdentifier, bool useWindowTitle = false)
        : TrainerBase(processIdentifier, useWindowTitle)
    {
    }

    ~Il2CppBase() override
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
        if (!payload.base && !injectPayload("IL2CPP_DLL", L"IL2CPP.dll", payload))
            return false;

        std::string reply;
        return callPayload(payload, name, args, size, reply) && acceptReply(reply, message, data);
    }
};
