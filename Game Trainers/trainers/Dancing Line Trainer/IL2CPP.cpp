// Dancing Line trainer (protected IL2CPP build).
//
// The game ships with a commercial protector (Virbox/SenseShield-class): the
// global-metadata is encrypted and decrypted on-demand, and the il2cpp API exports
// are renamed + control-flow-obfuscated. Metadata-touching API calls (class_from_name,
// image_get_class, ...) also return null when called from an injected (non-runtime)
// thread. So we do NOT use the il2cpp API at all.
//
// Instead we resolve everything by reading the live runtime structures directly
// (see mem_resolver.h): scan the heap for Il2CppClass structs, which start with a pointer
// into the image array, then read methods/fields straight from the structs.
// Class and method names are plaintext in the live structures.
//
// All game methods are CALLED from inside MinHook detours, which run on the game's
// own (runtime-attached) threads. The exported cheat functions run on injected
// remote threads, so they never call the game: a command goes through gcm::RunCheat()
// (NativePayload.h) and runs from the per-frame hook.
//
// Each export answers through gcm::Serve(): "OK", or the reason it refused. The names a
// command needs are checked on the export's thread first, by memory reads alone, so a
// game update that renamed one is refused at once even while the game is paused in the
// background; what the game is doing - whether a level is on screen - is the command's
// own to check, on the game thread.

#include <windows.h>
#include <cstdint>
#include <mutex>
#include <string>
#include <unordered_map>
#include "MinHook.h"
#include "NativePayload.h"
#include "mem_resolver.h"

// =============================================================
// Class / method names (plaintext in the live runtime)
// =============================================================

namespace N
{
    const char *MONET = "DancingLine.Monetyzation";
    const char *CHAR = "DancingLine.Character";
    const char *DL = "DancingLine";
    const char *GAMELOOP = "DancingLine.GameLoop";
    const char *LEVEL = "DancingLine.Level";
    const char *LEVEL_TRIG = "DancingLine.Level.Triggers";
    const char *MUSIC = "DancingLine.Musicial";
    const char *CUSTOM = "DancingLine.Character.Customization";
    const char *CUSTOM_UI = "DancingLine.Character.Customization.UI";
    const char *STORE = "DancingLine.UI.Store";
    const char *GLOBAL = "";
    const char *LEVEL_THELINE = "Levels.Level_TheLine";
}

// =============================================================
// Method signatures (il2cpp passes a hidden trailing const MethodInfo*)
// =============================================================

// ACTk "eint" (DancingLine.Security.eint), 16 bytes. On Win x64 any non-1/2/4/8 size uses the
// same ABI (sret return, by-ref param), so the exact size only needs to be <= this.
struct EInt { int32_t a, b, c, d; };
typedef EInt (*IntToEInt_t)(int value, const void *method);              // eint.op_Implicit(int)
typedef void (*SetCoinsEInt_t)(void *inst, EInt value, const void *method); // CoinsController.set_Coins(eint)

typedef void (*VoidInst_t)(void *inst, const void *method);
typedef int (*GetIntInst_t)(void *inst, const void *method);
typedef bool (*GetBoolInst_t)(void *inst, const void *method);
typedef void (*IntInst_t)(void *inst, int v, const void *method);
typedef void (*IntBoolInst_t)(void *inst, int v, bool b, const void *method);
typedef void (*BoolInst_t)(void *inst, bool v, const void *method);
typedef void *(*GetPtrInst_t)(void *inst, const void *method);
// statics (no instance)
typedef void (*StaticVoid_t)(const void *method);
typedef bool (*StaticBool_t)(const void *method);
typedef int (*StaticGetInt_t)(const void *method);
typedef void *(*StaticGetPtr_t)(const void *method);
typedef void (*StaticSetInt_t)(int v, const void *method);
// hooks
typedef void (*OnUpdate_t)(void *inst, float a, float b, float c, const void *method);
typedef void (*Kill_t)(void *inst, void *arg, const void *method);
typedef void (*HeroKilled_t)(void *inst, void *hero, const void *method);

// =============================================================
// Resolver helpers
// =============================================================

struct Method
{
    void *mi = nullptr;  // MethodInfo*
    void *ptr = nullptr; // methodPointer (mi[0])
    explicit operator bool() const { return ptr != nullptr; }
};

// Looking a method up walks its class's method table with a VirtualQuery for every byte of
// every name, so a found method is kept: a MethodInfo lives as long as the process. A miss is
// not kept, since the game fills a class's method table in only once it first uses the class.
static std::mutex g_resolveLock;
static std::unordered_map<std::string, Method> g_resolved;

static Method Resolve(const char *ns, const char *cls, const char *name, int paramCount = -1)
{
    const std::string key = std::string(ns) + "|" + cls + "|" + name + "|" + std::to_string(paramCount);
    std::lock_guard<std::mutex> lock(g_resolveLock);
    if (auto it = g_resolved.find(key); it != g_resolved.end())
        return it->second;

    Method m;
    if (void *k = MemRes::GetClass(ns, cls))
    {
        m.mi = MemRes::FindMethodInfo(k, name, paramCount);
        if (m.mi)
            m.ptr = *reinterpret_cast<void **>(m.mi);
    }
    if (m)
        g_resolved.emplace(key, m);
    return m;
}

