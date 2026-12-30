// GodotBridge.cpp
// The native half of a Godot trainer, loaded into the game by GodotBase.h. It compiles the trainer's
// GDScript in the running game, adds it to the scene tree as a node, and calls its functions. What a
// function returns is the call's answer (see PayloadChannel.h). The trainer runs these exports, each
// on a thread it starts in the game:
//
//   LoadCheats   compiles the script and adds its node, in place of one an earlier trainer left
//   CallCheat    calls one of the node's functions
//
// Both hand their work to the game's main thread, where the engine and the game's own scripts run; see
// "The game's main thread". Godot 4.2 or later, 64-bit.
//
// How it reaches the engine: Godot has a C interface for native extensions, functions it looks up by
// name for each extension it loads. An exported game keeps all of it, whether it uses an extension or
// not, but exports none of it. So the bridge finds the functions through the engine's own list of
// them; see "The engine's extension interface". Their names and meaning do not change between Godot
// versions, so nothing here belongs to one build of a game.
#include <Windows.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <cwchar>
#include <map>
#include <mutex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "GodotCall.h"
#include "NativePayload.h"

#ifndef _WIN64
#error GodotBridge reads the engine's x64 code
#endif

namespace
{
/// The answer to a call that came too early. A translations.json key.
constexpr const char *kStillLoading = "The game is still loading. Try again in a moment.";

/// The answer to a call that failed the way that would have crashed the game. A translations.json key.
constexpr const char *kCrashed = "The cheat crashed inside the game. Please restart the game.";

// ================================================================================================
// The engine's extension interface
// ================================================================================================
// When it starts, the engine registers each interface function under its name, one after the other:
//
//     lea  rdx, "variant_call"        the name, made into a StringName
//     call ...
//     lea  rdx, gdextension_variant_call
//     call register_interface_function
//
// So the code address loaded next after a name is that name's function. The types and the meaning of
// each function are in Godot's core/extension/gdextension_interface.h.

struct CallError
{
    int32_t error; // 0 when the call was made
    int32_t argument;
    int32_t expected;
};

struct GodotVersion
{
    uint32_t major, minor, patch;
    const char *text;
};

/// Godot's Variant::Type, as far as it is used here.
enum VariantType : int32_t
{
    TypeBool = 1,
    TypeInt = 2,
    TypeFloat = 3,
    TypeString = 4,
    TypeStringName = 21,
    TypeObject = 24,
};

using VariantFromType = void (*)(void *variant, void *value);
using Destructor = void (*)(void *value);

struct Interface
{
    void (*get_godot_version)(GodotVersion *version);
    void (*string_name_new_with_utf8_chars)(void *name, const char *text);
    void (*string_new_with_utf8_chars)(void *string, const char *text);
    int64_t (*string_to_utf8_chars)(const void *string, char *text, int64_t size);
    void *(*global_get_singleton)(const void *name);
    void *(*object_get_instance_from_id)(uint64_t id);
    void (*variant_call)(void *self, const void *method, const void *const *arguments, int64_t count, void *result, CallError *error);
    void (*variant_destroy)(void *variant);
    void (*variant_stringify)(const void *variant, void *string);
    int32_t (*variant_get_type)(const void *variant);
    uint8_t (*variant_booleanize)(const void *variant);
    VariantFromType (*get_variant_from_type_constructor)(int32_t type);
    Destructor (*variant_get_ptr_destructor)(int32_t type);
};

Interface g_engine{};

struct Section
{
    const uint8_t *begin;
    const uint8_t *end;
    bool code;

    bool contains(const uint8_t *address) const { return address >= begin && address < end; }
};

std::vector<Section> SectionsOf(HMODULE module)
{
    const auto *base = reinterpret_cast<const uint8_t *>(module);
    const auto *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(base);
    const auto *nt = reinterpret_cast<const IMAGE_NT_HEADERS *>(base + dos->e_lfanew);
    const IMAGE_SECTION_HEADER *header = IMAGE_FIRST_SECTION(nt);

    std::vector<Section> sections;
    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++header)
    {
        // Only what the file fills: the rest of a section starts as zeros and holds no names or code.
        const DWORD size = (std::min)(header->Misc.VirtualSize, header->SizeOfRawData);
        if (size == 0 || !(header->Characteristics & IMAGE_SCN_MEM_READ))
            continue;
        const uint8_t *begin = base + header->VirtualAddress;
        sections.push_back({begin, begin + size, (header->Characteristics & IMAGE_SCN_MEM_EXECUTE) != 0});
    }
    return sections;
}

