// MonoBridge.cpp
// The native half of a Mono trainer, loaded into the game by MonoBase.h. It loads the trainer's C#
// payload (Mono.dll) into the game's root domain and calls its static methods, each on a thread the
// trainer starts. What a method returns is the call's answer (see PayloadChannel.h).
//
// The payload reaches the rest of the channel through the exports below, which MonoPayload.cs
// declares with [DllImport("MonoBridge.dll")]:
//
//   WriteLog(text)              a line for the trainer's console
//   WriteFailure(origin, text)  something answered OK went wrong later
//   CallOrigin()                the origin of the call running on this thread; 0 on any other
//
// LoadAssemblyThread and InvokeMethodThread return 0 when the call was made, InvokeMethodThread with
// the method's answer in the block's reply. Otherwise they return 1 with the reason in reply instead -
// "Failed to find class" or a managed exception, say - so a call that never reached the payload
// still says why.
#include <Windows.h>
#include <cstring>
#include <string>
#include <vector>

#include "PayloadChannel.h"

using MonoDomain = void;
using MonoAssembly = void;
using MonoImage = void;
using MonoClass = void;
using MonoMethod = void;
using MonoObject = void;
using MonoString = void;
using MonoThread = void;

// The blocks below mirror MonoBase.h, which writes them into the game.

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