static std::string Describe(const char *ns, const char *cls, const char *name)
{
    return (*ns ? std::string(ns) + "." : std::string()) + cls + "::" + name;
}

// Names that could not be found go into one list, so a game update that renames several is
// reported in full rather than one name per attempt.
static void AddMissing(std::string &missing, const std::string &name)
{
    missing += missing.empty() ? name : ", " + name;
}

static std::string NotFound(const std::string &missing)
{
    return "Not found in the game: " + missing;
}

// Adds the method to missing unless it resolves.
static void Need(std::string &missing, const char *ns, const char *cls, const char *name, int paramCount)
{
    if (!Resolve(ns, cls, name, paramCount))
        AddMissing(missing, Describe(ns, cls, name));
}

template <class Fn>
static Fn As(const Method &m) { return reinterpret_cast<Fn>(m.ptr); }

// What became of the hooks one cheat relies on.
struct HookGroup
{
    int installed = 0;
    std::string missing; // targets that were not found
    std::string failed;  // the first one MinHook could not hook

    std::string Error() const { return missing.empty() ? failed : NotFound(missing); }
};

// The build folds methods whose machine code is identical into one function, so two names can
// resolve to one address, and the hook already there then runs for both. That is only right when
// the two detours do the same thing: hooks that may stand in for each other share a family.
enum HookFamily
{
    kOwnHook = 0,   // shares with nothing
    kStarCountHook, // returns 3 stars on the level being finished perfectly
};

struct InstalledHook
{
    HookFamily family;
    void *original;
    std::string name;
};

static std::unordered_map<void *, InstalledHook> g_hooksByTarget;

// Install a MinHook detour on a resolved method, with the original trampoline in original.
// original is set before the hook goes live, so the detour never runs without it.
template <class Fn>
static void InstallHook(const char *ns, const char *cls, const char *name, int paramCount, void *detour,
                        Fn &original, HookGroup &group, HookFamily family = kOwnHook)
{
    Method m = Resolve(ns, cls, name, paramCount);
    if (!m)
    {
        gcm::Log() << "[!] hook target not found: " << Describe(ns, cls, name);
        AddMissing(group.missing, Describe(ns, cls, name));
        return;
    }

    if (auto it = g_hooksByTarget.find(m.ptr); it != g_hooksByTarget.end())
    {
        const InstalledHook &shared = it->second;
        if (family != kOwnHook && shared.family == family)
        {
            gcm::Log() << "[+] " << Describe(ns, cls, name) << " shares its code with " << shared.name
                       << ", whose hook covers it.";
            original = reinterpret_cast<Fn>(shared.original);
            ++group.installed;
            return;
        }
        gcm::Log() << "[!] " << Describe(ns, cls, name) << " shares its code with " << shared.name;
        if (group.failed.empty())
            group.failed = "Failed to hook " + Describe(ns, cls, name) + ": it shares its code with " + shared.name + ".";
        return;
    }

    void *orig = nullptr;
    MH_STATUS status = MH_CreateHook(m.ptr, detour, &orig);
    if (status == MH_OK)
    {
        original = reinterpret_cast<Fn>(orig);
        status = MH_EnableHook(m.ptr);
        if (status == MH_OK)
        {
            g_hooksByTarget.emplace(m.ptr, InstalledHook{family, orig, Describe(ns, cls, name)});
            ++group.installed;
            return;
        }
        original = nullptr;
    }
    gcm::Log() << "[!] MinHook failed for " << Describe(ns, cls, name) << ": " << MH_StatusToString(status);
    if (group.failed.empty())
        group.failed = "Failed to hook " + Describe(ns, cls, name) + ": " + MH_StatusToString(status);
}

// Note: we deliberately do NOT heap-scan for instances. A scan for "object whose
// klass-pointer == target class" also matches stack slots and field references that
// merely hold the pointer, and calling a method on such a bogus "instance" crashes.
// Real instances are captured from hook detours (the genuine `this`).

// =============================================================
// State
// =============================================================

static bool g_initialized = false;

// a finish waiting through the level's "tap to play" state for the line to move, and the click it
// answers (game thread only)
static bool g_finishReq = false;
static uint64_t g_finishOrigin = 0;

static bool g_noCollision = false; // set by the export, read by the kill detours

// captured instances
static void *g_coins = nullptr;       // CoinsController
static void *g_level = nullptr;       // LevelBase (fallback for GetCurrentLevel)
static void *g_customCtrl = nullptr;  // LineCustomizationController (captured via get_Settings)
static bool g_hatsDone = false;       // unlock-hats applied once
static bool g_unlockApplied = false;  // an unlock ran this session (drives refresh-on-tab-show)

// finish-level forced-result state
static bool g_forcePerfect = false;
static bool g_finishing = false; // re-entrancy guard for the finish sequence
static void *g_perfectLevel = nullptr;