constexpr ptrdiff_t kLeaSize = 7;

/// What the instruction at code points at when it is "lea <64-bit register>, [rip + distance]", else nullptr.
const uint8_t *LeaTarget(const uint8_t *code)
{
    if ((code[0] & 0xFB) != 0x48 || code[1] != 0x8D || (code[2] & 0xC7) != 0x05)
        return nullptr;
    int32_t distance;
    std::memcpy(&distance, code + 3, sizeof(distance));
    return code + kLeaSize + distance;
}

/// Finds the function registered under each name. A name that is not registered is not in the result.
std::map<std::string_view, void *> FindInterface(const std::vector<std::string_view> &names)
{
    constexpr ptrdiff_t kReach = 96; // from a name to its function: a call and a few moves

    const std::vector<Section> sections = SectionsOf(GetModuleHandleW(nullptr));
    const auto inCode = [&](const uint8_t *address)
    { return std::any_of(sections.begin(), sections.end(), [&](const Section &s) { return s.code && s.contains(address); }); };

    // Every place each name's text ends a string. The end of a longer name is one of them, but no
    // code refers to that.
    std::map<const uint8_t *, std::string_view> texts;
    for (const Section &section : sections)
    {
        if (section.code)
            continue;
        const std::string_view data(reinterpret_cast<const char *>(section.begin), section.end - section.begin);
        for (const std::string_view name : names)
        {
            const std::string terminated = std::string(name) + '\0';
            for (size_t at = data.find(terminated); at != data.npos; at = data.find(terminated, at + 1))
                texts[section.begin + at] = name;
        }
    }

    std::map<std::string_view, void *> found;
    for (const Section &section : sections)
    {
        if (!section.code)
            continue;
        for (const uint8_t *code = section.begin; code + kLeaSize <= section.end; ++code)
        {
            const uint8_t *target = LeaTarget(code);
            const auto text = target ? texts.find(target) : texts.end();
            if (text == texts.end())
                continue;

            const uint8_t *limit = (std::min)(code + kReach, section.end - kLeaSize);
            for (const uint8_t *next = code + kLeaSize; next <= limit; ++next)
            {
                const uint8_t *loaded = LeaTarget(next);
                if (loaded && inCode(loaded))
                {
                    found[text->second] = const_cast<uint8_t *>(loaded);
                    break;
                }
            }
        }
    }
    return found;
}

/// Fills g_engine. Throws with what is missing when this is not a Godot game the bridge can use.
void FindEngine()
{
#define GCM_FUNCTION(name) {#name, reinterpret_cast<void **>(&g_engine.name)}
    const std::vector<std::pair<std::string_view, void **>> functions = {
        GCM_FUNCTION(get_godot_version),
        GCM_FUNCTION(string_name_new_with_utf8_chars),
        GCM_FUNCTION(string_new_with_utf8_chars),
        GCM_FUNCTION(string_to_utf8_chars),
        GCM_FUNCTION(global_get_singleton),
        GCM_FUNCTION(object_get_instance_from_id),
        GCM_FUNCTION(variant_call),
        GCM_FUNCTION(variant_destroy),
        GCM_FUNCTION(variant_stringify),
        GCM_FUNCTION(variant_get_type),
        GCM_FUNCTION(variant_booleanize),
        GCM_FUNCTION(get_variant_from_type_constructor),
        GCM_FUNCTION(variant_get_ptr_destructor),
    };
#undef GCM_FUNCTION

    std::vector<std::string_view> names;
    for (const auto &[name, slot] : functions)
        names.push_back(name);

    const std::map<std::string_view, void *> found = FindInterface(names);
    std::vector<void *> addresses;
    for (const auto &[name, slot] : functions)
    {
        const auto function = found.find(name);
        if (function == found.end())
            throw std::runtime_error("This game's Godot engine has no " + std::string(name) + " the bridge can find.");
        *slot = function->second;
        addresses.push_back(function->second);
    }

    // Each has an address of its own, or what was found is not the list it was taken for.
    std::sort(addresses.begin(), addresses.end());
    if (std::adjacent_find(addresses.begin(), addresses.end()) != addresses.end())
        throw std::runtime_error("This game's Godot engine lists its functions in a way the bridge does not know.");

    GodotVersion version{};
    g_engine.get_godot_version(&version);
    if (version.major != 4)
        throw std::runtime_error("This game does not run on Godot 4.");
    gcm::Log() << "[+] Found the engine's interface: " << (version.text ? version.text : "Godot 4");
}

