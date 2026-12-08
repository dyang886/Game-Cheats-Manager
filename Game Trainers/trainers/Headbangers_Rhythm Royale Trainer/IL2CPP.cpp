// IL2CPP.cpp
// The payload injected into Headbangers: Rhythm Royale. Each export runs on a thread the trainer
// starts in the game and answers through gcm::Serve() (NativePayload.h): "OK", or the reason it
// refused.
//
// None of those threads touch the game. A held value is recorded and applied every frame from a hook
// on HBGGameManager.Update, which lives for the whole session, menus included; one that fails there
// is reported through gcm::ReportFrameFailure(). Every value goes through the same methods the game
// uses for it - HBGRewardsManager's setters and the stat manager's SetStatValue - so the save, the
// screens showing it and the unlocks tied to it all follow. Game methods are called through
// il2cpp_runtime_invoke, so a managed exception comes back as text rather than unwinding through here.
#pragma warning(disable : 4996)

#include <atomic>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>

#include "NativePayload.h"
#include "il2cpp/il2cpp.h"

using namespace IL2CPP;

/// Mirrors Trainer::CheatArgs in trainer.h, which copies it into the game byte for byte.
struct CheatArgs
{
    int32_t enable;
    int32_t i;
    float f;
};

namespace
{
// ================================================================================================
// Facts from the game's code that no name carries
// ================================================================================================

/// The stat HBGRewardsManager.get_BOTDVictories reads: the player's wins, which pick the belt shown
/// on the profile.
constexpr const char *kWinsStat = "CH_BOB_WIN";

/// HBGRewardsManager.SetXP takes the current season for this.
constexpr int kCurrentSeason = -1;

/// Frames between searches for the rewards manager while it cannot be found, such as during boot.
constexpr int kFindInterval = 60;

constexpr const char *kXPAlreadyAbove = "The season pass XP is already above that. The game never lowers it.";

// ================================================================================================
// What the cheats read and write, resolved by name once
// ================================================================================================

struct Game
{
    // UnityEngine
    int cachedPtr = 0;                             // Object.m_CachedPtr: zero once destroyed
    const MethodInfo *findObjectsOfType = nullptr; // Object.FindObjectsOfType(Type)

    // HBGRewardsManager: bread, season pass XP, and the stat manager the wins are kept in
    Il2CppObject *rewardsType = nullptr;
    const MethodInfo *getCrumbs = nullptr; // get_Crumbs()
    const MethodInfo *setCrumbs = nullptr; // SetCrumbs(int)
    const MethodInfo *getXP = nullptr;     // get_XP(): the current season's
    const MethodInfo *setXP = nullptr;     // SetXP(int xp, int season, bool processItems)
    const MethodInfo *maxXP = nullptr;     // get_MaxXPLimit()
    int statsManager = 0;                  // <T17StatsManager>k__BackingField: an IT17StatManager

    // IT17StatManager, called through the object's own implementation
    const MethodInfo *getStat = nullptr; // GetStatValue(string)
    const MethodInfo *setStat = nullptr; // SetStatValue(string statId, int value, bool allowDecrease)
    uintptr_t winsStat = 0;              // a strong handle on the string kWinsStat

    // The frame hook
    void *gameUpdate = nullptr; // HBGGameManager.Update()
};

Game g;

/// Looks members up by name and keeps a list of every one it could not find, so a game update that
/// renames something is reported in full rather than one name per attempt.
class Resolver
{
public:
    Il2CppClass *type(const char *assembly, const char *ns, const char *name)
    {
        const Il2CppAssembly *found = API::il2cpp_domain_assembly_open(domain, assembly);
        Il2CppClass *klass = found ? API::il2cpp_class_from_name(API::il2cpp_assembly_get_image(found), ns, name) : nullptr;
        if (!klass)
            miss(name);
        return klass;
    }

    int offset(Il2CppClass *klass, const char *name)
    {
        if (!klass)
            return 0;
        FieldInfo *found = API::il2cpp_class_get_field_from_name(klass, name);
        if (!found)
        {
            miss(klass, name);
            return 0;
        }
        return static_cast<int>(API::il2cpp_field_get_offset(found));
    }