// hook trampolines (originals)
static OnUpdate_t o_LevelOnUpdate = nullptr;
static VoidInst_t o_UpdateLoop = nullptr;
static VoidInst_t o_CoinsStart = nullptr;
static VoidInst_t o_CoinsRefresh = nullptr;
static GetIntInst_t o_RunStars = nullptr;
static GetIntInst_t o_RunStarsCollected = nullptr;
static GetIntInst_t o_RunStarsWhenDie = nullptr;
static GetIntInst_t o_RunDiamonds = nullptr;
static GetBoolInst_t o_IsPerfect = nullptr;
static Kill_t o_HeroKill = nullptr;
static Kill_t o_HeroClassicKill = nullptr;
static Kill_t o_HeroCollision = nullptr;
static VoidInst_t o_CharKilled = nullptr;
static HeroKilled_t o_LevelHeroKilled = nullptr;
static VoidInst_t o_KillHaracter = nullptr;
static Kill_t o_LevelBorder = nullptr;
static VoidInst_t o_FakeKilled = nullptr;
static GetPtrInst_t o_GetSettings = nullptr;
static VoidInst_t o_SkinTabShow = nullptr;
static VoidInst_t o_HatsTabShow = nullptr;

// why a cheat cannot run, kept from Initialize so every later call can say so
static std::string g_frameHookError;    // UpdateLoopHandler.Update, which every queued command runs from
static std::string g_perfectHookError;  // the forced perfect-result getters
static std::string g_killHookError;     // set only when no death path at all could be hooked
static std::string g_settingsHookError; // get_Settings, which captures the skins controller

// Predicted refusals, so translations.json keys.
static const char *kStartLevel = "Please start a level first.";
static const char *kStarsNotLoaded = "The game has not loaded the star count yet.";
static const char *kOpenSkins = "Please open the skins tab in the store first.";
static const char *kLevelLeft = "The level was left before the line started moving.";

// =============================================================
// Cheat application (always called on the game thread, from a hook)
// =============================================================

static bool CallSaveData()
{
    Method m = Resolve(N::GLOBAL, "UserDataManager", "SaveData", -1);
    if (!m)
        return false;
    As<StaticBool_t>(m)(m.mi);
    return true;
}

// Build an eint from an int via DancingLine.Security.eint.op_Implicit(int) (the value
// encryption). Picks the int->eint overload (param 0 == I4) among the op_Implicit methods.
static bool BuildEInt(int value, EInt &out)
{
    void *eintClass = MemRes::GetClass("DancingLine.Security", "eint");
    if (!eintClass)
        return false;
    void *mi = MemRes::FindMethodInfoP0(eintClass, "op_Implicit", 1, MemRes::IL2CPP_TYPE_I4);
    if (!mi)
        return false;
    out = reinterpret_cast<IntToEInt_t>(*reinterpret_cast<void **>(mi))(value, mi);
    return true;
}

// Original working method: set the eint value directly via the setter, then refresh the UI.
static std::string ApplyStars(int value)
{
    if (value < 0)
        value = 0;
    void *coinsClass = MemRes::GetClass(N::MONET, "CoinsController");
    void *inst = g_coins ? g_coins : MemRes::GetSingleton(coinsClass); // singleton, no hook needed
    if (!inst || !coinsClass)
        return kStarsNotLoaded;

    EInt e{};
    if (!BuildEInt(value, e))
        return NotFound("DancingLine.Security.eint::op_Implicit(int)");

    Method setCoins = Resolve(N::MONET, "CoinsController", "set_Coins", 1);
    if (!setCoins)
        return NotFound(Describe(N::MONET, "CoinsController", "set_Coins"));
    reinterpret_cast<SetCoinsEInt_t>(setCoins.ptr)(inst, e, setCoins.mi);

    if (Method rc = Resolve(N::MONET, "CoinsController", "RefreshCounter", 0))
        As<VoidInst_t>(rc)(inst, rc.mi);
    CallSaveData();
    gcm::Log() << "[+] Stars set to " << value << ".";
    return gcm::kOk;
}

// Original working method: add/reduce by delta (these fire the note-counter change event
// that refreshes the UI; the direct set_MusicialNoteAmount setter does not). All static.
static std::string ApplyNotes(int value)
{
    if (value < 0)
        value = 0;
    Method get = Resolve(N::MUSIC, "MusicialManager", "get_MusicialNoteAmount", 0);
    Method add = Resolve(N::MUSIC, "MusicialManager", "addMusicNote", 1);
    Method reduce = Resolve(N::MUSIC, "MusicialManager", "reduceMusicNote", 1);
    if (!get || !add || !reduce)
        return NotFound(Describe(N::MUSIC, "MusicialManager", "get_MusicialNoteAmount/addMusicNote/reduceMusicNote"));
    int cur = As<StaticGetInt_t>(get)(get.mi);
    int delta = value - cur;
    if (delta > 0)
        As<StaticSetInt_t>(add)(delta, add.mi);
    else if (delta < 0)
        As<StaticSetInt_t>(reduce)(-delta, reduce.mi);
    CallSaveData();
    gcm::Log() << "[+] Notes set to " << value << " (was " << cur << ").";
    return gcm::kOk;
}

static void ApplyPerfectStats(void *klass, void *level)
{
    int crowns = 3, diamonds = 10;
    if (Method m = Resolve(N::LEVEL, "LevelBase", "StarReached", 1))
        for (int i = 0; i < crowns; ++i)
            As<IntInst_t>(m)(level, i, m.mi);
    if (Method m = Resolve(N::LEVEL, "LevelBase", "set_StarsCollected", 1))
        As<IntInst_t>(m)(level, crowns, m.mi);
    if (Method m = Resolve(N::LEVEL, "LevelBase", "set_DiamontsCollected", 1))
        As<IntInst_t>(m)(level, diamonds, m.mi);
    // The game's own get_IsPerfectOnCurrentRun also records the perfect run in the level's saved
    // data. The hook on it only answers true, so that is done here. Not every build has the setter.
    if (Method m = Resolve(N::LEVEL, "LevelBase", "set_IsPerfectReachedBefore", 1))
        As<BoolInst_t>(m)(level, true, m.mi);

    int diamondsOff = MemRes::FindFieldOffset(klass, "_currentDiamontsCollected");
    if (diamondsOff >= 0)
        *reinterpret_cast<int *>((uint8_t *)level + diamondsOff) = diamonds;
}