/// Calls a method, or returns false when it crashed. An exported game leaves out GDScript's checks, so
/// a script that calls a method on null reads address 0. Left alone, Windows would drop that exception
/// at the edge of the timer callback the call runs in (see "The game's main thread"), and with it the
/// rest of the call: the trainer would wait for an answer that never comes.
bool CallGuarded(void *self, const void *method, const void *const *arguments, int64_t count, void *result, CallError *error)
{
    __try
    {
        g_engine.variant_call(self, method, arguments, count, result, error);
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

/// Gets a singleton, or nullptr also when a game that is quitting has taken its engine down.
void *SingletonGuarded(const void *name)
{
    __try
    {
        return g_engine.global_get_singleton(name);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return nullptr;
    }
}

// ================================================================================================
// Godot's values
// ================================================================================================

/// A StringName or a String: Godot keeps both as one pointer.
template <VariantType Type>
class Text
{
public:
    Text() = default; // what Godot takes as unset, for a function that fills it

    explicit Text(const char *text)
    {
        if constexpr (Type == TypeStringName)
            g_engine.string_name_new_with_utf8_chars(&content, text);
        else
            g_engine.string_new_with_utf8_chars(&content, text);
    }

    ~Text()
    {
        static const Destructor destroy = g_engine.variant_get_ptr_destructor(Type);
        destroy(&content);
    }

    Text(const Text &) = delete;
    Text &operator=(const Text &) = delete;

    void *data() { return &content; }

private:
    void *content = nullptr;
};

using GodotName = Text<TypeStringName>;
using GodotString = Text<TypeString>;

/// Any value of the engine's. Nil when default made, which in Godot is all zeros.
class Variant
{
public:
    Variant() = default;
    Variant(const Variant &) = delete;
    Variant &operator=(const Variant &) = delete;

    /// Godot moves its own Variants in memory byte for byte, so this may too.
    Variant(Variant &&other) noexcept
        : content(other.content)
    {
        other.content = {};
    }

    ~Variant()
    {
        g_engine.variant_destroy(content.data());
    }

    static Variant Of(const GodotCall::Value &value)
    {
        if (const bool *flag = std::get_if<bool>(&value))
        {
            uint8_t content = *flag;
            return From(TypeBool, &content);
        }
        if (const int *number = std::get_if<int>(&value))
        {
            int64_t content = *number;
            return From(TypeInt, &content);
        }
        if (const double *real = std::get_if<double>(&value))
        {
            double content = *real;
            return From(TypeFloat, &content);
        }
        GodotString text(std::get<std::string>(value).c_str());
        return From(TypeString, text.data());
    }

    static Variant OfObject(void *object)
    {
        return object ? From(TypeObject, &object) : Variant();
    }

    static Variant Singleton(const char *name)
    {
        GodotName key(name);
        Variant singleton = OfObject(SingletonGuarded(key.data()));
        if (!singleton)
            throw std::runtime_error(std::string("The game has no ") + name + " object.");
        return singleton;
    }

    /// Whether GDScript would take it as true: an object that is there, a number that is not 0.
    explicit operator bool() const { return g_engine.variant_booleanize(content.data()) != 0; }

    bool isString() const { return g_engine.variant_get_type(content.data()) == TypeString; }

    /// As str() in GDScript.
    std::string text() const
    {
        GodotString string;
        g_engine.variant_stringify(content.data(), string.data());
        std::string utf8(static_cast<size_t>(g_engine.string_to_utf8_chars(string.data(), nullptr, 0)), '\0');
        g_engine.string_to_utf8_chars(string.data(), utf8.data(), static_cast<int64_t>(utf8.size()));
        return utf8;
    }

    /// Calls a method of the value. Throws when it has none that takes these arguments, or crashed.
    Variant call(const char *method, const std::vector<const Variant *> &arguments = {})
    {
        std::vector<const void *> pointers;
        for (const Variant *argument : arguments)
            pointers.push_back(argument->content.data());

        GodotName name(method);
        Variant result;
        CallError error{};
        if (!CallGuarded(content.data(), name.data(), pointers.data(), static_cast<int64_t>(pointers.size()), result.content.data(), &error))
            throw std::runtime_error(kCrashed);
        if (error.error != 0)
            throw std::runtime_error(std::string("Godot could not call ") + method + "() with " +
                                     std::to_string(arguments.size()) + " arguments (error " + std::to_string(error.error) + ").");
        return result;
    }

    Variant call(const char *method, const GodotCall::Value &argument)
    {
        const Variant value = Of(argument);
        return call(method, {&value});
    }

private:
    // 24 bytes, or 40 in an engine built with double precision.
    alignas(8) std::array<uint8_t, 40> content{};

    static Variant From(VariantType type, void *value)
    {
        Variant variant;
        g_engine.get_variant_from_type_constructor(type)(variant.content.data(), value);
        return variant;
    }
};

// ================================================================================================
// The cheats' node
// ================================================================================================
// All of this runs on the main thread.

uint64_t g_nodeId = 0;

/// The node, or nil when there is none: not loaded yet, or gone with the scene tree as the game quits.
Variant CheatsNode()
{
    return Variant::OfObject(g_nodeId ? g_engine.object_get_instance_from_id(g_nodeId) : nullptr);
}

/// The scene tree's root, or nil when the game has no scene tree: it is still starting, or quitting.
Variant TreeRoot()
{
    Variant tree = Variant::Singleton("Engine").call("get_main_loop");
    Variant root = tree ? tree.call("get_root") : Variant();
    return root && root.call("is_inside_tree") ? std::move(root) : Variant();
}

/// A game that is quitting takes its whole scene tree down, and the engine after it.
bool IsQuitting()
{
    try
    {
        return !TreeRoot();
    }
    catch (const std::exception &)
    {
        return true;
    }
}

std::string LoadScript(const std::string &source)
{
    Variant root = TreeRoot();
    if (!root)
        return kStillLoading;

    // The script of an earlier run of the trainer, which may be another version of it.
    if (Variant old = CheatsNode())
        old.call("free");
    g_nodeId = 0;

    Variant script = Variant::Singleton("ClassDB").call("instantiate", std::string("GDScript"));
    if (!script)
        return "This game's Godot engine cannot run GDScript.";
    script.call("set_source_code", source);
    if (const Variant error = script.call("reload"))
        return "The cheats do not fit this version of the game (GDScript error " + error.text() + "). The game's log has the line.";

    Variant node = script.call("new");
    if (!node)
        return "The game could not create the cheats' node.";
    node.call("set_name", std::string("GCM"));
    node.call("set_process_mode", 3); // PROCESS_MODE_ALWAYS: also while the game is paused
    root.call("add_child", {&node});
    if (!node.call("is_inside_tree"))
    {
        node.call("free");
        return "The game did not take the cheats' node.";
    }

    g_nodeId = std::stoull(node.call("get_instance_id").text());
    gcm::Log("[+] The cheats run in the game.");
    return gcm::kOk;
}

/// call is the function's name, then its arguments.
std::string CallFunction(const std::vector<GodotCall::Value> &call)
{
    const std::string &function = std::get<std::string>(call.at(0));
    Variant node = CheatsNode();
    if (!node)
        return GodotCall::kNotLoaded;

    std::vector<Variant> values;
    values.reserve(call.size());
    std::vector<const Variant *> arguments;
    for (size_t i = 1; i < call.size(); ++i)
        arguments.push_back(&values.emplace_back(Variant::Of(call[i])));

    // In an exported game a GDScript error is at most a line in the game's log, so a function that went
    // wrong is one that returns something other than an answer.
    const Variant answer = node.call(function.c_str(), arguments);
    if (!answer.isString())
        return function + "() gave no answer. The game's log may say why.";
    return answer.text();
}

/// Passes on what the script has said since the last time; see GodotPayload.gd.
void TakeEvents()
{
    Variant node = CheatsNode();
    if (g_nodeId && !node)
    {
        g_nodeId = 0;
        if (!IsQuitting())
            gcm::ReportFailure(0, "The game removed the cheats from its scene tree.");
    }
    while (node)
    {
        const std::string event = node.call("gcm_take_event").text();
        if (event.empty())
            return;
        if (event[0] == 'F')
            gcm::ReportFailure(0, event.substr(1));
        else
            gcm::Log(event.substr(1));
    }
}

// ================================================================================================
// The game's main thread
// ================================================================================================
// The engine reads the main thread's window messages between frames, never in the middle of one, and
// dispatches them. So a timer of that thread is a call from the right place at the right time, many
// times a second, and it needs no change to the game's code. A timer belongs to the thread that starts
// it, so the first call gets there through a message hook, once.

constexpr DWORD kMainThreadWaitMs = 2000; // the longest a game takes to read a message, unless it is loading
constexpr UINT kTimerMs = 10;

std::atomic<bool> g_timerRuns{false};
HANDLE g_timerStarted = nullptr;

void CALLBACK OnTimer(HWND, UINT, UINT_PTR, DWORD)
{
    gcm::RunQueued();
    try
    {
        TakeEvents();
    }
    catch (const std::exception &e)
    {
        gcm::ReportFrameFailure(e.what());
    }
}

LRESULT CALLBACK OnMessage(int code, WPARAM removed, LPARAM message)
{
    if (code >= 0 && !g_timerRuns)
    {
        g_timerRuns = SetTimer(nullptr, 0, kTimerMs, OnTimer) != 0;
        SetEvent(g_timerStarted);
    }
    return CallNextHookEx(nullptr, code, removed, message);
}

/// The game's window, whose thread is the main one. nullptr while there is none yet.
HWND GameWindow()
{
    HWND found = nullptr;
    EnumWindows(
        [](HWND window, LPARAM result) -> BOOL
        {
            DWORD process = 0;
            wchar_t name[32] = L"";
            GetWindowThreadProcessId(window, &process);
            if (process != GetCurrentProcessId() || !GetClassNameW(window, name, ARRAYSIZE(name)) || wcscmp(name, L"Engine") != 0)
                return TRUE;
            *reinterpret_cast<HWND *>(result) = window;
            return FALSE;
        },
        reinterpret_cast<LPARAM>(&found));
    return found;
}

/// Finds the engine and gets onto its main thread, once. Returns "OK", or why it cannot yet.
std::string EnsureReady()
{
    static std::mutex mutex;
    static bool engineFound = false;
    std::lock_guard<std::mutex> lock(mutex);
    if (g_timerRuns)
        return gcm::kOk;

    if (!engineFound)
    {
        FindEngine();
        engineFound = true;
    }

    const HWND window = GameWindow();
    if (!window)
        return kStillLoading;
    if (!g_timerStarted)
        g_timerStarted = CreateEventW(nullptr, FALSE, FALSE, nullptr);

    const HHOOK hook = SetWindowsHookExW(WH_GETMESSAGE, OnMessage, nullptr, GetWindowThreadProcessId(window, nullptr));
    if (!hook)
        return "Could not reach the game's main thread. Error: " + std::to_string(GetLastError());
    PostMessageW(window, WM_NULL, 0, 0);
    WaitForSingleObject(g_timerStarted, kMainThreadWaitMs);
    UnhookWindowsHookEx(hook);
    return g_timerRuns ? gcm::kOk : kStillLoading;
}

/// The shape of both exports: work, given the call's arguments, runs on the main thread.
DWORD OnMainThread(LPVOID raw, std::string (*work)(const std::vector<GodotCall::Value> &))
{
    return gcm::Serve(raw,
                      [&]() -> std::string
                      {
                          const std::vector<GodotCall::Value> values = GodotCall::Read(static_cast<PayloadChannel::Call *>(raw) + 1);
                          const std::string readiness = EnsureReady();
                          if (readiness != gcm::kOk)
                              return readiness;
                          return gcm::RunCheat([values, work] { return work(values); });
                      });
}
} // namespace

// ================================================================================================
// What the trainer runs
// ================================================================================================

extern "C" __declspec(dllexport) DWORD WINAPI LoadCheats(LPVOID call)
{
    return OnMainThread(call, [](const std::vector<GodotCall::Value> &values) { return LoadScript(std::get<std::string>(values.at(0))); });
}

extern "C" __declspec(dllexport) DWORD WINAPI CallCheat(LPVOID call)
{
    return OnMainThread(call, CallFunction);
}