    /// paramType tells apart overloads with the same count, such as GetStatValue(string) from
    /// GetStatValue(StatDefinition).
    const MethodInfo *method(Il2CppClass *klass, const char *name, int params, const char *paramType = nullptr)
    {
        if (!klass)
            return nullptr;

        void *iter = nullptr;
        while (const MethodInfo *candidate = API::il2cpp_class_get_methods(klass, &iter))
        {
            if (strcmp(API::il2cpp_method_get_name(candidate), name) != 0 ||
                static_cast<int>(API::il2cpp_method_get_param_count(candidate)) != params)
                continue;

            if (paramType)
            {
                char *typeName = API::il2cpp_type_get_name(API::il2cpp_method_get_param(candidate, 0));
                const bool matches = typeName && strcmp(typeName, paramType) == 0;
                if (typeName)
                    API::il2cpp_free(typeName);
                if (!matches)
                    continue;
            }
            return candidate;
        }

        miss(klass, name);
        return nullptr;
    }

    void *code(Il2CppClass *klass, const char *name, int params)
    {
        const MethodInfo *found = method(klass, name, params);
        return found ? reinterpret_cast<void *>(found->methodPointer) : nullptr;
    }

    /// The System.Type a FindObjectsOfType call takes.
    Il2CppObject *typeObject(Il2CppClass *klass)
    {
        return klass ? API::il2cpp_type_get_object(API::il2cpp_class_get_type(klass)) : nullptr;
    }

    const std::string &missing() const { return missing_; }

private:
    void miss(const char *name) { append(name); }
    void miss(Il2CppClass *klass, const char *member) { append(std::string(API::il2cpp_class_get_name(klass)) + "." + member); }
    void append(const std::string &name) { missing_ += missing_.empty() ? name : ", " + name; }

