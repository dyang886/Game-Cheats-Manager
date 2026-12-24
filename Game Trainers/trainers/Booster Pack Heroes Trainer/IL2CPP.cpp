// IL2CPP.cpp
// The payload injected into Booster Pack Heroes. Each export runs on a thread the trainer starts in
// the game and answers through gcm::Serve() (NativePayload.h): "OK", or the reason it refused.
//
// The two invincibility toggles and the cursor multiplier are flags that hooks on the game's damage
// methods read. The currencies are held from a hook on GameManager.Update, which runs every frame
// for the whole session: a value that moved is put back, and the game's own change event is raised
// so its screens follow. Spawning a pack is a one-off, run on the main thread through
// gcm::RunCheat() from the same hook. Opening the packs on the ground goes with the cursor's own
// damage tick, which only comes while a battle runs and nothing freezes it. Game methods are called
// through il2cpp_runtime_invoke, so a managed exception comes back as text rather than unwinding
// through here.
#pragma warning(disable : 4996)

#include <atomic>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <map>
#include <mutex>
#include <string>

#include "NativePayload.h"
#include "il2cpp/il2cpp.h"

using namespace IL2CPP;

/// Mirrors Trainer::CheatArgs in trainer.h, which copies it into the game byte for byte.
struct CheatArgs
{
    int32_t enable;
    int32_t value;
    float multiplier;
};

namespace
{
// ================================================================================================
// Facts from the game's code that no name carries
// ================================================================================================

/// GameManager._currentPhase: before a save is in, and during a battle.
constexpr int32_t kPhaseInit = 0;
constexpr int32_t kPhaseSurvive = 1;

/// A shield no hit gets through. TakeDamage takes a hit off the shield first and only the rest off
/// the health.
constexpr float kShieldHeadroom = 1e9f;

/// A hit from which TakeDamage opens a pack or a box at once, whatever health it has left.
constexpr float kOpeningHit = 1e9f;

constexpr const char *kStartBattle = "Please start a battle first.";
constexpr const char *kNoSuchPack = "There is no booster pack with this ID.";

// ================================================================================================
// What the cheats read and write, resolved by name once
// ================================================================================================

/// One currency: where GameManager keeps it, and the event the game raises when it changes.
struct Currency
{
    int amount = 0;
    FieldInfo *changed = nullptr;
    const MethodInfo *raise = nullptr; // the event delegate's Invoke
    int raiseParams = 0;               // 1 when the event carries the new amount
};

/// Something that lies on the ground until hits open it: a booster pack, or a box of them.
struct Openable
{
    FieldInfo *all = nullptr; // static List of every one in the battle
    int items = 0, size = 0;  // that list's _items and _size
    int slide = 0;            // the coroutine moving a thrown one to where it lands, null once there
    int popIn = 0;            // the coroutine of its appearing, null once done; 0 for one with none
    const MethodInfo *hit = nullptr; // TakeDamage(float): ignores one that is opened, held or being destroyed
};

struct Game
{
    // GameManager
    void *update = nullptr; // Update(): the frame hook
    int phase = 0;          // _currentPhase
    int foiliumEverGained = 0;
    Currency coins, mastery, foilium, skulls, fruits, shards, zenith;
    const MethodInfo *spawnPack = nullptr; // DevSpawnPack(BoosterPackDefinition): false outside a battle

    // PackShopUI: whether the automatic spending before a battle has something to buy
    void *affordableAutoBuy = nullptr;
    void *affordableRoguelike = nullptr;

    // SaveCatalog: everything a save may name, packs among them, by asset name
    const MethodInfo *buildCatalog = nullptr; // static Build(GameManager)
    int catalogPacks = 0;                     // _packs: Dictionary<string, BoosterPackDefinition>
    int dictEntries = 0, dictCount = 0;

    // Bonfire: the tower
    void *towerDamage = nullptr;  // TakeDamage(float, bool, Monster)
    void *towerCrumble = nullptr; // TickCrumbling(): takes health without TakeDamage
    int towerShield = 0;

    // Hero
    void *heroDamage = nullptr; // TakeDamage(float, Vector2?, Monster, bool, bool)
    void *heroPoison = nullptr; // ApplyStatusPoisonDamage(float): takes health without TakeDamage
    int heroShield = 0;