// The current level from the LevelsController singleton (never stale, unlike a captured
// instance from a previous level). Backing fields are obfuscated, but the getter name is intact.
static void *GetCurrentLevel()
{
    void *lcClass = MemRes::GetClass(N::DL, "LevelsController");
    void *lc = MemRes::GetSingleton(lcClass);
    Method getCur = Resolve(N::DL, "LevelsController", "get_CurrentLevel", 0);
    if (lc && getCur)
        return As<GetPtrInst_t>(getCur)(lc, getCur.mi);
    return g_level; // fallback to the captured instance
}

// True only while the line is actually moving (in-level), false in the "tap to play" / ready
// pre-level states. Replaces the original's obfuscated `<started>` field check.
static bool LevelIsPlaying(void *level)
{
    if (!level)
        return false;
    Method m = Resolve(N::LEVEL, "LevelBase", "get_IsPlaying", 0);
    return m && As<GetBoolInst_t>(m)(level, m.mi);
}

static bool LevelFlag(void *level, const char *getter)
{
    Method m = Resolve(N::LEVEL, "LevelBase", getter, 0);
    return m && As<GetBoolInst_t>(m)(level, m.mi);
}

// True only when `level` is the on-screen, playable level — i.e. the "ready / tap to play"
// pre-level state or the line-moving in-level state. False on the menu, store, level-select,
// and the post-run results screen. What a finish checks as it runs, and again on every frame it
// waits for the line to move.
static bool LevelIsActiveContext(void *level)
{
    if (!level)
        return false;
    const bool completed = LevelFlag(level, "get_IsRunCompleted");
    if (LevelIsPlaying(level))
        return !completed;
    // Not playing yet: only "ready" if the level scene is actually loaded (resources up).
    // At the menu / level-select the previous level's resources are unloaded, so this is false.
    if (!LevelFlag(level, "get_AreResourcesLoaded"))
        return false;
    // A completed run is the results screen, until the level is set up again for a replay. The game
    // clears the completed flag only once the replay's line moves.
    return !completed || LevelFlag(level, "get_IsInited");
}

static bool InLevel(void *level)
{
    return level && MemRes::GetClass(N::LEVEL, "LevelBase") && LevelIsActiveContext(level);
}

// The finish itself. It calls back into the game, which re-enters the update and kill hooks; Pump
// does not run again from inside itself, and the kill detours suppress death while g_finishing.
static void FinishLevel(void *level)
{
    void *klass = MemRes::GetClass(N::LEVEL, "LevelBase");
    g_finishing = true;
    g_forcePerfect = true;
    g_perfectLevel = level;
    ApplyPerfectStats(klass, level);

    if (Method m = Resolve(N::LEVEL, "LevelBase", "Reached100", 0))
        As<VoidInst_t>(m)(level, m.mi);
    // CompleteLevel schedules the rest itself: it Invokes ExitLevel after the level's delay, which
    // records the result and opens the results panel. The perfect hooks stay on until the level's
    // next run starts.
    if (Method m = Resolve(N::LEVEL, "LevelBase", "CompleteLevel", 0))
        As<VoidInst_t>(m)(level, m.mi);
    ApplyPerfectStats(klass, level);
    CallSaveData();
    g_finishing = false;
    gcm::Log() << "[+] Finish Level Perfectly applied.";
}

// Finish Level Perfectly, on the game thread. In the "ready / tap to play" state before the line
// moves there is nothing to finish yet, so the request is kept, with the click it answers, until it
// is; FinishWhenMoving() applies it then.
static std::string FinishLevelNow(uint64_t origin)
{
    if (g_finishReq)
    {
        gcm::Log() << "[*] Finish Level Perfectly already pending; ignoring repeat.";
        return gcm::kOk;
    }

    void *level = GetCurrentLevel();
    if (!InLevel(level))
        return kStartLevel;

    if (!LevelIsPlaying(level))
    {
        g_finishReq = true;
        g_finishOrigin = origin;
        gcm::Log() << "[*] Finish Level Perfectly queued until the line starts moving.";
        return gcm::kOk;
    }

    FinishLevel(level);
    return gcm::kOk;
}

// Every frame a finish waits: applied once the line moves, and reported against its click if the
// level is left first.
static void FinishWhenMoving()
{
    void *level = GetCurrentLevel();
    if (!InLevel(level))
    {
        g_finishReq = false;
        gcm::ReportFailure(g_finishOrigin, kLevelLeft);
        return;
    }

    if (LevelIsPlaying(level))
    {
        g_finishReq = false;
        FinishLevel(level);
    }
}