struct LoadAssemblyParams
{
    PayloadChannel::Call call;
    const char *path; // UTF-8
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

struct MonoApi
{
    MonoDomain *(*getRootDomain)();
    MonoThread *(*threadAttach)(MonoDomain *);
    MonoAssembly *(*assemblyOpen)(const char *, void *);
    MonoImage *(*getImage)(MonoAssembly *);
    MonoClass *(*classFromName)(MonoImage *, const char *, const char *);
    MonoMethod *(*getMethod)(MonoClass *, const char *, int);
    MonoObject *(*runtimeInvoke)(MonoMethod *, void *, void **, MonoObject **);
    MonoString *(*stringNew)(MonoDomain *, const char *);
    MonoClass *(*objectGetClass)(MonoObject *);
    MonoClass *(*stringClass)();
    char *(*stringToUtf8)(MonoString *);
    void (*monoFree)(void *);
};

static MonoDomain *g_domain = nullptr;
static MonoAssembly *g_loadedAssembly = nullptr;
static PayloadChannel::EventWriter g_events;
static thread_local uint64_t t_origin = 0;

template <typename T>
static T GetMonoProc(HMODULE module, const char *name)
{
    return reinterpret_cast<T>(GetProcAddress(module, name));
}

static bool ResolveMonoApi(MonoApi &api)
{
    HMODULE monoModule = GetModuleHandleA("mono-2.0-bdwgc.dll");
    if (!monoModule)
        return false;

    api.getRootDomain = GetMonoProc<MonoDomain *(*)()>(monoModule, "mono_get_root_domain");
    api.threadAttach = GetMonoProc<MonoThread *(*)(MonoDomain *)>(monoModule, "mono_thread_attach");
    api.assemblyOpen = GetMonoProc<MonoAssembly *(*)(const char *, void *)>(monoModule, "mono_assembly_open");
    api.getImage = GetMonoProc<MonoImage *(*)(MonoAssembly *)>(monoModule, "mono_assembly_get_image");
    api.classFromName = GetMonoProc<MonoClass *(*)(MonoImage *, const char *, const char *)>(monoModule, "mono_class_from_name");
    api.getMethod = GetMonoProc<MonoMethod *(*)(MonoClass *, const char *, int)>(monoModule, "mono_class_get_method_from_name");
    api.runtimeInvoke = GetMonoProc<MonoObject *(*)(MonoMethod *, void *, void **, MonoObject **)>(monoModule, "mono_runtime_invoke");
    api.stringNew = GetMonoProc<MonoString *(*)(MonoDomain *, const char *)>(monoModule, "mono_string_new");
    api.objectGetClass = GetMonoProc<MonoClass *(*)(MonoObject *)>(monoModule, "mono_object_get_class");
    api.stringClass = GetMonoProc<MonoClass *(*)()>(monoModule, "mono_get_string_class");
    api.stringToUtf8 = GetMonoProc<char *(*)(MonoString *)>(monoModule, "mono_string_to_utf8");
    api.monoFree = GetMonoProc<void (*)(void *)>(monoModule, "mono_free");

    return api.getRootDomain && api.threadAttach && api.assemblyOpen && api.getImage && api.classFromName &&
           api.getMethod && api.runtimeInvoke && api.stringNew && api.objectGetClass && api.stringClass &&
           api.stringToUtf8 && api.monoFree;
}

/// C# hands strings over as UTF-16 (CharSet.Unicode), so text in any language survives; the channel
/// carries UTF-8.
static std::string Utf8(const wchar_t *text)
{
    if (!text || !*text)
        return "";
    const int size = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
    std::string utf8(size > 0 ? size - 1 : 0, '\0');
    if (size > 1)
        WideCharToMultiByte(CP_UTF8, 0, text, -1, utf8.data(), size, nullptr, nullptr);
    return utf8;
}

// WINAPI, since that is what a [DllImport] calls by default - which on x86 is not the C default.

extern "C" __declspec(dllexport) void WINAPI WriteLog(const wchar_t *text)
{
    g_events.write(PayloadChannel::Log, 0, Utf8(text));
}

extern "C" __declspec(dllexport) void WINAPI WriteFailure(uint64_t origin, const wchar_t *text)
{
    g_events.write(PayloadChannel::Failure, origin, Utf8(text));
}

extern "C" __declspec(dllexport) uint64_t WINAPI CallOrigin()
{
    return t_origin;
}

static void Log(const std::string &message)
{
    g_events.write(PayloadChannel::Log, 0, "[MonoBridge] " + message);
}

/// Logs the reason, leaves it in the call's reply for the trainer, and returns 1.
static DWORD Fail(PayloadChannel::Call &call, const std::string &reason)
{
    Log("[!] " + reason);
    PayloadChannel::SetReply(call, reason.c_str(), reason.size());
    return 1;
}

/// The root domain, with the calling thread attached to it; nullptr with the reason in error.
static MonoDomain *AttachToMono(MonoApi &api, std::string &error)
{
    if (!ResolveMonoApi(api))
    {
        error = "The game has no Mono runtime the bridge can use (mono-2.0-bdwgc.dll).";
        return nullptr;
    }

    if (!g_domain)
        g_domain = api.getRootDomain();
    if (!g_domain)
    {
        error = "Mono has no root domain yet.";
        return nullptr;
    }

    api.threadAttach(g_domain);
    return g_domain;
}

/// A managed string as UTF-8.
static std::string ToUtf8(MonoString *text, const MonoApi &api)
{
    char *utf8 = api.stringToUtf8(text);
    if (!utf8)
        return "";
    std::string copy = utf8;
    api.monoFree(utf8);
    return copy;
}

/// The exception's ToString(), or what can be said without it.
static std::string DescribeException(MonoObject *exc, const MonoApi &api)
{
    MonoClass *excClass = api.objectGetClass(exc);
    MonoMethod *toString = excClass ? api.getMethod(excClass, "ToString", 0) : nullptr;
    MonoObject *nestedExc = nullptr;
    MonoObject *text = toString ? api.runtimeInvoke(toString, exc, nullptr, &nestedExc) : nullptr;
    const std::string description = text && !nestedExc ? ToUtf8(text, api) : "";
    return description.empty() ? "The method threw an exception, and it could not be described." : description;
}

extern "C" __declspec(dllexport) DWORD WINAPI LoadAssemblyThread(LPVOID lpParam)
{
    auto *params = static_cast<LoadAssemblyParams *>(lpParam);
    if (!params || !params->path)
        return 1;

    MonoApi api{};
    std::string error;
    if (!AttachToMono(api, error))
        return Fail(params->call, error);

    g_loadedAssembly = api.assemblyOpen(params->path, nullptr);
    if (!g_loadedAssembly)
        return Fail(params->call, std::string("Mono could not load ") + params->path);

    return 0;
}

extern "C" __declspec(dllexport) DWORD WINAPI InvokeMethodThread(LPVOID lpParam)
{
    auto *params = static_cast<InvokeMethodParams *>(lpParam);
    if (!params)
        return 1;
    PayloadChannel::Call &call = params->call;

    MonoApi api{};
    std::string error;
    if (!AttachToMono(api, error))
        return Fail(call, error);

    if (!g_loadedAssembly)
        return Fail(call, "The payload is not loaded.");

    MonoImage *image = api.getImage(g_loadedAssembly);
    if (!image)
        return Fail(call, "The payload has no image.");

    // A payload class that will not load is nearly always a reference the game does not have, such
    // as netstandard.dll; scripts/verify_payload.ps1 lists them.
    MonoClass *klass = api.classFromName(image, params->namespaceName, params->className);
    if (!klass)
        return Fail(call, std::string("Failed to find class ") + params->className +
                              " in the payload - it references something the game does not have.");

    MonoMethod *method = api.getMethod(klass, params->methodName, params->paramCount);
    if (!method)
        return Fail(call, std::string("Failed to find method ") + params->className + "." + params->methodName +
                              " taking " + std::to_string(params->paramCount) + " arguments.");

    std::vector<void *> args(params->paramCount);
    for (int i = 0; i < params->paramCount; ++i)
    {
        ParamValue &pv = params->paramValues[i];
        switch (pv.type)
        {
        case ParamValue::INT:
            args[i] = &pv.i;
            break;
        case ParamValue::FLOAT:
            args[i] = &pv.f;
            break;
        case ParamValue::STRING:
            args[i] = api.stringNew(g_domain, pv.s);
            if (!args[i])
                return Fail(call, "Mono could not create a string argument.");
            break;
        default:
            return Fail(call, "Unsupported argument type.");
        }
    }

    // The method reads its origin through CallOrigin() on this same thread.
    t_origin = call.origin;
    MonoObject *exc = nullptr;
    MonoObject *result = api.runtimeInvoke(method, nullptr, args.empty() ? nullptr : args.data(), &exc);
    t_origin = 0;

    if (exc)
        return Fail(call, DescribeException(exc, api));
    if (result && api.objectGetClass(result) != api.stringClass())
        return Fail(call, std::string(params->className) + "." + params->methodName + " does not return a string.");

    const std::string answer = result ? ToUtf8(result, api) : "";
    PayloadChannel::SetReply(call, answer.c_str(), answer.size());
    return 0;
}