    std::string missing_;
};

bool Resolve(std::string &error)
{
    Resolver r;
    const char *unity = "UnityEngine.CoreModule";
    const char *game = "com.gleecheesestudio.hbg.runtime";

    Il2CppClass *object = r.type(unity, "UnityEngine", "Object");
    g.cachedPtr = r.offset(object, "m_CachedPtr");
    g.findObjectsOfType = r.method(object, "FindObjectsOfType", 1, "System.Type");

    Il2CppClass *rewards = r.type(game, "HBG.Managers", "HBGRewardsManager");
    g.rewardsType = r.typeObject(rewards);
    g.getCrumbs = r.method(rewards, "get_Crumbs", 0);
    g.setCrumbs = r.method(rewards, "SetCrumbs", 1);
    g.getXP = r.method(rewards, "get_XP", 0);
    g.setXP = r.method(rewards, "SetXP", 3);
    g.maxXP = r.method(rewards, "get_MaxXPLimit", 0);
    g.statsManager = r.offset(rewards, "<T17StatsManager>k__BackingField");

    Il2CppClass *stats = r.type(game, "HBG.API", "IT17StatManager");
    g.getStat = r.method(stats, "GetStatValue", 1, "System.String");
    g.setStat = r.method(stats, "SetStatValue", 3);

    Il2CppClass *gameManager = r.type(game, "HBG.Managers", "HBGGameManager");
    g.gameUpdate = r.code(gameManager, "Update", 0);

    if (!r.missing().empty())
    {
        error = "Not found in this version of the game: " + r.missing();
        return false;
    }

    // Made once and held, so every frame passes the same string instead of allocating one.
    g.winsStat = API::il2cpp_gchandle_new(reinterpret_cast<Il2CppObject *>(API::il2cpp_string_new(kWinsStat)), false);
    return true;
}

// ================================================================================================
// Reaching into objects
// ================================================================================================

template <class T>
T &At(void *object, int offset)
{
    return *reinterpret_cast<T *>(static_cast<char *>(object) + offset);
}

/// A Unity object whose native side still exists. A destroyed one keeps its managed shell, which C#
/// compares equal to null.
bool Alive(void *object)
{
    return object && At<void *>(object, g.cachedPtr) != nullptr;
}

int Length(Il2CppArray *array)
{
    return array ? static_cast<int>(array->max_length) : 0;
}

template <class T>
T *Items(Il2CppArray *array)
{
    return reinterpret_cast<T *>(reinterpret_cast<char *>(array) + sizeof(Il2CppArray));
}

/// Calls a game method through the runtime, so a managed exception comes back as its type and
/// message instead of unwinding through this DLL.
bool Invoke(const MethodInfo *method, void *self, void **params, std::string &error, Il2CppObject **result = nullptr)
{
    Il2CppException *exception = nullptr;
    Il2CppObject *value = API::il2cpp_runtime_invoke(method, self, params, &exception);
    if (exception)
    {
        char text[1024] = {};
        API::il2cpp_format_exception(exception, text, sizeof(text));
        error = text;
        return false;
    }
    if (result)
        *result = value;
    return true;
}

/// A method returning int, its result unboxed.
bool InvokeInt(const MethodInfo *method, void *self, void **params, int &value, std::string &error)
{
    Il2CppObject *boxed = nullptr;
    if (!Invoke(method, self, params, error, &boxed))
        return false;
    if (!boxed)
    {
        error = std::string(API::il2cpp_method_get_name(method)) + " returned nothing.";
        return false;
    }
    value = *static_cast<int *>(API::il2cpp_object_unbox(boxed));
    return true;
}

/// The method an object runs for an interface method it implements. il2cpp_runtime_invoke calls the
/// MethodInfo it is given as is, so an interface method has to be resolved to the object's first.
const MethodInfo *Implementation(void *self, const MethodInfo *declared)
{
    return API::il2cpp_object_get_virtual_method(static_cast<Il2CppObject *>(self), declared);
}

// ================================================================================================
// The rewards manager. It is injected into what uses it rather than kept in a static, so it is found
// in the scene and remembered through a weak handle, which comes back null once it is collected.
// Only ever touched on the main thread.
// ================================================================================================

uintptr_t g_rewards = 0;
int g_findCooldown = 0;

void *Rewards(bool now = false)
{
    if (g_rewards)
    {
        void *cached = API::il2cpp_gchandle_get_target(g_rewards);
        if (Alive(cached))
            return cached;
        API::il2cpp_gchandle_free(g_rewards);
        g_rewards = 0;
    }

    if (!now && g_findCooldown > 0)
    {
        --g_findCooldown;
        return nullptr;
    }
    g_findCooldown = kFindInterval;

    void *params[] = {g.rewardsType};
    Il2CppObject *result = nullptr;
    std::string error;
    if (!Invoke(g.findObjectsOfType, nullptr, params, error, &result))
    {
        gcm::ReportFrameFailure(error);
        return nullptr;
    }

    Il2CppArray *found = reinterpret_cast<Il2CppArray *>(result);
    for (int i = 0; i < Length(found); ++i)
    {
        Il2CppObject *rewards = Items<Il2CppObject *>(found)[i];
        if (Alive(rewards))
        {
            g_rewards = API::il2cpp_gchandle_new_weakref(rewards, false);
            return rewards;
        }
    }
    return nullptr;
}

// ================================================================================================
// What the trainer asked for. Written by the export threads, read by the game's main thread.
// ================================================================================================

struct Hold
{
    std::atomic<bool> on{false};
    std::atomic<int> i{0};
};

Hold g_bread, g_xp, g_wins;

// ================================================================================================
// Held values, applied every frame
// ================================================================================================

/// SetCrumbs stores the bread in the save and raises OnCrumbsChanged, which redraws the counters.
void HoldBread(void *rewards)
{
    if (!g_bread.on)
        return;

    int value = g_bread.i;
    int current = 0;
    std::string error;
    if (!InvokeInt(g.getCrumbs, rewards, nullptr, current, error))
    {
        gcm::ReportFrameFailure(error);
        return;
    }
    if (current == value)
        return;

    void *params[] = {&value};
    if (!Invoke(g.setCrumbs, rewards, params, error))
        gcm::ReportFrameFailure(error);
}

/// SetXP stores the season's XP and unlocks the season pass rewards of every level it passes. It only
/// ever raises XP, and never past the season's cap, so the value is capped the same way first - else
/// a value past the cap would be asked for again every frame.
void HoldXP(void *rewards)
{
    if (!g_xp.on)
        return;

    int cap = 0, current = 0;
    std::string error;
    if (!InvokeInt(g.maxXP, rewards, nullptr, cap, error) || !InvokeInt(g.getXP, rewards, nullptr, current, error))
    {
        gcm::ReportFrameFailure(error);
        return;
    }

    const int asked = g_xp.i;
    int value = asked < cap ? asked : cap;
    if (current >= value)
        return;

    int season = kCurrentSeason;
    bool processItems = true;
    void *params[] = {&value, &season, &processItems};
    if (!Invoke(g.setXP, rewards, params, error))
        gcm::ReportFrameFailure(error);
}

/// The wins are a stat. SetStatValue refuses while the player is signed out or spectating, and the
/// stat then stays as it is until the next frame it accepts.
void HoldWins(void *rewards)
{
    if (!g_wins.on)
        return;

    void *stats = At<void *>(rewards, g.statsManager);
    if (!Alive(stats)) // T17StatManager, the only implementation, is a MonoBehaviour
        return;

    void *id = API::il2cpp_gchandle_get_target(g.winsStat);
    int value = g_wins.i;
    int current = 0;
    std::string error;
    void *getParams[] = {id};
    if (!InvokeInt(Implementation(stats, g.getStat), stats, getParams, current, error))
    {
        gcm::ReportFrameFailure(error);
        return;
    }
    if (current == value)
        return;

    bool allowDecrease = true;
    void *setParams[] = {id, &value, &allowDecrease};
    if (!Invoke(Implementation(stats, g.setStat), stats, setParams, error))
        gcm::ReportFrameFailure(error);
}

/// Switching Set Season Pass XP on: refused when the save already has more XP than asked for, since
/// the game cannot take XP away. Before the rewards manager exists there is nothing to compare, and
/// the hold waits for it.
std::string EnableXP(int value)
{
    if (void *rewards = Rewards(true))
    {
        int current = 0;
        std::string error;
        if (!InvokeInt(g.getXP, rewards, nullptr, current, error))
            return error;
        if (current > value)
            return kXPAlreadyAbove;
    }

    g_xp.i = value;
    g_xp.on = true;
    return gcm::kOk;
}

// ================================================================================================
// Hooks
// ================================================================================================

typedef void (*Update_t)(void *self, const MethodInfo *method);
Update_t g_originalUpdate = nullptr;

/// Everything the cheats do to the game happens here, on the main thread, after the original Update.
void Detour_GameUpdate(void *self, const MethodInfo *method)
{
    g_originalUpdate(self, method);

    if (g_bread.on || g_xp.on || g_wins.on)
    {
        if (void *rewards = Rewards())
        {
            HoldBread(rewards);
            HoldXP(rewards);
            HoldWins(rewards);
        }
    }
    gcm::RunQueued();
}

bool Hook(void *target, void *detour, void **original, bool &installed, const char *name, std::string &error)
{
    if (installed)
        return true;

    MH_STATUS status = MH_CreateHook(target, detour, original);
    if (status == MH_OK)
        status = MH_EnableHook(target);
    if (status != MH_OK)
    {
        error = std::string("Failed to hook ") + name + ": " + MH_StatusToString(status);
        return false;
    }

    installed = true;
    return true;
}

// ================================================================================================
// Setup
// ================================================================================================

std::mutex g_setupLock;
bool g_ready = false;
bool g_updateHooked = false;

/// Resolves everything and installs the hook, once. It runs on an export's thread, attached to the
/// runtime while it resolves since looking a class up can initialise it.
bool EnsureReady(std::string &error)
{
    std::lock_guard<std::mutex> lock(g_setupLock);
    if (g_ready)
        return true;

    MEMORY memory;
    if (!IL2CPP::Initialize(memory))
    {
        error = "Failed to reach the game's IL2CPP runtime.";
        return false;
    }

    Il2CppThread *thread = API::il2cpp_thread_attach(domain);
    const bool resolved = Resolve(error);
    if (thread)
        API::il2cpp_thread_detach(thread);
    if (!resolved)
        return false;

    const MH_STATUS status = MH_Initialize();
    if (status != MH_OK && status != MH_ERROR_ALREADY_INITIALIZED)
    {
        error = std::string("Failed to initialize MinHook: ") + MH_StatusToString(status);
        return false;
    }

    if (!Hook(g.gameUpdate, reinterpret_cast<void *>(&Detour_GameUpdate),
              reinterpret_cast<void **>(&g_originalUpdate), g_updateHooked, "HBGGameManager.Update", error))
        return false;

    g_ready = true;
    gcm::Log() << "[+] Ready.";
    return true;
}

/// The shape of every export: make sure the hook is in, then answer with what body says.
template <class Body>
DWORD Answer(LPVOID call, Body body)
{
    return gcm::Serve<CheatArgs>(call, [&](const CheatArgs &args) -> std::string
    {
        std::string error;
        if (!EnsureReady(error))
            return error;
        return body(args);
    });
}

/// A held value takes effect on the next frame; the value is stored before the switch, so that frame
/// never sees the switch with an old value.
std::string Set(Hold &hold, const CheatArgs &args)
{
    hold.i = args.i;
    hold.on = args.enable != 0;
    return gcm::kOk;
}
} // namespace

// ================================================================================================
// Exports (called by the trainer on remote threads; see NativePayload.h)
// ================================================================================================

extern "C" __declspec(dllexport) DWORD WINAPI SetBread(LPVOID call)
{
    return Answer(call, [](const CheatArgs &a) { return Set(g_bread, a); });
}

extern "C" __declspec(dllexport) DWORD WINAPI SetSeasonPassXP(LPVOID call)
{
    return Answer(call, [](const CheatArgs &a) -> std::string
                  {
                      if (!a.enable)
                          return Set(g_xp, a);
                      const int value = a.i;
                      return gcm::RunCheat([value] { return EnableXP(value); }); });
}

extern "C" __declspec(dllexport) DWORD WINAPI SetWins(LPVOID call)
{
    return Answer(call, [](const CheatArgs &a) { return Set(g_wins, a); });
}