// Original working method: get the LineCustomizationController, enumerate get_Settings()
// (an Il2CppArray of settings objects), and Unlock each not-yet-unlocked one. The controller
// is created lazily (exists once the customization screen is touched), so we use the instance
// captured by the get_Settings hook, falling back to the static singleton.
static int UnlockLineSkins()
{
    void *ctrlClass = MemRes::GetClass(N::CUSTOM, "LineCustomizationController");
    void *ctrl = g_customCtrl ? g_customCtrl : MemRes::GetSingleton(ctrlClass);
    Method getSettings = Resolve(N::CUSTOM, "LineCustomizationController", "get_Settings", 0);
    if (!ctrl || !getSettings)
        return -1; // controller not available yet; retry once the skins screen is opened

    // call via the original trampoline to avoid re-entering the capture detour
    auto arr = o_GetSettings ? o_GetSettings(ctrl, getSettings.mi)
                             : As<GetPtrInst_t>(getSettings)(ctrl, getSettings.mi);
    if (!arr)
        return 0;
    // Il2CppArray (x64): max_length @ 0x18, data starts @ 0x20
    uint32_t len = *reinterpret_cast<uint32_t *>((uint8_t *)arr + 0x18);
    void **items = reinterpret_cast<void **>((uint8_t *)arr + 0x20);
    int unlocked = 0;
    for (uint32_t i = 0; i < len && i < 4096; ++i)
    {
        void *settings = items[i];
        if (!settings)
            continue;
        // resolve Unlock / get_IsUnlocked on the element's actual runtime class
        void *sKlass = *reinterpret_cast<void **>(settings); // object->klass @ offset 0
        if (!sKlass)
            continue;
        void *miUnlock = MemRes::FindMethodInfo(sKlass, "Unlock", 0);
        void *miIs = MemRes::FindMethodInfo(sKlass, "get_IsUnlocked", 0);
        if (miIs && reinterpret_cast<GetBoolInst_t>(*(void **)miIs)(settings, miIs))
            continue;
        if (miUnlock)
        {
            reinterpret_cast<VoidInst_t>(*(void **)miUnlock)(settings, miUnlock);
            ++unlocked;
        }
    }
    return unlocked;
}

static int UnlockLineHats()
{
    Method m = Resolve(N::GLOBAL, "OrnamentController", "setHaveActReward", 1);
    if (!m)
        return -1;
    const int hatTypes[] = {1, 2, 3, 4, 5, 6, 7, 8, 9};
    for (int t : hatTypes)
        As<StaticSetInt_t>(m)(t, m.mi);
    return (int)(sizeof(hatTypes) / sizeof(hatTypes[0]));
}

// Refresh a store panel tab so the UI reflects the unlocks (Refresh is static).
static bool RefreshStoreTab(const char *className)
{
    Method m = Resolve(N::STORE, className, "Refresh", 0);
    if (!m)
        return false;
    As<StaticVoid_t>(m)(m.mi);
    return true;
}

// Show the unlocks in the skins page (the SKIN button), whose tabs list only what is owned. A tab
// lists it again when it is shown, so this is for the one already on screen. The game's function
// throws in a tab that was never shown, which has no buttons yet.
static void RefreshSkinsPage(const char *className)
{
    Method instance = Resolve(N::CUSTOM_UI, className, "get_Instance", 0);
    Method refresh = Resolve(N::CUSTOM_UI, className, "RefreshUnlockedItems", 0);
    const int shown = MemRes::FindFieldOffset(MemRes::GetClass(N::CUSTOM_UI, className), "shown");
    if (!instance || !refresh || shown < 0)
        return;
    void *tab = As<StaticGetPtr_t>(instance)(instance.mi);
    if (tab && *((const bool *)tab + shown))
        As<VoidInst_t>(refresh)(tab, refresh.mi);
}

static std::string ApplyUnlock()
{
    // Hats (OrnamentController.setHaveActReward, static) apply immediately, once.
    if (!g_hatsDone && UnlockLineHats() >= 0)
        g_hatsDone = true;

    // Skins need the LineCustomizationController, which is created lazily, once the skins tab in
    // the store has shown.
    int skins = UnlockLineSkins();
    if (skins < 0)
        return g_settingsHookError.empty() ? kOpenSkins : g_settingsHookError;

    CallSaveData();
    g_unlockApplied = true;               // make each tab refresh itself when next shown
    RefreshStoreTab("StorePanelTabSkin"); // refresh the currently-visible tab now
    RefreshStoreTab("StorePanelTabHats");
    RefreshSkinsPage("CharactersBarSkinTab");
    RefreshSkinsPage("CharactersBarHatTab");
    gcm::Log() << "[+] Unlock applied. skins changed=" << skins << " hatsDone=" << g_hatsDone;
    return gcm::kOk;
}

// Runs the queued commands, and a finish waiting for the line to move (on the game thread). A
// command calls back into the game, which can re-enter the update hooks; the guard keeps that from
// running the queue again from inside itself.
static bool g_pumping = false;
static void Pump()
{
    if (g_pumping)
        return;
    g_pumping = true;
    gcm::RunQueued();
    if (g_finishReq)
        FinishWhenMoving();
    g_pumping = false;
}

// =============================================================
// Detours
// =============================================================

static void Detour_UpdateLoop(void *inst, const void *method)
{
    if (o_UpdateLoop)
        o_UpdateLoop(inst, method);
    Pump();
}

