// IL2CPP.cpp
// The payload injected into Booster Pack Heroes. Each export runs on a thread the trainer starts in
// the game and answers through gcm::Serve() (NativePayload.h): "OK", or the reason it refused.
//
// The two invincibility toggles and the cursor multiplier are flags that hooks on the game's damage
// and healing methods read. The currencies are held from a hook on GameManager.Update, which runs
// every frame for the whole session: a value that moved is put back, and the game's own change
// event is raised so its screens follow. Spawning a pack is a one-off, run on the main thread
// through gcm::RunCheat() from the same hook. Opening the packs on the ground, and breaking the ice
// some arrive in, goes with the cursor's own damage tick, which only comes while a battle runs and
// nothing freezes it. What a pack gives is decided where the game picks its cards, rolls for foil and
// an Interloper, and puts a card down. Game methods are called through il2cpp_runtime_invoke, so a managed exception
// comes back as text rather than unwinding through here.
#pragma warning(disable : 4996)

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "NativePayload.h"
#include "il2cpp/il2cpp.h"

using namespace IL2CPP;

/// Mirrors Trainer::CheatArgs in trainer.h, which copies it into the game byte for byte.
struct CheatArgs
{
    int32_t enable;
    int32_t value;
    float multiplier;
    int32_t buff;
};

/// What Set Pack Contents makes packs give, by the numbers of the trainer's Rarity List. From common
/// to legendary they are the game's HeroRarity and one.
enum Rarity : int32_t
{
    kAnyRarity = 0,
    kCommon = 1,
    kLegendary = 4,
    kInterloper = 5,
};

/// And of its Buff List.
enum Buff : int32_t
{
    kNoBuff = 0,
    kFoil = 1,
    kGiant = 2,
    kCharged = 3,
    kLegacyStars = 4,
    kAllBuffs = 5,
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

/// DamagePopupKind: the number the cursor's own hits show.
constexpr int32_t kPopupHeroDamage = 0;

/// The most Legacy Stars a hero takes: maxStacks of the game's RankUp status.
constexpr int32_t kMaxLegacyStars = 3;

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

/// The static List a class keeps of every one of its objects in the battle.
struct Roster
{
    Il2CppClass *klass = nullptr;
    FieldInfo *all = nullptr;
    int items = 0, size = 0; // the list's _items and _size
};

/// Something that lies on the ground until hits open it: a booster pack, or a box of them.
struct Openable
{
    Roster roster;
    int slide = 0; // the coroutine moving a thrown one to where it lands, null once there
    int popIn = 0; // the coroutine of its appearing, null once done; 0 for one with none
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
    void *cursorHeal = nullptr; // HealHeroesInHits(int, float, SpellDefinition)
    void *cursorTick = nullptr; // ApplyTick(float, float): every time the cursor may deal damage

    Openable packs, boxes;

    // IceCube: ice that breaks after a number of hits. It holds a pack, a box, a hero or a monster.
    Roster iceCubes;
    int iceEntering = 0;       // _entering: still sliding in from outside the screen
    int iceShatterPending = 0; // _shatterPending: set by the last hit, breaks it later that frame
    int iceOnShatter = 0;      // _onShatter: what puts the pack or box on the ground, null for the others

    // FrozenPack: a relic hunt's pack, in ice with health of its own
    Roster frozenPacks;
    int frozenEntered = 0;                  // _enteredPlayfield: all of it is on the screen
    int frozenHealth = 0;                   // _currentHp
    const MethodInfo *frozenHit = nullptr; // ApplyDamage(float, DamagePopupKind): ignores one already broken

    // Cards that have a rarity
    Il2CppClass *heroCard = nullptr, *tomeCard = nullptr;
    int heroCardRarity = 0, tomeCardRarity = 0;

    // The cards a pack draws from: a List<WeightedCard>
    int poolItems = 0, poolSize = 0;
    int poolCard = 0; // WeightedCard.card
    const MethodInfo *poolNew = nullptr, *poolAdd = nullptr;