    // BossTentacleHold: a boss holding a hero
    void *tentacleConvert = nullptr;              // BeginConvert(): kills the hero for an egg
    const MethodInfo *tentacleRetract = nullptr; // BeginRetract(): lets the hero go

    // Monster: a black hole holding heroes in its orbits
    void *blackHoleDevour = nullptr;               // DevourBlackHoleSlotAt(int): removes the hero for good
    const MethodInfo *blackHoleRelease = nullptr; // ReleaseBlackHoleSlotAt(int, bool): lets the hero go

    // CursorDamagePerSecond
    void *cursorHit = nullptr;  // HitArea(Vector2, float, float, bool, int, bool)
    void *cursorTick = nullptr; // ApplyTick(float, float): every time the cursor may deal damage

    Openable packs, boxes;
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

    FieldInfo *field(Il2CppClass *klass, const char *name)
    {
        if (!klass)
            return nullptr;
        FieldInfo *found = API::il2cpp_class_get_field_from_name(klass, name);
        if (!found)
            miss(klass, name);
        return found;
    }

    int offset(Il2CppClass *klass, const char *name)
    {
        FieldInfo *found = field(klass, name);
        return found ? static_cast<int>(API::il2cpp_field_get_offset(found)) : 0;
    }

    const MethodInfo *method(Il2CppClass *klass, const char *name, int params)
    {
        if (!klass)
            return nullptr;
        void *iter = nullptr;
        while (const MethodInfo *candidate = API::il2cpp_class_get_methods(klass, &iter))
            if (strcmp(API::il2cpp_method_get_name(candidate), name) == 0 &&
                static_cast<int>(API::il2cpp_method_get_param_count(candidate)) == params)
                return candidate;
        miss(klass, name);
        return nullptr;
    }

    void *code(Il2CppClass *klass, const char *name, int params)
    {
        const MethodInfo *found = method(klass, name, params);
        return found ? reinterpret_cast<void *>(found->methodPointer) : nullptr;
    }

    /// The class of a field's declared type, e.g. Action<int> for OnCoinsChanged.
    Il2CppClass *fieldClass(Il2CppClass *klass, const char *name)
    {
        FieldInfo *found = field(klass, name);
        return found ? API::il2cpp_type_get_class_or_element_class(API::il2cpp_field_get_type(found)) : nullptr;
    }

    const std::string &missing() const { return missing_; }

private:
    void miss(const char *name) { append(name); }
    void miss(Il2CppClass *klass, const char *member) { append(std::string(API::il2cpp_class_get_name(klass)) + "." + member); }
    void append(const std::string &name) { missing_ += missing_.empty() ? name : ", " + name; }