static void Detour_LevelOnUpdate(void *inst, float a, float b, float c, const void *method)
{
    if (inst)
        g_level = inst;
    // the forced perfect result is for the run that was finished, not for the next one of the level
    if (g_forcePerfect && !g_finishing && inst == g_perfectLevel && !LevelFlag(inst, "get_IsRunCompleted"))
        g_forcePerfect = false;
    if (o_LevelOnUpdate)
        o_LevelOnUpdate(inst, a, b, c, method);
    Pump();
}

// Capture-only detours: just record the instance. Commands are applied from the main
// update-loop ticks (Pump), never mid-UI-render, to avoid stalling the frame.
static void Detour_CoinsStart(void *inst, const void *method)
{
    if (inst)
        g_coins = inst;
    if (o_CoinsStart)
        o_CoinsStart(inst, method);
}

static void Detour_CoinsRefresh(void *inst, const void *method)
{
    if (inst)
        g_coins = inst;
    if (o_CoinsRefresh)
        o_CoinsRefresh(inst, method);
}

// capture the LineCustomizationController instance when the game accesses its settings
// (i.e. when the customization/skins screen is shown), so Unlock can run.
static void *Detour_GetSettings(void *inst, const void *method)
{
    if (inst)
        g_customCtrl = inst;
    return o_GetSettings ? o_GetSettings(inst, method) : nullptr;
}

// After an unlock, refresh each store tab when it's shown. The static Refresh only reaches the
// currently-subscribed (visible) tab, so navigating to the other page would otherwise stay stale.
static void Detour_SkinTabShow(void *inst, const void *method)
{
    if (o_SkinTabShow)
        o_SkinTabShow(inst, method);
    if (g_unlockApplied)
        RefreshStoreTab("StorePanelTabSkin");
}
static void Detour_HatsTabShow(void *inst, const void *method)
{
    if (o_HatsTabShow)
        o_HatsTabShow(inst, method);
    if (g_unlockApplied)
        RefreshStoreTab("StorePanelTabHats");
}

// forced perfect-result getters
static int Detour_RunStars(void *inst, const void *method)
{
    if (g_forcePerfect && (!g_perfectLevel || g_perfectLevel == inst))
        return 3;
    return o_RunStars ? o_RunStars(inst, method) : 0;
}
static int Detour_RunStarsCollected(void *inst, const void *method)
{
    if (g_forcePerfect && (!g_perfectLevel || g_perfectLevel == inst))
        return 3;
    return o_RunStarsCollected ? o_RunStarsCollected(inst, method) : 0;
}
static int Detour_RunStarsWhenDie(void *inst, const void *method)
{
    if (g_forcePerfect && (!g_perfectLevel || g_perfectLevel == inst))
        return 3;
    return o_RunStarsWhenDie ? o_RunStarsWhenDie(inst, method) : 0;
}
static int Detour_RunDiamonds(void *inst, const void *method)
{
    if (g_forcePerfect && (!g_perfectLevel || g_perfectLevel == inst))
        return 10;
    return o_RunDiamonds ? o_RunDiamonds(inst, method) : 0;
}
static bool Detour_IsPerfect(void *inst, const void *method)
{
    if (g_forcePerfect && (!g_perfectLevel || g_perfectLevel == inst))
        return true;
    return o_IsPerfect ? o_IsPerfect(inst, method) : false;
}

// no-collision suppressors
static void Detour_HeroKill(void *inst, void *arg, const void *method)
{
    if (g_finishReq || g_finishing) return; // suppress death; Pump applies the finish
    if (g_noCollision) return;
    if (o_HeroKill) o_HeroKill(inst, arg, method);
}
static void Detour_HeroClassicKill(void *inst, void *arg, const void *method)
{
    if (g_finishReq || g_finishing) return; // suppress death; Pump applies the finish
    if (g_noCollision) return;
    if (o_HeroClassicKill) o_HeroClassicKill(inst, arg, method);
}
static void Detour_HeroCollision(void *inst, void *arg, const void *method)
{
    if (g_finishReq || g_finishing) return; // suppress death; Pump applies the finish
    if (g_noCollision) return;
    if (o_HeroCollision) o_HeroCollision(inst, arg, method);
}
static void Detour_CharKilled(void *inst, const void *method)
{
    if (g_finishReq || g_finishing) return; // suppress death; Pump applies the finish
    if (g_noCollision) return;
    if (o_CharKilled) o_CharKilled(inst, method);
}
static void Detour_LevelHeroKilled(void *inst, void *hero, const void *method)
{
    if (inst) g_level = inst;
    if (g_finishReq || g_finishing) return; // suppress death; Pump applies the finish
    if (g_noCollision) return;
    if (o_LevelHeroKilled) o_LevelHeroKilled(inst, hero, method);
}
static void Detour_KillHaracter(void *inst, const void *method)
{
    if (g_finishReq || g_finishing) return; // suppress death; Pump applies the finish
    if (g_noCollision) return;
    if (o_KillHaracter) o_KillHaracter(inst, method);
}
static void Detour_LevelBorder(void *inst, void *col, const void *method)
{
    if (g_finishReq || g_finishing) return; // suppress death; Pump applies the finish
    if (g_noCollision) return;
    if (o_LevelBorder) o_LevelBorder(inst, col, method);
}
static void Detour_FakeKilled(void *inst, const void *method)
{
    if (g_finishReq || g_finishing) return; // suppress death; Pump applies the finish
    if (g_noCollision) return;
    if (o_FakeKilled) o_FakeKilled(inst, method);
}