    // BoosterPack: what comes out of one
    void *buildPool = nullptr; // static BuildPoolForWeightedPick(...): the cards it can draw now, sometimes the pack's own list
    void *pickCard = nullptr;  // static PickWeightedCardWithRareTilt(List, float, BoosterPackDefinition): draws one
    void *spawnCard = nullptr; // SpawnCard(...): puts one down
    void *open = nullptr;      // OpenAndDestroy()
    void *preRoll = nullptr;   // TryPreRollOpenContents(): settles the contents, Interloper first, at the first hit
    const MethodInfo *preRollMethod = nullptr;
    int packDefinition = 0;
    int packOpened = 0;
    int packDestroyed = 0;     // _destroyedByMonsters: it opens to nothing
    int packPreRolled = 0;     // _preRollAttempted
    int packPreview = 0;       // _previewCard: the card an upgrade shows on the pack, drawn before the rest
    int packLegacy = 0;        // _isLegacy: grows stronger while unopened
    int packGiant = 0;         // _guaranteedGiant: its heroes come out giant
    int packStars = 0;         // _jackpotLegacyStars: stars its heroes and tomes come out with

    // FoilManager
    void *rollFoil = nullptr;                 // RollIsFoil(BoosterPackDefinition, ScriptableObject)
    const MethodInfo *foilEligible = nullptr; // IsFoilEligible(ScriptableObject): a card already discovered
    const MethodInfo *foilExists = nullptr;   // static CanRollFoil(ScriptableObject)

    // Interlopers
    const MethodInfo *interloperConfig = nullptr; // static InterloperManager.get_Config()
    const MethodInfo *interloperTier = nullptr;   // InterloperConfig.TryGetPackTier(BoosterPackDefinition, out): a pack that can hold one
    FieldInfo *interloperForced = nullptr;        // static DevForceInterloper: every roll wins, for any hero once none is left to find

    // SkillTreeManager: enemies that come out foil
    void *foilOnSpawn = nullptr;            // TryApplyFoilMonsterOnSpawn(Monster): one that just spawned may turn foil
    void *foilOnTransform = nullptr;        // TryApplyFoilMonsterOnTransform(Monster): one that changed form; true if it did
    const MethodInfo *makeFoil = nullptr;   // ApplyFoilMonster(Monster, bool): not a boss unless told so, nor one already foil
    int monsterFoil = 0;                    // Monster._isFoil