    std::string missing_;
};

Currency ResolveCurrency(Resolver &r, Il2CppClass *manager, const char *amount, const char *changed, int raiseParams)
{
    Currency c;
    c.amount = r.offset(manager, amount);
    c.changed = r.field(manager, changed);
    c.raise = r.method(r.fieldClass(manager, changed), "Invoke", raiseParams);
    c.raiseParams = raiseParams;
    return c;
}

Openable ResolveOpenable(Resolver &r, Il2CppClass *klass, const char *popIn)
{
    Openable o;
    Il2CppClass *list = r.fieldClass(klass, "All");
    o.all = r.field(klass, "All");
    o.items = r.offset(list, "_items");
    o.size = r.offset(list, "_size");
    o.slide = r.offset(klass, "_thrownSlideRoutine");
    o.popIn = popIn ? r.offset(klass, popIn) : 0;
    o.hit = r.method(klass, "TakeDamage", 1);
    return o;
}

bool Resolve(std::string &error)
{
    Resolver r;
    const char *game = "Assembly-CSharp";

    Il2CppClass *manager = r.type(game, "", "GameManager");
    g.update = r.code(manager, "Update", 0);
    g.phase = r.offset(manager, "_currentPhase");
    g.foiliumEverGained = r.offset(manager, "_foiliumEverGained");
    g.coins = ResolveCurrency(r, manager, "<coins>k__BackingField", "OnCoinsChanged", 1);
    g.mastery = ResolveCurrency(r, manager, "<mastery>k__BackingField", "OnMasteryChanged", 1);
    g.foilium = ResolveCurrency(r, manager, "_foilium", "OnFoiliumChanged", 0);
    g.skulls = ResolveCurrency(r, manager, "_skulls", "OnSkullsChanged", 0);
    g.fruits = ResolveCurrency(r, manager, "_fruits", "OnFruitsChanged", 0);
    g.shards = ResolveCurrency(r, manager, "_shards", "OnShardsChanged", 0);
    g.zenith = ResolveCurrency(r, manager, "<zenith>k__BackingField", "OnZenithChanged", 1);
    g.spawnPack = r.method(manager, "DevSpawnPack", 1);

    Il2CppClass *shop = r.type(game, "", "PackShopUI");
    g.affordableAutoBuy = r.code(shop, "HasAffordableAutoBuy", 0);
    g.affordableRoguelike = r.code(shop, "HasAffordableRoguelikeOffer", 0);

    Il2CppClass *catalog = r.type(game, "", "SaveCatalog");
    Il2CppClass *packs = r.fieldClass(catalog, "_packs");
    g.buildCatalog = r.method(catalog, "Build", 1);
    g.catalogPacks = r.offset(catalog, "_packs");
    g.dictEntries = r.offset(packs, "_entries");
    g.dictCount = r.offset(packs, "_count");

    Il2CppClass *tower = r.type(game, "", "Bonfire");
    g.towerDamage = r.code(tower, "TakeDamage", 3);
    g.towerCrumble = r.code(tower, "TickCrumbling", 0);
    g.towerShield = r.offset(tower, "_currentShield");

    Il2CppClass *hero = r.type(game, "", "Hero");
    g.heroDamage = r.code(hero, "TakeDamage", 5);
    g.heroPoison = r.code(hero, "ApplyStatusPoisonDamage", 1);
    g.heroShield = r.offset(hero, "_currentShield");

    Il2CppClass *tentacle = r.type(game, "", "BossTentacleHold");
    g.tentacleConvert = r.code(tentacle, "BeginConvert", 0);
    g.tentacleRetract = r.method(tentacle, "BeginRetract", 0);

    Il2CppClass *monster = r.type(game, "", "Monster");
    g.blackHoleDevour = r.code(monster, "DevourBlackHoleSlotAt", 1);
    g.blackHoleRelease = r.method(monster, "ReleaseBlackHoleSlotAt", 2);

    Il2CppClass *cursor = r.type(game, "", "CursorDamagePerSecond");
    g.cursorHit = r.code(cursor, "HitArea", 6);
    g.cursorTick = r.code(cursor, "ApplyTick", 2);

    g.packs = ResolveOpenable(r, r.type(game, "", "BoosterPack"), "_spawnPopInRoutine");
    g.boxes = ResolveOpenable(r, r.type(game, "", "BoosterBox"), nullptr);

    if (!r.missing().empty())
    {
        error = "Not found in this version of the game: " + r.missing();
        return false;
    }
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

std::string Utf8(Il2CppString *text)
{
    if (!text)
        return {};
    const Il2CppChar *chars = API::il2cpp_string_chars(text);
    const int length = API::il2cpp_string_length(text);
    const int size = WideCharToMultiByte(CP_UTF8, 0, reinterpret_cast<const wchar_t *>(chars), length, nullptr, 0, nullptr, nullptr);
    std::string out(size, '\0');
    WideCharToMultiByte(CP_UTF8, 0, reinterpret_cast<const wchar_t *>(chars), length, out.data(), size, nullptr, nullptr);
    return out;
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

// ================================================================================================
// Currencies
// ================================================================================================

/// What a Set toggle asked for. The number is stored before the switch, so the frame never holds
/// the previous one.
struct Held
{
    std::atomic<bool> on{false};
    std::atomic<int32_t> value{0};
};

Held g_coins, g_mastery, g_foilium, g_skulls, g_fruits, g_shards, g_zenith;

/// Puts a held currency back when it has moved, and tells the game's screens.
void Hold(void *manager, const Currency &currency, const Held &held)
{
    if (!held.on)
        return;
    int32_t value = held.value;
    int32_t &amount = At<int32_t>(manager, currency.amount);
    if (amount == value)
        return;
    amount = value;

    void *listeners = nullptr;
    API::il2cpp_field_static_get_value(currency.changed, &listeners);
    if (!listeners)
        return;
    void *params[] = {&value};
    std::string error;
    if (!Invoke(currency.raise, listeners, currency.raiseParams ? params : nullptr, error))
        gcm::ReportFrameFailure(error);
}

void HoldCurrencies(void *manager)
{
    if (At<int32_t>(manager, g.phase) == kPhaseInit)
        return;
    Hold(manager, g.coins, g_coins);
    Hold(manager, g.mastery, g_mastery);
    // The game shows foilium once some has been gained, and notes that as it is gained.
    if (g_foilium.on && g_foilium.value > 0)
        At<bool>(manager, g.foiliumEverGained) = true;
    Hold(manager, g.foilium, g_foilium);
    Hold(manager, g.skulls, g_skulls);
    Hold(manager, g.fruits, g_fruits);
    Hold(manager, g.shards, g_shards);
    Hold(manager, g.zenith, g_zenith);
}

// ================================================================================================
// Booster packs
// ================================================================================================

/// The running GameManager, as its last Update saw it. Only the main thread touches it.
void *g_manager = nullptr;

/// An entry of a Dictionary<string, T>, T a class.
struct DictionaryEntry
{
    int32_t hash;
    int32_t next; // below -1 for a removed entry
    Il2CppString *key;
    void *value;
};

/// Every pack in the game by its asset name, e.g. "Pack1_Basic". The names order them, so a pack's
/// ID is its place in here, from 1.
bool ReadPacks(std::map<std::string, void *> &packs, std::string &error)
{
    void *params[] = {g_manager};
    Il2CppObject *catalog = nullptr;
    if (!Invoke(g.buildCatalog, nullptr, params, error, &catalog))
        return false;

    void *dictionary = At<void *>(catalog, g.catalogPacks);
    Il2CppArray *items = At<Il2CppArray *>(dictionary, g.dictEntries);
    const auto *entries = reinterpret_cast<DictionaryEntry *>(reinterpret_cast<char *>(items) + sizeof(Il2CppArray));
    for (int i = 0; i < At<int32_t>(dictionary, g.dictCount); ++i)
        if (entries[i].next >= -1 && entries[i].value)
            packs[Utf8(entries[i].key)] = entries[i].value;
    return true;
}

/// One pack per line, as id>asset name. The trainer has the name the game shows for each.
std::string WritePackList()
{
    std::map<std::string, void *> packs;
    std::string error;
    if (!ReadPacks(packs, error))
        return error;
    std::string rows;
    int id = 0;
    for (const auto &[name, pack] : packs)
        rows += std::to_string(++id) + ">" + name + "\n";
    return "OK:" + rows;
}

std::string SpawnPackNow(int id)
{
    if (At<int32_t>(g_manager, g.phase) != kPhaseSurvive)
        return kStartBattle;
    std::map<std::string, void *> packs;
    std::string error;
    if (!ReadPacks(packs, error))
        return error;
    if (id < 1 || id > static_cast<int>(packs.size()))
        return kNoSuchPack;
    const auto &[name, pack] = *std::next(packs.begin(), id - 1);

    void *params[] = {pack};
    Il2CppObject *spawned = nullptr;
    if (!Invoke(g.spawnPack, g_manager, params, error, &spawned))
        return error;
    if (!spawned || !*static_cast<bool *>(API::il2cpp_object_unbox(spawned)))
        return kStartBattle;
    gcm::Log() << "[+] Spawned " << name;
    return gcm::kOk;
}

/// Opens every one that has come to rest. Opening one may take others off the list, so it is read
/// anew at each step, from its end.
void OpenAll(const Openable &kind)
{
    void *list = nullptr;
    API::il2cpp_field_static_get_value(kind.all, &list);
    if (!list)
        return;
    for (int32_t i = At<int32_t>(list, kind.size) - 1; i >= 0; --i)
    {
        if (i >= At<int32_t>(list, kind.size))
            continue;
        void *one = reinterpret_cast<void **>(At<char *>(list, kind.items) + sizeof(Il2CppArray))[i];
        if (!one || At<void *>(one, kind.slide) || (kind.popIn && At<void *>(one, kind.popIn)))
            continue;
        float amount = kOpeningHit;
        void *params[] = {&amount};
        std::string error;
        if (!Invoke(kind.hit, one, params, error))
            gcm::ReportFrameFailure(error);
    }
}

// ================================================================================================
// Hooks
// ================================================================================================

std::atomic<bool> g_tower{false}, g_heroes{false}, g_cursor{false}, g_openPacks{false};
std::atomic<float> g_cursorMultiplier{1.0f};

/// Around one TakeDamage call: a shield no hit gets through, and the real one back afterwards. The
/// hit goes through the game's own code, so everything it sets off still happens.
class ShieldGuard
{
public:
    ShieldGuard(void *target, int offset) : shield(At<float>(target, offset)), real(shield) { shield = kShieldHeadroom; }
    ~ShieldGuard() { shield = real; }

    ShieldGuard(const ShieldGuard &) = delete;
    ShieldGuard &operator=(const ShieldGuard &) = delete;

private:
    float &shield;
    float real;
};

typedef void (*Plain_t)(void *self, const MethodInfo *method);
typedef bool (*Ask_t)(void *self, const MethodInfo *method);

Plain_t g_originalUpdate = nullptr;

void Detour_Update(void *self, const MethodInfo *method)
{
    g_originalUpdate(self, method);
    if (!self)
        return;
    g_manager = self;
    gcm::RunQueued();
    HoldCurrencies(self);
}

typedef void (*TowerDamage_t)(void *self, float amount, bool allowBarricadeAbsorb, void *monster, const MethodInfo *method);
TowerDamage_t g_originalTowerDamage = nullptr;

/// Damage with neither a monster nor the barricade allowed is the player giving the tower up by
/// holding R, which stays.
void Detour_TowerDamage(void *self, float amount, bool allowBarricadeAbsorb, void *monster, const MethodInfo *method)
{
    if (!g_tower || !self || (!allowBarricadeAbsorb && !monster))
        return g_originalTowerDamage(self, amount, allowBarricadeAbsorb, monster, method);
    ShieldGuard guard(self, g.towerShield);
    g_originalTowerDamage(self, amount, allowBarricadeAbsorb, monster, method);
}

Plain_t g_originalTowerCrumble = nullptr;

void Detour_TowerCrumble(void *self, const MethodInfo *method)
{
    if (!g_tower)
        g_originalTowerCrumble(self, method);
}

/// knockback is a Vector2?, 12 bytes, which the calling convention passes by address.
typedef void (*HeroDamage_t)(void *self, float amount, void *knockback, void *monster, bool ignoreBlock, bool reactiveThorns,
                             const MethodInfo *method);
HeroDamage_t g_originalHeroDamage = nullptr;

void Detour_HeroDamage(void *self, float amount, void *knockback, void *monster, bool ignoreBlock, bool reactiveThorns,
                       const MethodInfo *method)
{
    if (!g_heroes || !self)
        return g_originalHeroDamage(self, amount, knockback, monster, ignoreBlock, reactiveThorns, method);
    ShieldGuard guard(self, g.heroShield);
    g_originalHeroDamage(self, amount, knockback, monster, ignoreBlock, reactiveThorns, method);
}

typedef void (*HeroPoison_t)(void *self, float amount, const MethodInfo *method);
HeroPoison_t g_originalHeroPoison = nullptr;

void Detour_HeroPoison(void *self, float amount, const MethodInfo *method)
{
    if (!g_heroes)
        g_originalHeroPoison(self, amount, method);
}

Plain_t g_originalTentacleConvert = nullptr;

void Detour_TentacleConvert(void *self, const MethodInfo *method)
{
    if (!g_heroes || !self)
        return g_originalTentacleConvert(self, method);
    std::string error;
    if (!Invoke(g.tentacleRetract, self, nullptr, error))
        gcm::ReportFrameFailure(error);
}

typedef void (*BlackHoleDevour_t)(void *self, int32_t slot, const MethodInfo *method);
BlackHoleDevour_t g_originalBlackHoleDevour = nullptr;

/// Both methods take the hero out of the slot, so the black hole carries on the same way.
void Detour_BlackHoleDevour(void *self, int32_t slot, const MethodInfo *method)
{
    if (!g_heroes || !self)
        return g_originalBlackHoleDevour(self, slot, method);
    bool clearCapture = true;
    void *params[] = {&slot, &clearCapture};
    std::string error;
    if (!Invoke(g.blackHoleRelease, self, params, error))
        gcm::ReportFrameFailure(error);
}

/// pos is a Vector2, 8 bytes, which the calling convention passes in an integer register.
/// heroDamage is what confused heroes take; lethalDamage is what everything else does.
typedef void (*CursorHit_t)(void *self, uint64_t pos, float heroDamage, float lethalDamage, bool infinite, int32_t hits,
                            bool healing, const MethodInfo *method);
CursorHit_t g_originalCursorHit = nullptr;

void Detour_CursorHit(void *self, uint64_t pos, float heroDamage, float lethalDamage, bool infinite, int32_t hits,
                      bool healing, const MethodInfo *method)
{
    if (g_cursor)
        lethalDamage *= g_cursorMultiplier;
    g_originalCursorHit(self, pos, heroDamage, lethalDamage, infinite, hits, healing, method);
}

typedef void (*CursorTick_t)(void *self, float damage, float radius, const MethodInfo *method);
CursorTick_t g_originalCursorTick = nullptr;

void Detour_CursorTick(void *self, float damage, float radius, const MethodInfo *method)
{
    g_originalCursorTick(self, damage, radius, method);
    if (!g_openPacks)
        return;
    OpenAll(g.boxes);
    OpenAll(g.packs);
}

/// The automatic spending before a battle buys until the coins run out, so while they are held it
/// has nothing to buy. The game skips it the same way in its own god mode.
Ask_t g_originalAffordableAutoBuy = nullptr;
Ask_t g_originalAffordableRoguelike = nullptr;

bool Detour_AffordableAutoBuy(void *self, const MethodInfo *method)
{
    return !g_coins.on && g_originalAffordableAutoBuy(self, method);
}

bool Detour_AffordableRoguelike(void *self, const MethodInfo *method)
{
    return !g_coins.on && g_originalAffordableRoguelike(self, method);
}

// ================================================================================================
// Setup
// ================================================================================================

/// One hook. Installed once: a setup that failed part way picks up where it stopped.
template <class Detour>
bool Hook(void *target, Detour *detour, Detour **original, const char *name, std::string &error)
{
    if (*original)
        return true;

    MH_STATUS status = MH_CreateHook(target, reinterpret_cast<void *>(detour), reinterpret_cast<void **>(original));
    if (status == MH_OK)
        status = MH_EnableHook(target);
    if (status == MH_OK)
        return true;

    MH_RemoveHook(target);
    *original = nullptr;
    error = std::string("Failed to hook ") + name + ": " + MH_StatusToString(status);
    return false;
}

std::mutex g_setupLock;
bool g_ready = false;

/// Resolves everything and installs the hooks, once. It runs on an export's thread, attached to the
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

    if (!Hook(g.towerDamage, &Detour_TowerDamage, &g_originalTowerDamage, "Bonfire.TakeDamage", error) ||
        !Hook(g.towerCrumble, &Detour_TowerCrumble, &g_originalTowerCrumble, "Bonfire.TickCrumbling", error) ||
        !Hook(g.heroDamage, &Detour_HeroDamage, &g_originalHeroDamage, "Hero.TakeDamage", error) ||
        !Hook(g.heroPoison, &Detour_HeroPoison, &g_originalHeroPoison, "Hero.ApplyStatusPoisonDamage", error) ||
        !Hook(g.tentacleConvert, &Detour_TentacleConvert, &g_originalTentacleConvert, "BossTentacleHold.BeginConvert", error) ||
        !Hook(g.blackHoleDevour, &Detour_BlackHoleDevour, &g_originalBlackHoleDevour, "Monster.DevourBlackHoleSlotAt", error) ||
        !Hook(g.cursorHit, &Detour_CursorHit, &g_originalCursorHit, "CursorDamagePerSecond.HitArea", error) ||
        !Hook(g.cursorTick, &Detour_CursorTick, &g_originalCursorTick, "CursorDamagePerSecond.ApplyTick", error) ||
        !Hook(g.affordableAutoBuy, &Detour_AffordableAutoBuy, &g_originalAffordableAutoBuy, "PackShopUI.HasAffordableAutoBuy", error) ||
        !Hook(g.affordableRoguelike, &Detour_AffordableRoguelike, &g_originalAffordableRoguelike,
              "PackShopUI.HasAffordableRoguelikeOffer", error) ||
        !Hook(g.update, &Detour_Update, &g_originalUpdate, "GameManager.Update", error))
        return false;

    g_ready = true;
    gcm::Log() << "[+] Ready.";
    return true;
}

/// The shape of every export: make sure the hooks are in, then answer with what body says.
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

std::string SetFlag(std::atomic<bool> &flag, bool on, const char *name)
{
    flag = on;
    gcm::Log() << "[+] " << name << (on ? " on" : " off");
    return gcm::kOk;
}

std::string SetHeld(Held &held, const CheatArgs &args, const char *name)
{
    held.value = args.value;
    return SetFlag(held.on, args.enable != 0, name);
}
} // namespace

// ================================================================================================
// Exports (called by the trainer on remote threads; see NativePayload.h)
// ================================================================================================

extern "C" __declspec(dllexport) DWORD WINAPI InvincibleTower(LPVOID call)
{
    return Answer(call, [](const CheatArgs &a) { return SetFlag(g_tower, a.enable != 0, "Invincible Tower"); });
}

extern "C" __declspec(dllexport) DWORD WINAPI InvincibleHeroes(LPVOID call)
{
    return Answer(call, [](const CheatArgs &a) { return SetFlag(g_heroes, a.enable != 0, "Invincible Heroes"); });
}

extern "C" __declspec(dllexport) DWORD WINAPI CursorDamage(LPVOID call)
{
    return Answer(call, [](const CheatArgs &a)
                  {
                      g_cursorMultiplier = a.multiplier;
                      return SetFlag(g_cursor, a.enable != 0, "Cursor Damage Multiplier"); });
}

extern "C" __declspec(dllexport) DWORD WINAPI SetCoins(LPVOID call)
{
    return Answer(call, [](const CheatArgs &a) { return SetHeld(g_coins, a, "Set Coins"); });
}

extern "C" __declspec(dllexport) DWORD WINAPI SetMastery(LPVOID call)
{
    return Answer(call, [](const CheatArgs &a) { return SetHeld(g_mastery, a, "Set Mastery"); });
}

extern "C" __declspec(dllexport) DWORD WINAPI SetFoilium(LPVOID call)
{
    return Answer(call, [](const CheatArgs &a) { return SetHeld(g_foilium, a, "Set Foilium"); });
}

extern "C" __declspec(dllexport) DWORD WINAPI SetSkulls(LPVOID call)
{
    return Answer(call, [](const CheatArgs &a) { return SetHeld(g_skulls, a, "Set Skulls"); });
}

extern "C" __declspec(dllexport) DWORD WINAPI SetFruits(LPVOID call)
{
    return Answer(call, [](const CheatArgs &a) { return SetHeld(g_fruits, a, "Set Fruits"); });
}

extern "C" __declspec(dllexport) DWORD WINAPI SetShards(LPVOID call)
{
    return Answer(call, [](const CheatArgs &a) { return SetHeld(g_shards, a, "Set Shards"); });
}

extern "C" __declspec(dllexport) DWORD WINAPI SetZenith(LPVOID call)
{
    return Answer(call, [](const CheatArgs &a) { return SetHeld(g_zenith, a, "Set Zenith"); });
}

extern "C" __declspec(dllexport) DWORD WINAPI SpawnPack(LPVOID call)
{
    return Answer(call, [](const CheatArgs &a)
                  {
                      const int id = a.value;
                      return gcm::RunCheat([id] { return SpawnPackNow(id); }); });
}

extern "C" __declspec(dllexport) DWORD WINAPI AutoOpenPacks(LPVOID call)
{
    return Answer(call, [](const CheatArgs &a) { return SetFlag(g_openPacks, a.enable != 0, "Auto Open Packs"); });
}

extern "C" __declspec(dllexport) DWORD WINAPI GetPackList(LPVOID call)
{
    static gcm::Snapshot packs;
    return gcm::Serve(call, []() -> std::string
    {
        std::string error;
        if (!EnsureReady(error))
            return error;
        return gcm::ReadFromGame(packs, [] { return WritePackList(); });
    });
}