// =============================================================
// Initialization
// =============================================================

static std::mutex g_initLock;

static bool Initialize(std::string &error)
{
    std::lock_guard<std::mutex> lock(g_initLock);
    if (g_initialized)
        return true;

    if (!MemRes::Init())
    {
        if (!GetModuleHandleA("GameAssembly.dll"))
            error = "GameAssembly.dll is not loaded in the game.";
        else if (MemRes::g_images.empty())
            error = "Could not find the game's assemblies in its memory.";
        else
            error = "Could not find the game's classes in its memory.";
        gcm::Log() << "[!] MemRes::Init failed: " << error;
        return false;
    }
    gcm::Log() << "[+] Resolver ready. images=" << MemRes::g_images.size() << " classes=" << MemRes::g_classes.size();

    const MH_STATUS status = MH_Initialize();
    if (status != MH_OK && status != MH_ERROR_ALREADY_INITIALIZED)
    {
        error = std::string("Failed to initialize MinHook: ") + MH_StatusToString(status);
        return false;
    }

    HookGroup frame, capture, settings, perfect, kill;

    // tick sources (apply queued commands on the game thread). UpdateLoopHandler.Update fires
    // every frame in every screen (menu included); LevelBase.OnUpdate also captures the level.
    InstallHook(N::GAMELOOP, "UpdateLoopHandler", "Update", 0, (void *)Detour_UpdateLoop, o_UpdateLoop, frame);
    InstallHook(N::LEVEL, "LevelBase", "OnUpdate", 3, (void *)Detour_LevelOnUpdate, o_LevelOnUpdate, capture);
    InstallHook(N::MONET, "CoinsController", "Start", 0, (void *)Detour_CoinsStart, o_CoinsStart, capture);
    InstallHook(N::MONET, "CoinsController", "RefreshCounter", 0, (void *)Detour_CoinsRefresh, o_CoinsRefresh, capture);
    InstallHook(N::CUSTOM, "LineCustomizationController", "get_Settings", 0, (void *)Detour_GetSettings, o_GetSettings, settings);
    InstallHook(N::STORE, "StorePanelTabSkin", "Show", 0, (void *)Detour_SkinTabShow, o_SkinTabShow, capture);
    InstallHook(N::STORE, "StorePanelTabHats", "Show", 0, (void *)Detour_HatsTabShow, o_HatsTabShow, capture);

    // forced perfect-result getters
    InstallHook(N::LEVEL, "LevelBase", "get_CurrentRunStars", 0, (void *)Detour_RunStars, o_RunStars, perfect, kStarCountHook);
    InstallHook(N::LEVEL, "LevelBase", "get_CurrentRunStarsCollected", 0, (void *)Detour_RunStarsCollected, o_RunStarsCollected, perfect, kStarCountHook);
    InstallHook(N::LEVEL, "LevelBase", "get_CurrentRunStarsCollectedWhenDie", 0, (void *)Detour_RunStarsWhenDie, o_RunStarsWhenDie, perfect, kStarCountHook);
    InstallHook(N::LEVEL, "LevelBase", "get_CurrentDiamontsCollected", 0, (void *)Detour_RunDiamonds, o_RunDiamonds, perfect);
    InstallHook(N::LEVEL, "LevelBase", "get_IsPerfectOnCurrentRun", 0, (void *)Detour_IsPerfect, o_IsPerfect, perfect);

    // no-collision / finish-on-death hooks
    InstallHook(N::CHAR, "Hero", "Kill", 1, (void *)Detour_HeroKill, o_HeroKill, kill);
    InstallHook(N::CHAR, "HeroClassic", "Kill", 1, (void *)Detour_HeroClassicKill, o_HeroClassicKill, kill);
    InstallHook(N::CHAR, "Hero", "OnCollisionEnter", 1, (void *)Detour_HeroCollision, o_HeroCollision, kill);
    InstallHook(N::CHAR, "GameCharacter", "Killed", 0, (void *)Detour_CharKilled, o_CharKilled, kill);
    InstallHook(N::LEVEL, "LevelBase", "HeroKilled", 1, (void *)Detour_LevelHeroKilled, o_LevelHeroKilled, kill);
    InstallHook(N::DL, "KillHaracter", "Kill", 0, (void *)Detour_KillHaracter, o_KillHaracter, kill);
    InstallHook(N::LEVEL_TRIG, "LevelBorder", "OnTriggerEnter", 1, (void *)Detour_LevelBorder, o_LevelBorder, kill);
    InstallHook(N::LEVEL_THELINE, "FakeGameCharacter", "Killed", 0, (void *)Detour_FakeKilled, o_FakeKilled, kill);

    g_frameHookError = frame.installed ? "" : frame.Error();
    g_settingsHookError = settings.installed ? "" : settings.Error();
    g_perfectHookError = perfect.installed == 5 ? "" : perfect.Error();
    // Some death paths belong to single levels, whose classes the game may not have loaded yet,
    // so No Collision goes ahead with the ones that could be hooked and is refused only with none.
    g_killHookError = kill.installed ? "" : kill.Error();

    g_initialized = true;
    gcm::Log() << "[+] Dancing Line trainer initialized.";
    return true;
}

// =============================================================
// Checks made before a command is queued (on the export's thread: memory reads only)
// =============================================================

static bool CheckFrameHook(std::string &error)
{
    if (o_UpdateLoop)
        return true;
    error = g_frameHookError;
    return false;
}