    Roster heroes;
    const MethodInfo *heroCharge = nullptr; // Hero.ApplyCharge(): for as long as the hero lives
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

Roster ResolveRoster(Resolver &r, Il2CppClass *klass)
{
    Roster roster;
    Il2CppClass *list = r.fieldClass(klass, "All");
    roster.klass = klass;
    roster.all = r.field(klass, "All");
    roster.items = r.offset(list, "_items");
    roster.size = r.offset(list, "_size");
    return roster;
}

Openable ResolveOpenable(Resolver &r, Il2CppClass *klass, const char *popIn)
{
    Openable o;
    o.roster = ResolveRoster(r, klass);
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
    g.cursorHeal = r.code(cursor, "HealHeroesInHits", 3);
    g.cursorTick = r.code(cursor, "ApplyTick", 2);

    Il2CppClass *pack = r.type(game, "", "BoosterPack");
    g.packs = ResolveOpenable(r, pack, "_spawnPopInRoutine");
    g.boxes = ResolveOpenable(r, r.type(game, "", "BoosterBox"), nullptr);

    Il2CppClass *iceCube = r.type(game, "", "IceCube");
    g.iceCubes = ResolveRoster(r, iceCube);
    g.iceEntering = r.offset(iceCube, "_entering");
    g.iceShatterPending = r.offset(iceCube, "_shatterPending");
    g.iceOnShatter = r.offset(iceCube, "_onShatter");

    Il2CppClass *frozenPack = r.type(game, "", "FrozenPack");
    g.frozenPacks = ResolveRoster(r, frozenPack);
    g.frozenEntered = r.offset(frozenPack, "_enteredPlayfield");
    g.frozenHealth = r.offset(frozenPack, "_currentHp");
    g.frozenHit = r.method(frozenPack, "ApplyDamage", 2);

    g.heroCard = r.type(game, "", "HeroDefinition");
    g.heroCardRarity = r.offset(g.heroCard, "rarity");
    g.tomeCard = r.type(game, "", "TomeDefinition");
    g.tomeCardRarity = r.offset(g.tomeCard, "rarity");

    Il2CppClass *pool = r.fieldClass(r.type(game, "", "BoosterPackDefinition"), "cardPool");
    g.poolItems = r.offset(pool, "_items");
    g.poolSize = r.offset(pool, "_size");
    g.poolNew = r.method(pool, ".ctor", 0);
    g.poolAdd = r.method(pool, "Add", 1);
    g.poolCard = r.offset(r.type(game, "", "WeightedCard"), "card");

    g.buildPool = r.code(pack, "BuildPoolForWeightedPick", 7);
    g.pickCard = r.code(pack, "PickWeightedCardWithRareTilt", 3);
    g.spawnCard = r.code(pack, "SpawnCard", 9);
    g.open = r.code(pack, "OpenAndDestroy", 0);
    g.preRoll = r.code(pack, "TryPreRollOpenContents", 0);
    g.preRollMethod = r.method(pack, "TryPreRollOpenContents", 0);
    g.packDefinition = r.offset(pack, "def");
    g.packOpened = r.offset(pack, "opened");
    g.packDestroyed = r.offset(pack, "_destroyedByMonsters");
    g.packPreRolled = r.offset(pack, "_preRollAttempted");
    g.packPreview = r.offset(pack, "_previewCard");
    g.packLegacy = r.offset(pack, "_isLegacy");
    g.packGiant = r.offset(pack, "_guaranteedGiant");
    g.packStars = r.offset(pack, "_jackpotLegacyStars");

    Il2CppClass *foil = r.type(game, "", "FoilManager");
    g.rollFoil = r.code(foil, "RollIsFoil", 2);
    g.foilEligible = r.method(foil, "IsFoilEligible", 1);
    g.foilExists = r.method(foil, "CanRollFoil", 1);

    Il2CppClass *interlopers = r.type(game, "", "InterloperManager");
    g.interloperConfig = r.method(interlopers, "get_Config", 0);
    g.interloperForced = r.field(interlopers, "<DevForceInterloper>k__BackingField");
    g.interloperTier = r.method(r.type(game, "", "InterloperConfig"), "TryGetPackTier", 2);

    Il2CppClass *skillTree = r.type(game, "", "SkillTreeManager");
    g.foilOnSpawn = r.code(skillTree, "TryApplyFoilMonsterOnSpawn", 1);
    g.foilOnTransform = r.code(skillTree, "TryApplyFoilMonsterOnTransform", 1);
    g.makeFoil = r.method(skillTree, "ApplyFoilMonster", 2);
    g.monsterFoil = r.offset(monster, "_isFoil");

    g.heroes = ResolveRoster(r, hero);
    g.heroCharge = r.method(hero, "ApplyCharge", 0);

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

/// Calls a game method that answers yes or no. A failure is reported, and counts as no.
bool Ask(const MethodInfo *method, void *self, void **params)
{
    std::string error;
    Il2CppObject *answer = nullptr;
    if (Invoke(method, self, params, error, &answer))
        return answer && *static_cast<bool *>(API::il2cpp_object_unbox(answer));
    gcm::ReportFrameFailure(error);
    return false;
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

/// Hands every object on a roster to body. That may take it or others off the list, so the list is
/// read anew at each step, from its end. The class is initialised first: the game does that when it
/// first uses one, and there may have been none of these yet.
template <class Body>
void ForEach(const Roster &roster, Body body)
{
    API::il2cpp_runtime_class_init(roster.klass);
    void *list = nullptr;
    API::il2cpp_field_static_get_value(roster.all, &list);
    if (!list)
        return;
    for (int32_t i = At<int32_t>(list, roster.size) - 1; i >= 0; --i)
    {
        if (i >= At<int32_t>(list, roster.size))
            continue;
        if (void *one = reinterpret_cast<void **>(At<char *>(list, roster.items) + sizeof(Il2CppArray))[i])
            body(one);
    }
}

/// Opens every one that has come to rest.
void OpenAll(const Openable &kind)
{
    ForEach(kind.roster, [&](void *one)
    {
        if (At<void *>(one, kind.slide) || (kind.popIn && At<void *>(one, kind.popIn)))
            return;
        float amount = kOpeningHit;
        void *params[] = {&amount};
        std::string error;
        if (!Invoke(kind.hit, one, params, error))
            gcm::ReportFrameFailure(error);
    });
}

/// Breaks the ice around packs and boxes, once it has slid onto the screen: what comes out lies where
/// the ice was. Ice around a hero or a monster is left alone.
void BreakPackIce()
{
    ForEach(g.iceCubes, [](void *ice)
    {
        if (At<void *>(ice, g.iceOnShatter) && !At<bool>(ice, g.iceEntering))
            At<bool>(ice, g.iceShatterPending) = true;
    });

    ForEach(g.frozenPacks, [](void *ice)
    {
        if (!At<bool>(ice, g.frozenEntered))
            return;
        float amount = At<float>(ice, g.frozenHealth);
        int32_t popup = kPopupHeroDamage;
        void *params[] = {&amount, &popup};
        std::string error;
        if (!Invoke(g.frozenHit, ice, params, error))
            gcm::ReportFrameFailure(error);
    });
}

// ================================================================================================
// What packs give
// ================================================================================================

std::atomic<bool> g_contents{false};
std::atomic<int32_t> g_rarity{kAnyRarity}, g_buff{kNoBuff};

bool Wants(Buff buff)
{
    return g_contents && (g_buff == buff || g_buff == kAllBuffs);
}

/// A card's rarity by the numbers above, or none for a card that is neither a hero nor a tome.
int32_t RarityOf(void *card)
{
    if (!card)
        return kAnyRarity;
    Il2CppClass *klass = API::il2cpp_object_get_class(static_cast<Il2CppObject *>(card));
    if (API::il2cpp_class_is_assignable_from(g.heroCard, klass))
        return At<int32_t>(card, g.heroCardRarity) + kCommon;
    if (API::il2cpp_class_is_assignable_from(g.tomeCard, klass))
        return At<int32_t>(card, g.tomeCardRarity) + kCommon;
    return kAnyRarity;
}

/// The cards of a pool that have the rarity asked for. They go into a list of their own, since a pool
/// can be the pack's. A pool with no such card stays as it is.
void *Narrow(void *pool)
{
    const int32_t rarity = g_rarity;
    if (!g_contents || !pool || rarity < kCommon || rarity > kLegendary)
        return pool;

    void **cards = reinterpret_cast<void **>(At<char *>(pool, g.poolItems) + sizeof(Il2CppArray));
    const int32_t size = At<int32_t>(pool, g.poolSize);
    std::vector<void *> kept;
    for (int32_t i = 0; i < size; ++i)
        if (cards[i] && RarityOf(At<void *>(cards[i], g.poolCard)) == rarity)
            kept.push_back(cards[i]);
    if (kept.empty() || static_cast<int32_t>(kept.size()) == size)
        return pool;

    std::string error;
    Il2CppObject *narrowed = API::il2cpp_object_new(API::il2cpp_object_get_class(static_cast<Il2CppObject *>(pool)));
    bool filled = Invoke(g.poolNew, narrowed, nullptr, error);
    for (size_t i = 0; filled && i < kept.size(); ++i)
    {
        void *params[] = {kept[i]};
        filled = Invoke(g.poolAdd, narrowed, params, error);
    }
    if (filled)
        return narrowed;
    gcm::ReportFrameFailure(error);
    return pool;
}

/// Whether an Interloper is asked for and the game lets this pack hold one: the packs heroes come in.
bool WantsInterloper(void *pack)
{
    if (!g_contents || g_rarity != kInterloper)
        return false;
    std::string error;
    Il2CppObject *config = nullptr;
    if (!Invoke(g.interloperConfig, nullptr, nullptr, error, &config))
    {
        gcm::ReportFrameFailure(error);
        return false;
    }
    void *definition = At<void *>(pack, g.packDefinition);
    if (!config || !definition)
        return false;
    void *tier = nullptr;
    void *params[] = {definition, &tier};
    return Ask(g.interloperTier, config, params);
}

/// Sets a field for as long as this lives.
template <class T>
class Lend
{
public:
    Lend(T &field, T value) : field(field), real(field) { field = value; }
    ~Lend() { field = real; }

    Lend(const Lend &) = delete;
    Lend &operator=(const Lend &) = delete;

private:
    T &field;
    T real;
};

// ================================================================================================
// Hooks
// ================================================================================================

std::atomic<bool> g_tower{false}, g_heroes{false}, g_cursor{false}, g_openPacks{false}, g_foilEnemies{false};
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

/// Where the cursor heals heroes instead of damaging monsters, a tick calls this besides HitArea, with
/// a share of the same damage. The heal stops at a hero's full health.
typedef bool (*CursorHeal_t)(void *self, int32_t hits, float amount, void *spell, const MethodInfo *method);
CursorHeal_t g_originalCursorHeal = nullptr;

bool Detour_CursorHeal(void *self, int32_t hits, float amount, void *spell, const MethodInfo *method)
{
    if (g_cursor)
        amount *= g_cursorMultiplier;
    return g_originalCursorHeal(self, hits, amount, spell, method);
}

typedef void (*CursorTick_t)(void *self, float damage, float radius, const MethodInfo *method);
CursorTick_t g_originalCursorTick = nullptr;

void Detour_CursorTick(void *self, float damage, float radius, const MethodInfo *method)
{
    g_originalCursorTick(self, damage, radius, method);
    if (!g_openPacks)
        return;
    BreakPackIce();
    OpenAll(g.boxes);
    OpenAll(g.packs);
}

typedef void *(*BuildPool_t)(void *definition, void *novelty, void *tomes, void *rarities, void *consumables, void *upgrades,
                             void *excludedRelics, const MethodInfo *method);
BuildPool_t g_originalBuildPool = nullptr;

void *Detour_BuildPool(void *definition, void *novelty, void *tomes, void *rarities, void *consumables, void *upgrades,
                       void *excludedRelics, const MethodInfo *method)
{
    return Narrow(g_originalBuildPool(definition, novelty, tomes, rarities, consumables, upgrades, excludedRelics, method));
}

/// The card shown on a pack is drawn from a pool that did not come from the method above.
typedef void *(*PickCard_t)(void *pool, float rareTilt, void *definition, const MethodInfo *method);
PickCard_t g_originalPickCard = nullptr;

void *Detour_PickCard(void *pool, float rareTilt, void *definition, const MethodInfo *method)
{
    return g_originalPickCard(Narrow(pool), rareTilt, definition, method);
}

typedef bool (*RollFoil_t)(void *self, void *definition, void *card, const MethodInfo *method);
RollFoil_t g_originalRollFoil = nullptr;

/// Without the chance, a foil asks what a guaranteed one does.
bool Detour_RollFoil(void *self, void *definition, void *card, const MethodInfo *method)
{
    if (!Wants(kFoil) || !self || !card)
        return g_originalRollFoil(self, definition, card, method);
    void *params[] = {card};
    return Ask(g.foilEligible, self, params) && Ask(g.foilExists, nullptr, params);
}

/// position and packPosition are Vector2, as pos above.
typedef void (*SpawnCard_t)(void *self, void *card, uint64_t position, uint64_t packPosition, bool foil, void *openedFrom,
                            void *foils, bool sacrifice, bool interloper, bool fromReveal, const MethodInfo *method);
SpawnCard_t g_originalSpawnCard = nullptr;

/// The pack has a field for giants and one for stars. For charge it has none, so that goes to the heroes
/// the call added. The game gives an Interloper none of the three.
void Detour_SpawnCard(void *self, void *card, uint64_t position, uint64_t packPosition, bool foil, void *openedFrom,
                      void *foils, bool sacrifice, bool interloper, bool fromReveal, const MethodInfo *method)
{
    const bool giant = Wants(kGiant), charged = Wants(kCharged), stars = Wants(kLegacyStars);
    if (!self || interloper || !(giant || charged || stars))
        return g_originalSpawnCard(self, card, position, packPosition, foil, openedFrom, foils, sacrifice, interloper,
                                   fromReveal, method);

    std::vector<void *> present;
    if (charged)
        ForEach(g.heroes, [&](void *hero) { present.push_back(hero); });
    {
        bool &packGiant = At<bool>(self, g.packGiant);
        int32_t &packStars = At<int32_t>(self, g.packStars);
        Lend<bool> lentGiant(packGiant, packGiant || giant);
        Lend<int32_t> lentStars(packStars, stars ? (std::max)(packStars, kMaxLegacyStars) : packStars);
        g_originalSpawnCard(self, card, position, packPosition, foil, openedFrom, foils, sacrifice, interloper, fromReveal,
                            method);
    }
    if (charged)
        ForEach(g.heroes, [&](void *hero)
        {
            std::string error;
            if (std::find(present.begin(), present.end(), hero) == present.end() &&
                !Invoke(g.heroCharge, hero, nullptr, error))
                gcm::ReportFrameFailure(error);
        });
}

Plain_t g_originalPreRoll = nullptr;

/// The game rolls for an Interloper here, though not in a pack that shows a card or grows stronger
/// unopened, so for the roll the pack is neither.
void Detour_PreRoll(void *self, const MethodInfo *method)
{
    if (!self || !WantsInterloper(self))
        return g_originalPreRoll(self, method);

    bool forced = true, before = false;
    API::il2cpp_field_static_get_value(g.interloperForced, &before);
    API::il2cpp_field_static_set_value(g.interloperForced, &forced);

    void **preview = &At<void *>(self, g.packPreview);
    void *shown = *preview;
    *preview = nullptr;
    {
        Lend<bool> notLegacy(At<bool>(self, g.packLegacy), false);
        g_originalPreRoll(self, method);
    }
    API::il2cpp_gc_wbarrier_set_field(static_cast<Il2CppObject *>(self), preview, shown);

    API::il2cpp_field_static_set_value(g.interloperForced, &before);
}

Plain_t g_originalOpen = nullptr;

/// A pack opened in one blow, as Auto Open Packs does, never had the first hit that settles its
/// contents, and opens to regular cards.
void Detour_Open(void *self, const MethodInfo *method)
{
    if (self && !At<bool>(self, g.packOpened) && !At<bool>(self, g.packDestroyed) && !At<bool>(self, g.packPreRolled) &&
        WantsInterloper(self))
    {
        std::string error;
        if (!Invoke(g.preRollMethod, self, nullptr, error))
            gcm::ReportFrameFailure(error);
    }
    g_originalOpen(self, method);
}

/// Turns an enemy foil the way a won roll does, and says whether it is one now. Bosses stay as they are:
/// the game has foil ones only when a beaten chapter is replayed.
bool MakeFoil(void *skillTree, void *monster)
{
    bool bosses = false;
    void *params[] = {monster, &bosses};
    std::string error;
    if (!Invoke(g.makeFoil, skillTree, params, error))
        gcm::ReportFrameFailure(error);
    return At<bool>(monster, g.monsterFoil);
}

typedef void (*FoilOnSpawn_t)(void *self, void *monster, const MethodInfo *method);
FoilOnSpawn_t g_originalFoilOnSpawn = nullptr;

/// The game's own roll goes first, so the counts it keeps for its next foil stay right.
void Detour_FoilOnSpawn(void *self, void *monster, const MethodInfo *method)
{
    g_originalFoilOnSpawn(self, monster, method);
    if (g_foilEnemies && self && monster)
        MakeFoil(self, monster);
}

typedef bool (*FoilOnTransform_t)(void *self, void *monster, const MethodInfo *method);
FoilOnTransform_t g_originalFoilOnTransform = nullptr;

/// An enemy that was foil before it changed form stays foil by itself, and the answer to that is no.
bool Detour_FoilOnTransform(void *self, void *monster, const MethodInfo *method)
{
    if (!self || !monster || At<bool>(monster, g.monsterFoil))
        return g_originalFoilOnTransform(self, monster, method);
    return g_originalFoilOnTransform(self, monster, method) || (g_foilEnemies && MakeFoil(self, monster));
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
        !Hook(g.cursorHeal, &Detour_CursorHeal, &g_originalCursorHeal, "CursorDamagePerSecond.HealHeroesInHits", error) ||
        !Hook(g.cursorTick, &Detour_CursorTick, &g_originalCursorTick, "CursorDamagePerSecond.ApplyTick", error) ||
        !Hook(g.affordableAutoBuy, &Detour_AffordableAutoBuy, &g_originalAffordableAutoBuy, "PackShopUI.HasAffordableAutoBuy", error) ||
        !Hook(g.affordableRoguelike, &Detour_AffordableRoguelike, &g_originalAffordableRoguelike,
              "PackShopUI.HasAffordableRoguelikeOffer", error) ||
        !Hook(g.buildPool, &Detour_BuildPool, &g_originalBuildPool, "BoosterPack.BuildPoolForWeightedPick", error) ||
        !Hook(g.pickCard, &Detour_PickCard, &g_originalPickCard, "BoosterPack.PickWeightedCardWithRareTilt", error) ||
        !Hook(g.rollFoil, &Detour_RollFoil, &g_originalRollFoil, "FoilManager.RollIsFoil", error) ||
        !Hook(g.spawnCard, &Detour_SpawnCard, &g_originalSpawnCard, "BoosterPack.SpawnCard", error) ||
        !Hook(g.preRoll, &Detour_PreRoll, &g_originalPreRoll, "BoosterPack.TryPreRollOpenContents", error) ||
        !Hook(g.open, &Detour_Open, &g_originalOpen, "BoosterPack.OpenAndDestroy", error) ||
        !Hook(g.foilOnSpawn, &Detour_FoilOnSpawn, &g_originalFoilOnSpawn, "SkillTreeManager.TryApplyFoilMonsterOnSpawn", error) ||
        !Hook(g.foilOnTransform, &Detour_FoilOnTransform, &g_originalFoilOnTransform,
              "SkillTreeManager.TryApplyFoilMonsterOnTransform", error) ||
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

extern "C" __declspec(dllexport) DWORD WINAPI CursorMultiplier(LPVOID call)
{
    return Answer(call, [](const CheatArgs &a)
                  {
                      g_cursorMultiplier = a.multiplier;
                      return SetFlag(g_cursor, a.enable != 0, "Cursor Damage/Healing Multiplier"); });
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

extern "C" __declspec(dllexport) DWORD WINAPI SetPackContents(LPVOID call)
{
    return Answer(call, [](const CheatArgs &a)
                  {
                      g_rarity = a.value;
                      g_buff = a.buff;
                      return SetFlag(g_contents, a.enable != 0, "Set Pack Contents"); });
}

extern "C" __declspec(dllexport) DWORD WINAPI FoilEnemies(LPVOID call)
{
    return Answer(call, [](const CheatArgs &a) { return SetFlag(g_foilEnemies, a.enable != 0, "Enemies Always Foil"); });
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