static bool CheckSetStars(std::string &error)
{
    if (!CheckFrameHook(error))
        return false;

    std::string missing;
    Need(missing, N::MONET, "CoinsController", "set_Coins", 1);
    void *eintClass = MemRes::GetClass("DancingLine.Security", "eint");
    if (!eintClass || !MemRes::FindMethodInfoP0(eintClass, "op_Implicit", 1, MemRes::IL2CPP_TYPE_I4))
        AddMissing(missing, "DancingLine.Security.eint::op_Implicit(int)");
    if (!missing.empty())
    {
        error = NotFound(missing);
        return false;
    }

    if (!g_coins && !MemRes::GetSingleton(MemRes::GetClass(N::MONET, "CoinsController")))
    {
        error = kStarsNotLoaded;
        return false;
    }
    return true;
}

static bool CheckSetNotes(std::string &error)
{
    if (!CheckFrameHook(error))
        return false;

    std::string missing;
    Need(missing, N::MUSIC, "MusicialManager", "get_MusicialNoteAmount", 0);
    Need(missing, N::MUSIC, "MusicialManager", "addMusicNote", 1);
    Need(missing, N::MUSIC, "MusicialManager", "reduceMusicNote", 1);
    if (!missing.empty())
    {
        error = NotFound(missing);
        return false;
    }
    return true;
}

static bool CheckFinishLevel(std::string &error)
{
    if (!CheckFrameHook(error))
        return false;
    if (!g_perfectHookError.empty())
    {
        error = g_perfectHookError;
        return false;
    }

    std::string missing;
    const char *levelMethods[] = {"get_IsRunCompleted", "get_IsPlaying", "get_AreResourcesLoaded",
                                  "get_IsInited", "Reached100", "CompleteLevel"};
    for (const char *name : levelMethods)
        Need(missing, N::LEVEL, "LevelBase", name, 0);
    const char *statSetters[] = {"StarReached", "set_StarsCollected", "set_DiamontsCollected"};
    for (const char *name : statSetters)
        Need(missing, N::LEVEL, "LevelBase", name, 1);
    if (!missing.empty())
    {
        error = NotFound(missing);
        return false;
    }
    return true;
}

static bool CheckUnlock(std::string &error)
{
    if (!CheckFrameHook(error))
        return false;

    std::string missing;
    Need(missing, N::GLOBAL, "OrnamentController", "setHaveActReward", 1);
    Need(missing, N::CUSTOM, "LineCustomizationController", "get_Settings", 0);
    if (!missing.empty())
    {
        error = NotFound(missing);
        return false;
    }

    // The skins controller is created lazily and caught by the get_Settings hook as the skins
    // tab shows; without the hook, opening the tab would not help.
    if (!g_customCtrl && !MemRes::GetSingleton(MemRes::GetClass(N::CUSTOM, "LineCustomizationController")))
    {
        error = g_settingsHookError.empty() ? kOpenSkins : g_settingsHookError;
        return false;
    }
    return true;
}

// =============================================================
// Exports (called by the trainer on remote threads; see NativePayload.h)
// =============================================================

extern "C" __declspec(dllexport) DWORD WINAPI SetStars(LPVOID call)
{
    return gcm::Serve<int>(call, [](int value) -> std::string
    {
        std::string error;
        if (!Initialize(error) || !CheckSetStars(error))
            return error;

        gcm::Log() << "[+] Set Stars requested: " << value;
        return gcm::RunCheat([value] { return ApplyStars(value); });
    });
}

extern "C" __declspec(dllexport) DWORD WINAPI SetNotes(LPVOID call)
{
    return gcm::Serve<int>(call, [](int value) -> std::string
    {
        std::string error;
        if (!Initialize(error) || !CheckSetNotes(error))
            return error;

        gcm::Log() << "[+] Set Notes requested: " << value;
        return gcm::RunCheat([value] { return ApplyNotes(value); });
    });
}

extern "C" __declspec(dllexport) DWORD WINAPI FinishLevelPerfectly(LPVOID call)
{
    return gcm::Serve(call, []() -> std::string
    {
        std::string error;
        if (!Initialize(error) || !CheckFinishLevel(error))
            return error;

        gcm::Log() << "[+] Finish Level Perfectly requested.";
        const uint64_t origin = gcm::CallOrigin(); // a finish that waits for the line answers to it later
        return gcm::RunCheat([origin] { return FinishLevelNow(origin); });
    });
}

extern "C" __declspec(dllexport) DWORD WINAPI UnlockAllSkinsAndDecorations(LPVOID call)
{
    return gcm::Serve(call, []() -> std::string
    {
        std::string error;
        if (!Initialize(error) || !CheckUnlock(error))
            return error;

        gcm::Log() << "[+] Unlock All requested.";
        return gcm::RunCheat(ApplyUnlock);
    });
}

extern "C" __declspec(dllexport) DWORD WINAPI ToggleNoCollision(LPVOID call)
{
    return gcm::Serve<bool>(call, [](bool enable) -> std::string
    {
        std::string error;
        if (!Initialize(error))
            return error;
        if (!g_killHookError.empty())
            return g_killHookError;

        g_noCollision = enable;
        gcm::Log() << "[+] No Collision: " << (g_noCollision ? "ON" : "OFF");
        return gcm::kOk;
    });
}
