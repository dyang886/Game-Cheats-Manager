// IL2CPP.cpp
// The payload injected into NIMRODS. Each export runs on a thread the trainer starts in the game and
// answers through SendResponse(): "OK", or the reason it refused.
//
// NIMRODS runs its gameplay on Unity's ECS: health, guns, abilities and stats are components on
// entities, updated by Burst-compiled systems, not fields on managed objects. So the cheats change
// that data the way the game's own managed code does - through Unity.Entities' EntityManager, from
// the main thread, between frames. Every cheat is a held value: the export records what was asked,
// and a hook on TimerManager.Update - a DontDestroyOnLoad singleton that runs every frame, in the
// ship and in a run - applies it.
//
// Field offsets, stat and currency indices and methods are all resolved by name from the game's
// metadata, so an update that moves them does not break anything here.
#pragma warning(disable : 4996)

#include <atomic>
#include <climits>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <mutex>
#include <string>
#include <vector>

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
// Unity.Entities value types, as the methods called directly below take them
// ================================================================================================

struct Entity
{
    int32_t index = 0;
    int32_t version = 0;

    bool operator==(const Entity &other) const { return index == other.index && version == other.version; }
    bool operator!=(const Entity &other) const { return !(*this == other); }
};

/// Unity.Physics.CollisionFilter: two bodies touch only when each one's CollidesWith shares a bit
/// with the other's BelongsTo.
struct CollisionFilter
{
    uint32_t belongsTo;
    uint32_t collidesWith;
    int32_t groupIndex;
};

struct TypeIndex
{
    int32_t value = 0;
};

struct ComponentType
{
    TypeIndex typeIndex;
    int32_t accessMode = 0; // AccessMode.ReadWrite
};

/// EntityManager's one field is the world's EntityDataAccess*. Its methods take `this` as a pointer.
struct EntityManager
{
    void *access = nullptr;
};

/// StatModifierECS: the buff StatManager.ApplyToEntity adds to an entity's stats.
struct StatModifier
{
    int32_t statIndex;
    int32_t logicType;
    float value;
};

using RawRW_t = void *(*)(EntityManager *self, Entity entity, TypeIndex type, const MethodInfo *method);
using BufferLength_t = int32_t (*)(EntityManager *self, Entity entity, TypeIndex type, const MethodInfo *method);
using Exists_t = bool (*)(EntityManager *self, Entity entity, const MethodInfo *method);
using HasRaw_t = bool (*)(EntityManager *self, Entity entity, TypeIndex type, const MethodInfo *method);
using IsEnabled_t = bool (*)(EntityManager *self, Entity entity, ComponentType type, const MethodInfo *method);
using SetEnabled_t = void (*)(EntityManager *self, Entity entity, ComponentType type, bool value, const MethodInfo *method);
using AddComponent_t = bool (*)(EntityManager *self, Entity entity, ComponentType type, const MethodInfo *method);

/// Instance fields of a static class are flagged this way; a struct's are not.
constexpr uint32_t kFieldStatic = 0x0010;

// ================================================================================================
// What the cheats read and write, resolved by name once
// ================================================================================================

/// The cheats that scale stats, in the order of their exports. Each multiplies the hero's stats
/// named here - the stats the Gun Stats screen lists - as one more Multiplier modifier.
enum Scale
{
    Damage,
    FireRate,
    BulletCount,
    BulletSize,
    CritChance,
    MoveSpeed,
    VisionRange,
    CollectionRange,
    XPGain,
    ScaleCount,
};

const std::vector<const char *> kScaledStats[ScaleCount] = {
    // Bullet Damage, Auxiliary Damage and melee: everything a hit deals is built from one of these.
    {"ProjectileDamage_INDEX", "AbilityDamage_INDEX", "MeleeDamage_INDEX"},
    {"GunFireRatePerSecond_INDEX"},
    {"GunProjectileFireCount_INDEX"},
    {"ProjectileSize_INDEX"},
    {"CritChance_INDEX"},
    {"CharacterMovementSpeed_INDEX"},
    {"VisionRange_INDEX"},
    {"CollectionRange_INDEX"},
    {"XPGainRate_INDEX"},
};

/// The currencies, in the order of their exports. Coins are what the game calls Creds.
enum Currency
{
    Coins,
    Nux,
    Adamantite,
    Firestone,
    CurrencyCount,
};

const char *kCurrencyIndices[CurrencyCount] = {
    "Currency_Creds_INDEX",
    "Currency_Nux_INDEX",
    "Currency_Adamantite_INDEX",
    "Currency_Firestone_INDEX",
};

struct Game
{
    // Unity.Entities
    FieldInfo *defaultWorld = nullptr;              // World.DefaultGameObjectInjectionWorld
    const MethodInfo *worldEntityManager = nullptr; // World.get_EntityManager()
    const MethodInfo *getTypeIndex = nullptr;       // TypeManager.GetTypeIndex(Type)
    const MethodInfo *rawRW = nullptr;              // EntityManager.GetComponentDataRawRW(Entity, TypeIndex)
    const MethodInfo *bufferRawRW = nullptr;        // EntityManager.GetBufferRawRW(Entity, TypeIndex)
    const MethodInfo *bufferLength = nullptr;       // EntityManager.GetBufferLength(Entity, TypeIndex)
    const MethodInfo *exists = nullptr;             // EntityManager.Exists(Entity)
    const MethodInfo *hasRaw = nullptr;             // EntityManager.HasComponentRaw(Entity, TypeIndex)
    const MethodInfo *isEnabled = nullptr;          // EntityManager.IsComponentEnabled(Entity, ComponentType)
    const MethodInfo *setEnabled = nullptr;         // EntityManager.SetComponentEnabled(Entity, ComponentType, bool)
    const MethodInfo *addComponent = nullptr;       // EntityManager.AddComponent(Entity, ComponentType)

    // The hero: PlayerManager.MainPlayerModel, a HeroModel holding its entity
    const MethodInfo *mainPlayerModel = nullptr;
    int heroEntity = 0;

    // Component types, and their fields as offsets into the unboxed struct
    Il2CppClass *healthType = nullptr, *invulnerableType = nullptr, *unitType = nullptr, *gunType = nullptr;
    Il2CppClass *abilityBufferType = nullptr, *abilityType = nullptr;
    int health = 0, maxHealth = 0;                              // HealthComponent
    int invulnerableSources = 0;                                // InvulnerableComponent.amountOfSources
    int unitGun = 0;                                            // UnitComponent.gunEntity
    int ammoLeft = 0, maxClipSize = 0, reloadInstantly = 0;     // GunComponent
    int abilityEntity = 0, abilityBufferStride = 0;             // AbilityBuffer, one per ability slot
    int chargeCount = 0, maxChargeCount = 0;                    // AbilityComponent

    // Stats
    const MethodInfo *applyStat = nullptr;  // StatManager.ApplyToEntity(StatModifierECS, EntityManager, Entity, bool)
    const MethodInfo *removeStat = nullptr; // StatManager.RemoveFromEntity(StatModifierECS, EntityManager, Entity)
    int multiplierLogic = 0;                // StatLogicType.Multiplier
    std::vector<int> scaledStats[ScaleCount];

    // Currencies
    const MethodInfo *currencyEntity = nullptr; // static CurrencyEntity.GetCurrencyEntity(int)
    const MethodInfo *getCount = nullptr;       // CurrencyEntity.GetCount()
    const MethodInfo *setCount = nullptr;       // CurrencyEntity.SetCount(long)
    const MethodInfo *fireUpdate = nullptr;     // CurrencyManager.FireCurrencyUpdateCallbacks(CurrencyEntity)
    int currencyIndex[CurrencyCount] = {};

    // A stored gun, started a run with
    void *equipBakedGun = nullptr;                // PlayerModelECS.EquipBakedGun(GunChassis, RunSaveData, int, List<float>, List<GunUpgradeSaveData>)
    void *deployConsole = nullptr;                // PlanetSelectionStationView.WhenInteract(PlayerModelECS): drops the carried gun, then deploys
    const MethodInfo *saveData = nullptr;         // static SaveData.get_Instance()
    int carriedGun = 0;                           // SaveData.currentRunSaveDataHolding: the gun carried on the ship
    const MethodInfo *droneRunSaveData = nullptr; // static DroneManager.GetDroneRunSaveData(): the drone platform's gun
    FieldInfo *runGun = nullptr;                  // RunSaveData.gunSaveData
    FieldInfo *gunPicks = nullptr;                // GunSaveData.gunUpgrades - the chassis is one of them
    FieldInfo *gunLevelUps = nullptr;             // GunSaveData.levelupTimestamps
    int gunLevel = 0;                             // GunSaveData.gunLevel
    const MethodInfo *gunChassis = nullptr;       // GunSaveData.get_GunChassis()
    const MethodInfo *clone = nullptr;            // System.Object.MemberwiseClone()

    /// A List<T> the copy builds: List<GunUpgradeSaveData> and List<float>.
    struct ListType
    {
        Il2CppClass *klass = nullptr;
        const MethodInfo *ctor = nullptr; // List()
        const MethodInfo *add = nullptr;  // Add(T)
        int items = 0, size = 0;          // _items, _size
    };
    ListType pickList, levelUpList;

    // Zones filled by standing in them. Capture crates - the Havoc fuel cell's among them - and drop
    // zone beacons count up to MapUnlockEntity.CaptureTime; upgrade shrine pillars to their own
    // captureTimeRequired.
    void *captureTime = nullptr;  // MapUnlockEntity.get_CaptureTime()
    void *pillarUpdate = nullptr; // UpgradeShrinePillar.Update()
    int pillarCompleted = 0, pillarEmerging = 0, pillarInside = 0, pillarProgress = 0;
    void *deltaTime = nullptr;    // static UnityEngine.Time.get_deltaTime()

    // Rerolls and banishes are hero stats the upgrade screen spends from: it takes one off the
    // stat's floatValue in the hero's StatValueECS buffer, which holds one entry per stat, by index.
    void *globalReroll = nullptr;          // UIGunUpgradeScreen.WhenGlobalReroll()
    void *banishConfirm = nullptr;         // UIGunUpgradeScreen.WhenBanishConfirm()
    int screenPlayer = 0;                  // UIGunUpgradeScreen._playerModel
    void *statTotal = nullptr;             // PlayerModelECS.GetStatTotalValue(int): the count shown and checked
    Il2CppClass *statValueType = nullptr;  // StatValueECS
    int statValueStride = 0, statIndexField = 0, statBase = 0; // its size, statIndex, floatValue
    const MethodInfo *refreshTotal = nullptr; // StatValueECS.RefreshTotalValue(): totalValue from the rest, capped
    int rerollStat = -1, banishStat = -1;  // StatEntity.RerollStartCount_INDEX, BanishStartCount_INDEX

    // No clip: the hero's own PhysicsCollider is its movement collider, the one SetFlyingState gives
    // the walking or the flying filter.
    Il2CppClass *physicsColliderType = nullptr; // Unity.Physics.PhysicsCollider: the collider blob's pointer
    const MethodInfo *getFilter = nullptr;      // Unity.Physics.Collider.GetCollisionFilter()
    const MethodInfo *setFilter = nullptr;      // Unity.Physics.Collider.SetCollisionFilter(CollisionFilter)
    Il2CppClass *physicsLayer = nullptr;
    FieldInfo *levelBoundary = nullptr;         // PhysicsLayer.LevelBoundary: the edge of the map
    const MethodInfo *setFlyingState = nullptr; // PlayerModelECS.SetFlyingState(bool): the game's filter, put back
    int isFlying = 0;                           // HeroModel._isFlying

    // The frame hook
    void *timerUpdate = nullptr; // TimerManager.Update()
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

    /// A field's offset into an object - for a reference type, as it sits on the heap.
    int offset(Il2CppClass *klass, const char *name)
    {
        FieldInfo *found = field(klass, name);
        return found ? static_cast<int>(API::il2cpp_field_get_offset(found)) : 0;
    }

    /// A field's offset into an unboxed struct, such as a component's data in its chunk. IL2CPP
    /// lays a value type's fields out as they sit once boxed, after the object header, so the
    /// lowest instance field's offset is where the unboxed value begins.
    int member(Il2CppClass *klass, const char *name)
    {
        FieldInfo *found = field(klass, name);
        return found ? static_cast<int>(API::il2cpp_field_get_offset(found)) - valueStart(klass) : 0;
    }

    /// A const int, such as StatEntity.ProjectileDamage_INDEX - the runtime reads a literal from
    /// its default value.
    int constant(Il2CppClass *klass, const char *name)
    {
        FieldInfo *found = field(klass, name);
        int32_t value = -1;
        if (found)
            API::il2cpp_field_static_get_value(found, &value);
        return value;
    }

    /// An overload told apart by its parameters' full type names.
    const MethodInfo *method(Il2CppClass *klass, const char *name, std::initializer_list<const char *> params)
    {
        if (!klass)
            return nullptr;

        void *iter = nullptr;
        while (const MethodInfo *candidate = API::il2cpp_class_get_methods(klass, &iter))
        {
            if (strcmp(API::il2cpp_method_get_name(candidate), name) != 0 ||
                API::il2cpp_method_get_param_count(candidate) != params.size())
                continue;

            bool matches = true;
            uint32_t index = 0;
            for (const char *wanted : params)
            {
                char *typeName = API::il2cpp_type_get_name(API::il2cpp_method_get_param(candidate, index++));
                matches = matches && typeName && strcmp(typeName, wanted) == 0;
                if (typeName)
                    API::il2cpp_free(typeName);
            }
            if (matches)
                return candidate;
        }

        miss(klass, name);
        return nullptr;
    }

    /// A method with a body: one called directly through its code pointer.
    const MethodInfo *code(Il2CppClass *klass, const char *name, std::initializer_list<const char *> params)
    {
        const MethodInfo *found = method(klass, name, params);
        if (found && !found->methodPointer)
        {
            miss(klass, name);
            return nullptr;
        }
        return found;
    }

    /// A method with no overload of the same parameter count, for one whose parameters - generic
    /// types - have no name worth matching on. withCode for one called directly through its code.
    const MethodInfo *only(Il2CppClass *klass, const char *name, uint32_t params, bool withCode = true)
    {
        if (!klass)
            return nullptr;
        void *iter = nullptr;
        while (const MethodInfo *candidate = API::il2cpp_class_get_methods(klass, &iter))
            if (strcmp(API::il2cpp_method_get_name(candidate), name) == 0 &&
                API::il2cpp_method_get_param_count(candidate) == params && (!withCode || candidate->methodPointer))
                return candidate;
        miss(klass, name);
        return nullptr;
    }

    /// The List<T> a field is declared as: its class, List() and Add(T), and its backing fields.
    /// Both methods go through the runtime, which finds their shared generic code itself.
    Game::ListType list(FieldInfo *declared)
    {
        Game::ListType found;
        if (!declared)
            return found;
        found.klass = API::il2cpp_class_from_type(API::il2cpp_field_get_type(declared));
        if (!found.klass)
        {
            miss(API::il2cpp_field_get_name(declared));
            return found;
        }
        found.ctor = only(found.klass, ".ctor", 0, false);
        found.add = only(found.klass, "Add", 1, false);
        found.items = offset(found.klass, "_items");
        found.size = offset(found.klass, "_size");
        return found;
    }

    const std::string &missing() const { return missing_; }

private:
    int valueStart(Il2CppClass *klass)
    {
        int lowest = INT_MAX;
        void *iter = nullptr;
        while (FieldInfo *f = API::il2cpp_class_get_fields(klass, &iter))
        {
            if (API::il2cpp_field_get_flags(f) & kFieldStatic)
                continue;
            const int at = static_cast<int>(API::il2cpp_field_get_offset(f));
            lowest = at < lowest ? at : lowest;
        }
        return lowest == INT_MAX ? 0 : lowest;
    }

    void miss(const char *name) { append(name); }
    void miss(Il2CppClass *klass, const char *member) { append(std::string(API::il2cpp_class_get_name(klass)) + "." + member); }
    void append(const std::string &name) { missing_ += missing_.empty() ? name : ", " + name; }

    std::string missing_;
};

bool Resolve(std::string &error)
{
    Resolver r;
    const char *entities = "Unity.Entities";
    const char *game = "Assembly-CSharp";
    const char *kEntity = "Unity.Entities.Entity";
    const char *kTypeIndex = "Unity.Entities.TypeIndex";
    const char *kComponentType = "Unity.Entities.ComponentType";

    Il2CppClass *world = r.type(entities, "Unity.Entities", "World");
    g.defaultWorld = r.field(world, "<DefaultGameObjectInjectionWorld>k__BackingField");
    g.worldEntityManager = r.method(world, "get_EntityManager", {});

    Il2CppClass *typeManager = r.type(entities, "Unity.Entities", "TypeManager");
    g.getTypeIndex = r.method(typeManager, "GetTypeIndex", {"System.Type"});

    Il2CppClass *entityManager = r.type(entities, "Unity.Entities", "EntityManager");
    g.rawRW = r.code(entityManager, "GetComponentDataRawRW", {kEntity, kTypeIndex});
    g.bufferRawRW = r.code(entityManager, "GetBufferRawRW", {kEntity, kTypeIndex});
    g.bufferLength = r.code(entityManager, "GetBufferLength", {kEntity, kTypeIndex});
    g.exists = r.code(entityManager, "Exists", {kEntity});
    g.hasRaw = r.code(entityManager, "HasComponentRaw", {kEntity, kTypeIndex});
    g.isEnabled = r.code(entityManager, "IsComponentEnabled", {kEntity, kComponentType});
    g.setEnabled = r.code(entityManager, "SetComponentEnabled", {kEntity, kComponentType, "System.Boolean"});
    g.addComponent = r.code(entityManager, "AddComponent", {kEntity, kComponentType});

    Il2CppClass *playerManager = r.type(game, "", "PlayerManager");
    g.mainPlayerModel = r.method(playerManager, "get_MainPlayerModel", {});
    Il2CppClass *heroModel = r.type(game, "", "HeroModel");
    g.heroEntity = r.offset(heroModel, "_entity");

    g.healthType = r.type(game, "", "HealthComponent");
    g.health = r.member(g.healthType, "health");
    g.maxHealth = r.member(g.healthType, "maxHealth");

    g.invulnerableType = r.type(game, "", "InvulnerableComponent");
    g.invulnerableSources = r.member(g.invulnerableType, "amountOfSources");

    g.unitType = r.type(game, "", "UnitComponent");
    g.unitGun = r.member(g.unitType, "gunEntity");

    g.gunType = r.type(game, "", "GunComponent");
    g.ammoLeft = r.member(g.gunType, "ammoLeft");
    g.maxClipSize = r.member(g.gunType, "maxClipSize");
    g.reloadInstantly = r.member(g.gunType, "reloadCompletesInstantly");

    g.abilityBufferType = r.type(game, "", "AbilityBuffer");
    g.abilityEntity = r.member(g.abilityBufferType, "abilityEntity");
    g.abilityBufferStride = g.abilityBufferType ? API::il2cpp_class_value_size(g.abilityBufferType, nullptr) : 0;

    g.abilityType = r.type(game, "", "AbilityComponent");
    g.chargeCount = r.member(g.abilityType, "chargeCount");
    g.maxChargeCount = r.member(g.abilityType, "maxChargeCount");

    Il2CppClass *statManager = r.type(game, "", "StatManager");
    g.applyStat = r.method(statManager, "ApplyToEntity", {"StatModifierECS", "Unity.Entities.EntityManager", kEntity, "System.Boolean"});
    g.removeStat = r.method(statManager, "RemoveFromEntity", {"StatModifierECS", "Unity.Entities.EntityManager", kEntity});
    g.multiplierLogic = r.constant(r.type(game, "", "StatLogicType"), "Multiplier");

    Il2CppClass *statEntity = r.type(game, "", "StatEntity");
    const int statCount = r.constant(statEntity, "COUNT");
    for (int scale = 0; scale < ScaleCount; ++scale)
    {
        g.scaledStats[scale].clear();
        for (const char *name : kScaledStats[scale])
            g.scaledStats[scale].push_back(r.constant(statEntity, name));
    }

    Il2CppClass *currencyEntity = r.type(game, "", "CurrencyEntity");
    g.currencyEntity = r.method(currencyEntity, "GetCurrencyEntity", {"System.Int32"});
    g.getCount = r.method(currencyEntity, "GetCount", {});
    g.setCount = r.method(currencyEntity, "SetCount", {"System.Int64"});
    const int currencyCount = r.constant(currencyEntity, "COUNT");
    for (int currency = 0; currency < CurrencyCount; ++currency)
        g.currencyIndex[currency] = r.constant(currencyEntity, kCurrencyIndices[currency]);
    g.fireUpdate = r.method(r.type(game, "", "CurrencyManager"), "FireCurrencyUpdateCallbacks", {"CurrencyEntity"});

    const MethodInfo *equipBakedGun = r.only(r.type(game, "", "PlayerModelECS"), "EquipBakedGun", 5);
    g.equipBakedGun = equipBakedGun ? reinterpret_cast<void *>(equipBakedGun->methodPointer) : nullptr;
    const MethodInfo *deployConsole = r.code(r.type(game, "", "PlanetSelectionStationView"), "WhenInteract", {"PlayerModelECS"});
    g.deployConsole = deployConsole ? reinterpret_cast<void *>(deployConsole->methodPointer) : nullptr;
    Il2CppClass *saveData = r.type(game, "", "SaveData");
    g.saveData = r.method(saveData, "get_Instance", {});
    g.carriedGun = r.offset(saveData, "currentRunSaveDataHolding");
    g.droneRunSaveData = r.method(r.type(game, "", "DroneManager"), "GetDroneRunSaveData", {});
    g.runGun = r.field(r.type(game, "", "RunSaveData"), "gunSaveData");
    Il2CppClass *gunSaveData = r.type(game, "", "GunSaveData");
    g.gunPicks = r.field(gunSaveData, "gunUpgrades");
    g.gunLevelUps = r.field(gunSaveData, "levelupTimestamps");
    g.gunLevel = r.offset(gunSaveData, "gunLevel");
    g.gunChassis = r.method(gunSaveData, "get_GunChassis", {});
    g.clone = r.method(r.type("mscorlib", "System", "Object"), "MemberwiseClone", {});
    g.pickList = r.list(g.gunPicks);
    g.levelUpList = r.list(g.gunLevelUps);

    const MethodInfo *captureTime = r.code(r.type(game, "", "MapUnlockEntity"), "get_CaptureTime", {});
    g.captureTime = captureTime ? reinterpret_cast<void *>(captureTime->methodPointer) : nullptr;
    Il2CppClass *pillar = r.type(game, "", "UpgradeShrinePillar");
    const MethodInfo *pillarUpdate = r.code(pillar, "Update", {});
    g.pillarUpdate = pillarUpdate ? reinterpret_cast<void *>(pillarUpdate->methodPointer) : nullptr;
    g.pillarCompleted = r.offset(pillar, "_completed");
    g.pillarEmerging = r.offset(pillar, "_emerging");
    g.pillarInside = r.offset(pillar, "_playerInside");
    g.pillarProgress = r.offset(pillar, "_captureProgress");
    const MethodInfo *deltaTime = r.code(r.type("UnityEngine.CoreModule", "UnityEngine", "Time"), "get_deltaTime", {});
    g.deltaTime = deltaTime ? reinterpret_cast<void *>(deltaTime->methodPointer) : nullptr;

    Il2CppClass *upgradeScreen = r.type(game, "", "UIGunUpgradeScreen");
    const MethodInfo *globalReroll = r.code(upgradeScreen, "WhenGlobalReroll", {});
    g.globalReroll = globalReroll ? reinterpret_cast<void *>(globalReroll->methodPointer) : nullptr;
    const MethodInfo *banishConfirm = r.code(upgradeScreen, "WhenBanishConfirm", {});
    g.banishConfirm = banishConfirm ? reinterpret_cast<void *>(banishConfirm->methodPointer) : nullptr;
    g.screenPlayer = r.offset(upgradeScreen, "_playerModel");
    const MethodInfo *statTotal = r.code(r.type(game, "", "PlayerModelECS"), "GetStatTotalValue", {"System.Int32"});
    g.statTotal = statTotal ? reinterpret_cast<void *>(statTotal->methodPointer) : nullptr;
    g.statValueType = r.type(game, "", "StatValueECS");
    g.statValueStride = g.statValueType ? API::il2cpp_class_value_size(g.statValueType, nullptr) : 0;
    g.statIndexField = r.member(g.statValueType, "statIndex");
    g.statBase = r.member(g.statValueType, "floatValue");
    g.refreshTotal = r.code(g.statValueType, "RefreshTotalValue", {});
    g.rerollStat = r.constant(statEntity, "RerollStartCount_INDEX");
    g.banishStat = r.constant(statEntity, "BanishStartCount_INDEX");

    const char *physics = "Unity.Physics";
    g.physicsColliderType = r.type(physics, "Unity.Physics", "PhysicsCollider");
    Il2CppClass *collider = r.type(physics, "Unity.Physics", "Collider");
    g.getFilter = r.code(collider, "GetCollisionFilter", {});
    g.setFilter = r.code(collider, "SetCollisionFilter", {"Unity.Physics.CollisionFilter"});
    g.physicsLayer = r.type(game, "", "PhysicsLayer");
    g.levelBoundary = r.field(g.physicsLayer, "LevelBoundary");
    g.setFlyingState = r.method(r.type(game, "", "PlayerModelECS"), "SetFlyingState", {"System.Boolean"});
    g.isFlying = r.offset(heroModel, "_isFlying");

    const MethodInfo *timerUpdate = r.code(r.type(game, "", "TimerManager"), "Update", {});
    g.timerUpdate = timerUpdate ? reinterpret_cast<void *>(timerUpdate->methodPointer) : nullptr;

    if (!r.missing().empty())
    {
        error = "Not found in this version of the game: " + r.missing();
        return false;
    }

    // A literal read wrong would scale or set the wrong thing, so the indices are checked against
    // the counts they index.
    for (int scale = 0; scale < ScaleCount; ++scale)
        for (int stat : g.scaledStats[scale])
            if (stat < 0 || stat >= statCount)
            {
                error = "Unexpected stat index in this version of the game: " + std::to_string(stat);
                return false;
            }
    for (int stat : {g.rerollStat, g.banishStat})
        if (stat < 0 || stat >= statCount)
        {
            error = "Unexpected stat index in this version of the game: " + std::to_string(stat);
            return false;
        }
    for (int index : g.currencyIndex)
        if (index < 0 || index >= currencyCount)
        {
            error = "Unexpected currency index in this version of the game: " + std::to_string(index);
            return false;
        }
    if (g.abilityBufferStride <= 0)
    {
        error = "Unexpected AbilityBuffer size in this version of the game.";
        return false;
    }
    if (g.statValueStride <= 0)
    {
        error = "Unexpected StatValueECS size in this version of the game.";
        return false;
    }
    return true;
}

// ================================================================================================
// Reaching into the game
// ================================================================================================

template <class T>
T &At(void *object, int offset)
{
    return *reinterpret_cast<T *>(static_cast<char *>(object) + offset);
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

/// The same, for a method returning a value type, which the runtime hands back boxed.
template <class T>
bool InvokeValue(const MethodInfo *method, void *self, void **params, T &out, std::string &error)
{
    Il2CppObject *boxed = nullptr;
    if (!Invoke(method, self, params, error, &boxed))
        return false;
    if (!boxed)
    {
        error = std::string(API::il2cpp_method_get_name(method)) + " returned nothing.";
        return false;
    }
    out = *static_cast<T *>(API::il2cpp_object_unbox(boxed));
    return true;
}

/// A failure inside a frame has no caller to answer, so it goes to the debug console, once per
/// distinct message rather than once per frame.
void Log(const std::string &error)
{
    static std::string last;
    if (error != last)
        std::cout << "[!] " << error << "\n";
    last = error;
}

/// The default world's EntityManager, fetched again only when the world changes.
bool Entities(EntityManager &out)
{
    static void *world = nullptr;
    static EntityManager manager;

    void *current = nullptr;
    API::il2cpp_field_static_get_value(g.defaultWorld, &current);
    if (!current)
        return false;

    if (current != world)
    {
        std::string error;
        EntityManager fetched;
        if (!InvokeValue(g.worldEntityManager, current, nullptr, fetched, error))
        {
            Log(error);
            return false;
        }
        world = current;
        manager = fetched;
    }

    out = manager;
    return out.access != nullptr;
}

struct Types
{
    TypeIndex health, invulnerable, unit, gun, abilityBuffer, ability, statValues, physicsCollider;
};

Types t;

TypeIndex TypeIndexOf(Il2CppClass *klass, bool &ok)
{
    void *params[] = {API::il2cpp_type_get_object(API::il2cpp_class_get_type(klass))};
    TypeIndex index;
    std::string error;
    if (!InvokeValue(g.getTypeIndex, nullptr, params, index, error))
    {
        Log(error);
        ok = false;
    }
    return index;
}

/// The component type indices, from the TypeManager the world was built with. Asked once, on the
/// main thread, the first time there is a world.
bool ResolveTypes()
{
    static bool resolved = false;
    if (resolved)
        return true;

    bool ok = true;
    t.health = TypeIndexOf(g.healthType, ok);
    t.invulnerable = TypeIndexOf(g.invulnerableType, ok);
    t.unit = TypeIndexOf(g.unitType, ok);
    t.gun = TypeIndexOf(g.gunType, ok);
    t.abilityBuffer = TypeIndexOf(g.abilityBufferType, ok);
    t.ability = TypeIndexOf(g.abilityType, ok);
    t.statValues = TypeIndexOf(g.statValueType, ok);
    t.physicsCollider = TypeIndexOf(g.physicsColliderType, ok);
    resolved = ok;
    return ok;
}

// EntityManager, called directly. Its methods throw on an entity without the component asked for,
// so every access checks first.

bool Exists(EntityManager &em, Entity entity)
{
    return (entity.index != 0 || entity.version != 0) &&
           reinterpret_cast<Exists_t>(g.exists->methodPointer)(&em, entity, g.exists);
}

bool Has(EntityManager &em, Entity entity, TypeIndex type)
{
    return reinterpret_cast<HasRaw_t>(g.hasRaw->methodPointer)(&em, entity, type, g.hasRaw);
}

/// A component's data in its chunk, or null when the entity is gone or has none.
char *Component(EntityManager &em, Entity entity, TypeIndex type)
{
    if (!Exists(em, entity) || !Has(em, entity, type))
        return nullptr;
    return static_cast<char *>(reinterpret_cast<RawRW_t>(g.rawRW->methodPointer)(&em, entity, type, g.rawRW));
}

char *Buffer(EntityManager &em, Entity entity, TypeIndex type, int &length)
{
    length = 0;
    if (!Exists(em, entity) || !Has(em, entity, type))
        return nullptr;
    length = reinterpret_cast<BufferLength_t>(g.bufferLength->methodPointer)(&em, entity, type, g.bufferLength);
    return static_cast<char *>(reinterpret_cast<RawRW_t>(g.bufferRawRW->methodPointer)(&em, entity, type, g.bufferRawRW));
}

bool IsEnabled(EntityManager &em, Entity entity, TypeIndex type)
{
    return reinterpret_cast<IsEnabled_t>(g.isEnabled->methodPointer)(&em, entity, ComponentType{type}, g.isEnabled);
}

void SetEnabled(EntityManager &em, Entity entity, TypeIndex type, bool value)
{
    reinterpret_cast<SetEnabled_t>(g.setEnabled->methodPointer)(&em, entity, ComponentType{type}, value, g.setEnabled);
}

/// The local player's PlayerModelECS, or null in the menus.
Il2CppObject *MainPlayer()
{
    Il2CppObject *model = nullptr;
    std::string error;
    return Invoke(g.mainPlayerModel, nullptr, nullptr, error, &model) ? model : nullptr;
}

/// A player's hero entity, or Entity.Null when there is none.
Entity HeroOf(EntityManager &em, Il2CppObject *model)
{
    if (!model)
        return {};
    const Entity hero = At<Entity>(model, g.heroEntity);
    return Exists(em, hero) ? hero : Entity{};
}

/// The local hero's entity, or Entity.Null in the menus.
Entity Hero(EntityManager &em)
{
    return HeroOf(em, MainPlayer());
}

// ================================================================================================
// What the trainer asked for. Written by the export threads, read by the game's main thread.
// ================================================================================================

struct Hold
{
    std::atomic<bool> on{false};
    std::atomic<int> i{0};
    std::atomic<float> f{1.0f};
};

Hold g_god, g_health, g_ammo, g_abilities, g_storedGun, g_capture, g_rerolls, g_banishes, g_noclip;
Hold g_currency[CurrencyCount];
Hold g_scale[ScaleCount];

// ================================================================================================
// Held values, applied every frame
// ================================================================================================

/// The hero God Mode keeps a source of invulnerability on, so it can be taken off again.
Entity g_invulnerableHero;

/// Takes God Mode's source back off. The component goes off with the last source, as it does once
/// the game's own invulnerability runs out.
void ReleaseInvulnerable(EntityManager &em)
{
    const Entity hero = g_invulnerableHero;
    g_invulnerableHero = {};
    char *invulnerable = Component(em, hero, t.invulnerable);
    if (!invulnerable)
        return;

    int &sources = At<int>(invulnerable, g.invulnerableSources);
    if (sources > 0)
        --sources;
    if (sources == 0 && IsEnabled(em, hero, t.invulnerable))
        SetEnabled(em, hero, t.invulnerable, false);
}

/// InvulnerableComponent is the game's own invulnerability - what a dodge or a hit's grace period
/// grants. InvulnerableSystem stops damage reaching a unit while it is on, before shields or health
/// see it; enemies do not look at it, so they keep attacking. One source is held on the hero, and
/// its health is kept full as well for anything that skips the damage pipeline.
void HoldGodMode(EntityManager &em, Entity hero)
{
    if (!g_god.on || !Exists(em, hero))
    {
        ReleaseInvulnerable(em);
        return;
    }

    if (hero != g_invulnerableHero)
    {
        ReleaseInvulnerable(em);
        if (!Has(em, hero, t.invulnerable))
            reinterpret_cast<AddComponent_t>(g.addComponent->methodPointer)(&em, hero, ComponentType{t.invulnerable}, g.addComponent);
        g_invulnerableHero = hero;
    }

    if (char *invulnerable = Component(em, hero, t.invulnerable))
    {
        int &sources = At<int>(invulnerable, g.invulnerableSources);
        if (sources < 1)
            sources = 1;
        if (!IsEnabled(em, hero, t.invulnerable))
            SetEnabled(em, hero, t.invulnerable, true);
    }

    if (g_health.on)
        return; // Set Health decides the number
    if (char *health = Component(em, hero, t.health))
        if (At<float>(health, g.health) < At<float>(health, g.maxHealth))
            At<float>(health, g.health) = At<float>(health, g.maxHealth);
}

/// Health held at the value, no higher than the hero's maximum.
void HoldHealth(EntityManager &em, Entity hero)
{
    if (!g_health.on)
        return;
    char *health = Component(em, hero, t.health);
    if (!health)
        return;

    const float max = At<float>(health, g.maxHealth);
    const float value = static_cast<float>(g_health.i);
    At<float>(health, g.health) = value < max ? value : max;
}

/// The gun Infinite Ammo last held, with its own reloadCompletesInstantly to put back.
Entity g_ammoGun;
bool g_ammoGunReloadedInstantly = false;

void ReleaseAmmoGun(EntityManager &em)
{
    if (char *gun = Component(em, g_ammoGun, t.gun))
        At<bool>(gun, g.reloadInstantly) = g_ammoGunReloadedInstantly;
    g_ammoGun = {};
}

/// The hero's gun keeps a full magazine. Several shots can leave in one frame, so a magazine can
/// still empty between two refills; reloadCompletesInstantly - the gun's own flag for an upgrade
/// that does this - makes that reload take no time.
void HoldAmmo(EntityManager &em, Entity hero)
{
    char *unit = g_ammo.on ? Component(em, hero, t.unit) : nullptr;
    if (!unit)
    {
        ReleaseAmmoGun(em);
        return;
    }

    const Entity gunEntity = At<Entity>(unit, g.unitGun);
    if (gunEntity != g_ammoGun)
    {
        ReleaseAmmoGun(em);
        if (char *gun = Component(em, gunEntity, t.gun))
        {
            g_ammoGun = gunEntity;
            g_ammoGunReloadedInstantly = At<bool>(gun, g.reloadInstantly);
        }
    }

    char *gun = Component(em, g_ammoGun, t.gun);
    if (!gun)
        return;
    const int clip = At<int>(gun, g.maxClipSize);
    if (clip > 0)
        At<int>(gun, g.ammoLeft) = clip;
    At<bool>(gun, g.reloadInstantly) = true;
}

/// Every ability slot on the hero stays at its full number of charges - the character ability and
/// the underbarrel alike.
void HoldAbilities(EntityManager &em, Entity hero)
{
    if (!g_abilities.on)
        return;

    int slots = 0;
    char *buffer = Buffer(em, hero, t.abilityBuffer, slots);
    for (int i = 0; buffer && i < slots; ++i)
    {
        const Entity abilityEntity = At<Entity>(buffer + i * g.abilityBufferStride, g.abilityEntity);
        char *ability = Component(em, abilityEntity, t.ability);
        if (!ability)
            continue;

        const float full = static_cast<float>(At<int>(ability, g.maxChargeCount));
        if (At<float>(ability, g.chargeCount) < full)
            At<float>(ability, g.chargeCount) = full;
    }
}

/// What a multiplier cheat has added to which hero, so it can be taken off again.
struct Applied
{
    bool on = false;
    Entity hero;
    float factor = 1.0f;
};

Applied g_applied[ScaleCount];

bool ChangeStats(const MethodInfo *method, int scale, float factor, EntityManager &em, Entity hero)
{
    for (int stat : g.scaledStats[scale])
    {
        StatModifier modifier{stat, g.multiplierLogic, factor};
        bool isStartingValue = false;
        void *params[] = {&modifier, &em, &hero, &isStartingValue};
        std::string error;
        if (!Invoke(method, nullptr, params, error))
        {
            Log(error);
            return false;
        }
    }
    return true;
}

/// A multiplier is one more Multiplier modifier on each of its stats, added and removed through
/// StatManager the way the game's own buffs are, so every stat refresh after it - a level-up, a new
/// gun part - keeps it, and the Gun Stats screen shows it. The modifier goes on the hero; a gun's
/// totals combine the hero's with its own, so it reaches the gun in hand as well. Removing it divides
/// it back out, and a changed factor is a remove and an add.
void HoldScale(int scale, EntityManager &em, Entity hero)
{
    Applied &applied = g_applied[scale];
    const bool wanted = g_scale[scale].on && Exists(em, hero);
    const float factor = g_scale[scale].f;

    if (applied.on && (!wanted || applied.hero != hero || applied.factor != factor))
    {
        if (Exists(em, applied.hero))
            ChangeStats(g.removeStat, scale, applied.factor, em, applied.hero);
        applied = {};
    }

    if (wanted && !applied.on && factor > 0.0f && ChangeStats(g.applyStat, scale, factor, em, hero))
        applied = {true, hero, factor};
}

/// A currency's CurrencyEntity, which keeps its count in the save. SetCount writes it there;
/// FireCurrencyUpdateCallbacks is what redraws the counters, as Add and Spend call it.
void HoldCurrency(int currency)
{
    Hold &hold = g_currency[currency];
    if (!hold.on)
        return;

    static Il2CppObject *entities[CurrencyCount] = {};
    std::string error;
    if (!entities[currency])
    {
        int32_t index = g.currencyIndex[currency];
        void *params[] = {&index};
        if (!Invoke(g.currencyEntity, nullptr, params, error, &entities[currency]) || !entities[currency])
        {
            Log(error);
            return;
        }
    }

    int64_t count = 0;
    if (!InvokeValue(g.getCount, entities[currency], nullptr, count, error))
    {
        Log(error);
        return;
    }

    int64_t value = hold.i;
    if (count == value)
        return;

    void *setParams[] = {&value};
    void *fireParams[] = {entities[currency]};
    if (!Invoke(g.setCount, entities[currency], setParams, error) || !Invoke(g.fireUpdate, nullptr, fireParams, error))
        Log(error);
}

typedef CollisionFilter (*GetFilter_t)(void *collider, const MethodInfo *method);
typedef void (*SetFilter_t)(void *collider, CollisionFilter filter, const MethodInfo *method);

/// Whether the hero's movement filter may still be the trainer's, to be put back.
bool g_noclipApplied = false;

/// PhysicsLayer's bits are static readonly, so they read zero until the class has initialised.
uint32_t LevelBoundary()
{
    uint32_t bits = 0;
    API::il2cpp_field_static_get_value(g.levelBoundary, &bits);
    if (!bits)
    {
        API::il2cpp_runtime_class_init(g.physicsLayer);
        API::il2cpp_field_static_get_value(g.levelBoundary, &bits);
    }
    return bits;
}

/// No Clip keeps the hero's movement collider touching nothing but the edge of the map. A pair of
/// bodies collides only when each one's filter takes the other in, so masking the hero's own
/// CollidesWith lets it through every terrain collider - walls, trenches, mushrooms - and every
/// enemy body, flying or not; hitboxes, pickups and zones have colliders of their own. The game
/// sets the filter again when the hero takes off or lands, so it is checked every frame; turned
/// off, SetFlyingState puts back the one the game wants.
void HoldNoclip(EntityManager &em, Il2CppObject *player, Entity hero)
{
    if (g_noclip.on)
    {
        char *component = Component(em, hero, t.physicsCollider);
        void *collider = component ? At<void *>(component, 0) : nullptr;
        const uint32_t boundary = LevelBoundary();
        if (!collider || !boundary)
            return;

        CollisionFilter filter = reinterpret_cast<GetFilter_t>(g.getFilter->methodPointer)(collider, g.getFilter);
        if (filter.collidesWith != (filter.collidesWith & boundary))
        {
            filter.collidesWith &= boundary;
            reinterpret_cast<SetFilter_t>(g.setFilter->methodPointer)(collider, filter, g.setFilter);
        }
        g_noclipApplied = true;
        return;
    }

    // Put back on whichever hero there is next: a hero spawned in the meantime may share the
    // collider the filter was changed on.
    if (g_noclipApplied && player && hero != Entity{})
    {
        bool flying = At<bool>(player, g.isFlying);
        void *params[] = {&flying};
        std::string error;
        if (Invoke(g.setFlyingState, player, params, error))
            g_noclipApplied = false;
        else
            Log(error);
    }
}

bool AnythingToDo()
{
    if (g_god.on || g_health.on || g_ammo.on || g_abilities.on || g_invulnerableHero != Entity{} || g_ammoGun != Entity{})
        return true;
    if (g_noclip.on || g_noclipApplied)
        return true;
    for (int scale = 0; scale < ScaleCount; ++scale)
        if (g_scale[scale].on || g_applied[scale].on)
            return true;
    return false;
}

void Tick()
{
    // A currency is no part of the ECS world, and the counters are only worth reading now and then.
    static ULONGLONG lastCurrency = 0;
    const ULONGLONG now = GetTickCount64();
    if (now - lastCurrency >= 250)
    {
        lastCurrency = now;
        for (int currency = 0; currency < CurrencyCount; ++currency)
            HoldCurrency(currency);
    }

    if (!AnythingToDo())
        return;

    EntityManager em;
    if (!Entities(em) || !ResolveTypes())
        return;

    Il2CppObject *player = MainPlayer();
    const Entity hero = HeroOf(em, player);
    HoldNoclip(em, player, hero);
    HoldHealth(em, hero);
    HoldGodMode(em, hero);
    HoldAmmo(em, hero);
    HoldAbilities(em, hero);
    for (int scale = 0; scale < ScaleCount; ++scale)
        HoldScale(scale, em, hero);
}

// ================================================================================================
// Starting a run with a stored gun
// ================================================================================================

int Length(Il2CppArray *array)
{
    return array ? static_cast<int>(array->max_length) : 0;
}

template <class T>
T *Items(Il2CppArray *array)
{
    return reinterpret_cast<T *>(reinterpret_cast<char *>(array) + sizeof(Il2CppArray));
}

Il2CppObject *Field(Il2CppObject *object, FieldInfo *field)
{
    return object ? At<Il2CppObject *>(object, static_cast<int>(API::il2cpp_field_get_offset(field))) : nullptr;
}

/// Points a reference field at value through the runtime, which records the store for the
/// incremental GC. il2cpp_field_set_value takes the object itself for a reference field - it stores
/// the pointer it is given, unlike il2cpp_field_get_value, which writes through it - so passing
/// &value would leave the field pointing at this stack frame.
void SetField(Il2CppObject *object, FieldInfo *field, Il2CppObject *value)
{
    API::il2cpp_field_set_value(object, field, value);
}

/// A shallow copy, as Object.MemberwiseClone makes one.
Il2CppObject *Clone(Il2CppObject *object, std::string &error)
{
    Il2CppObject *copy = nullptr;
    return Invoke(g.clone, object, nullptr, error, &copy) ? copy : nullptr;
}

/// A new, empty List<T> of the given type.
Il2CppObject *NewList(const Game::ListType &type, std::string &error)
{
    Il2CppObject *list = API::il2cpp_object_new(type.klass);
    return list && Invoke(type.ctor, list, nullptr, error) ? list : nullptr;
}

/// A new List<GunUpgradeSaveData> holding a copy of every pick in source, so the run can mark or
/// add to its own picks without touching the stored gun's.
Il2CppObject *CopyPicks(Il2CppObject *source, std::string &error)
{
    Il2CppObject *list = NewList(g.pickList, error);
    if (!list || !source)
        return list;

    Il2CppArray *items = At<Il2CppArray *>(source, g.pickList.items);
    const int size = At<int>(source, g.pickList.size);
    for (int i = 0; i < size && i < Length(items); ++i)
    {
        Il2CppObject *pick = Items<Il2CppObject *>(items)[i];
        if (!pick)
            continue;
        Il2CppObject *copy = Clone(pick, error);
        void *params[] = {copy};
        if (!copy || !Invoke(g.pickList.add, list, params, error))
            return nullptr;
    }
    return list;
}

/// A new List<float> with source's values.
Il2CppObject *CopyLevelUps(Il2CppObject *source, std::string &error)
{
    Il2CppObject *list = NewList(g.levelUpList, error);
    if (!list || !source)
        return list;

    Il2CppArray *items = At<Il2CppArray *>(source, g.levelUpList.items);
    const int size = At<int>(source, g.levelUpList.size);
    for (int i = 0; i < size && i < Length(items); ++i)
    {
        void *params[] = {&Items<float>(items)[i]};
        if (!Invoke(g.levelUpList.add, list, params, error))
            return nullptr;
    }
    return list;
}

/// The gun carried up to the deploy console, held so the collector keeps it. The console drops the
/// carried gun onto the homeship floor before the deploy flow begins - clearing the save's record of
/// it - so it is taken note of first; by the time the run equips its gun, the save has none.
uintptr_t g_deployGun = 0;

/// On the main thread, each time the console is used: a later visit replaces an earlier one, so
/// backing out, picking up another gun and returning changes the gun.
void RememberDeployGun()
{
    std::string error;
    Il2CppObject *save = nullptr;
    Il2CppObject *carried = nullptr;
    if (Invoke(g.saveData, nullptr, nullptr, error, &save) && save)
        carried = At<Il2CppObject *>(save, g.carriedGun);

    if (g_deployGun)
        API::il2cpp_gchandle_free(g_deployGun);
    g_deployGun = carried ? API::il2cpp_gchandle_new(carried, false) : 0;
}

typedef void (*Interact_t)(void *self, void *playerModel, const MethodInfo *method);
Interact_t g_originalDeployConsole = nullptr;

void Detour_DeployConsole(void *self, void *playerModel, const MethodInfo *method)
{
    try
    {
        RememberDeployGun();
    }
    catch (...)
    {
        Log("Could not note the gun carried to the deploy console.");
    }
    g_originalDeployConsole(self, playerModel, method);
}

/// The gun to start with: the one carried up to the deploy console, or else the one on the drone
/// platform. Null when neither holds a gun.
Il2CppObject *StoredGun(std::string &error)
{
    Il2CppObject *carried = g_deployGun ? API::il2cpp_gchandle_get_target(g_deployGun) : nullptr;
    if (Field(carried, g.runGun))
        return carried;

    Il2CppObject *drone = nullptr;
    if (Invoke(g.droneRunSaveData, nullptr, nullptr, error, &drone) && Field(drone, g.runGun))
        return drone;
    return nullptr;
}

/// What EquipBakedGun gets in place of a fresh gun.
struct StartingGun
{
    Il2CppObject *chassis = nullptr;
    int32_t level = 0;
    Il2CppObject *levelUps = nullptr;
    Il2CppObject *picks = nullptr;
};

/// Gives the new run a copy of the stored gun, the way PlayerModelECS.EquipGunFromSave equips a
/// saved one: the run's own GunSaveData becomes a clone of the stored gun's - its own lists, every
/// pick cloned, the chassis among them - and its picks list is the one EquipBakedGun builds from,
/// so the gun the run ends with is that build plus whatever the run adds. The stored gun is only
/// read: it stays on the rack, the floor or the drone platform, and the drone keeps its own.
bool PrepareStartingGun(Il2CppObject *runSaveData, StartingGun &out, std::string &error)
{
    Il2CppObject *stored = StoredGun(error);
    Il2CppObject *storedGun = Field(stored, g.runGun);
    if (!storedGun)
    {
        if (error.empty())
            error = "No gun is carried and the drone platform is empty; the run starts with a new gun.";
        return false;
    }

    // Everything is built before anything is changed, so a failure leaves the run as it was.
    Il2CppObject *gun = Clone(storedGun, error);
    Il2CppObject *picks = gun ? CopyPicks(Field(storedGun, g.gunPicks), error) : nullptr;
    Il2CppObject *levelUps = picks ? CopyLevelUps(Field(storedGun, g.gunLevelUps), error) : nullptr;
    Il2CppObject *passedLevelUps = levelUps ? CopyLevelUps(levelUps, error) : nullptr;
    if (!passedLevelUps)
        return false;

    SetField(gun, g.gunPicks, picks);
    SetField(gun, g.gunLevelUps, levelUps);

    Il2CppObject *chassis = nullptr;
    if (!Invoke(g.gunChassis, gun, nullptr, error, &chassis) || !chassis)
    {
        if (error.empty())
            error = "The stored gun has no chassis.";
        return false;
    }

    SetField(runSaveData, g.runGun, gun);
    out = {chassis, At<int32_t>(gun, g.gunLevel), passedLevelUps, picks};
    return true;
}

typedef void (*EquipBakedGun_t)(void *self, void *chassis, void *runSaveData, int32_t gunLevel,
                                void *levelupTimestamps, void *savedPicks, const MethodInfo *method);
EquipBakedGun_t g_originalEquipBakedGun = nullptr;

/// GameManager.StartGameSession equips the run's gun here, right after it creates the run's save:
/// the chassis picked at launch, at level 0, with no picks. With Start Run With Stored Gun on, the
/// stored build goes in instead, at its own level - OnBakedGunEquipped makes that the player's level
/// too, as the build was earned at it. Should the copy fail, the run starts as it would have.
void Detour_EquipBakedGun(void *self, void *chassis, void *runSaveData, int32_t gunLevel, void *levelupTimestamps,
                          void *savedPicks, const MethodInfo *method)
{
    if (g_storedGun.on && runSaveData)
    {
        StartingGun start;
        std::string error;
        bool prepared = false;
        try
        {
            prepared = PrepareStartingGun(static_cast<Il2CppObject *>(runSaveData), start, error);
        }
        catch (...)
        {
            error = "Copying the stored gun failed.";
        }

        if (prepared)
        {
            g_originalEquipBakedGun(self, start.chassis, runSaveData, start.level, start.levelUps, start.picks, method);
            return;
        }
        Log(error);
    }
    g_originalEquipBakedGun(self, chassis, runSaveData, gunLevel, levelupTimestamps, savedPicks, method);
}

// ================================================================================================
// Capturing zones faster
// ================================================================================================

typedef float (*CaptureTime_t)(void *self, const MethodInfo *method);
CaptureTime_t g_originalCaptureTime = nullptr;

/// Capture crates and drop zone beacons each add the frame's time while the hero stands inside and
/// complete once it reaches this duration, which their percentage is shown against too - so a
/// shorter one fills them that many times faster, and the percentage keeps up.
float Detour_CaptureTime(void *self, const MethodInfo *method)
{
    const float time = g_originalCaptureTime(self, method);
    const float factor = g_capture.f;
    return g_capture.on && factor > 0.0f ? time / factor : time;
}

typedef void (*Update_t)(void *self, const MethodInfo *method);
typedef float (*DeltaTime_t)(const MethodInfo *method);
Update_t g_originalPillarUpdate = nullptr;

/// An upgrade shrine pillar keeps its own required time, so it is sped up the other way: the frame
/// it adds its time - hero inside, pillar risen and not yet complete - it gets the rest of the
/// factor's worth first, and its own check completes it on that same frame.
void Detour_PillarUpdate(void *self, const MethodInfo *method)
{
    if (g_capture.on && self && !At<bool>(self, g.pillarCompleted) && !At<bool>(self, g.pillarEmerging) &&
        At<bool>(self, g.pillarInside))
    {
        const float delta = reinterpret_cast<DeltaTime_t>(g.deltaTime)(nullptr);
        At<float>(self, g.pillarProgress) += delta * (g_capture.f - 1.0f);
    }
    g_originalPillarUpdate(self, method);
}

// ================================================================================================
// Free rerolls and banishes
// ================================================================================================

typedef void (*RefreshTotal_t)(void *statValue, const MethodInfo *method);

/// The hero's entry for a stat, as the upgrade screen spends from it, or null.
char *HeroStat(EntityManager &em, Entity hero, int stat)
{
    int length = 0;
    char *stats = Buffer(em, hero, t.statValues, length);
    if (!stats || stat >= length)
        return nullptr;
    char *entry = stats + stat * g.statValueStride;
    return At<int32_t>(entry, g.statIndexField) == stat ? entry : nullptr;
}

/// Changes a stat's base value the way spending does, totalValue and caps following.
void AddToStat(char *entry, float amount)
{
    At<float>(entry, g.statBase) += amount;
    reinterpret_cast<RefreshTotal_t>(g.refreshTotal->methodPointer)(entry, g.refreshTotal);
}

/// Runs one of the upgrade screen's spending handlers for free: the hero is given one just before
/// the game takes one - its own floatValue - 1, undone exactly whatever the stat's modifiers - and
/// should the game turn the action down and take nothing, the one given is taken back.
void SpendFree(Update_t original, void *self, const MethodInfo *method, Hold &hold, int stat)
{
    EntityManager em;
    Entity hero;
    float before = 0.0f;
    bool given = false;
    if (hold.on && self)
    {
        try
        {
            Il2CppObject *player = At<Il2CppObject *>(self, g.screenPlayer);
            if (player && Entities(em) && ResolveTypes())
            {
                hero = At<Entity>(player, g.heroEntity);
                if (char *entry = HeroStat(em, hero, stat))
                {
                    before = At<float>(entry, g.statBase);
                    AddToStat(entry, 1.0f);
                    given = true;
                }
            }
        }
        catch (...)
        {
            Log("Could not give the hero a free one.");
        }
    }

    original(self, method);

    if (given)
    {
        try
        {
            // Looked up again: the buffer is the game's to move while it ran.
            char *entry = HeroStat(em, hero, stat);
            if (entry && At<float>(entry, g.statBase) > before)
                AddToStat(entry, -1.0f);
        }
        catch (...)
        {
            Log("Could not take back an unspent free one.");
        }
    }
}

Update_t g_originalGlobalReroll = nullptr;
Update_t g_originalBanishConfirm = nullptr;

void Detour_GlobalReroll(void *self, const MethodInfo *method)
{
    SpendFree(g_originalGlobalReroll, self, method, g_rerolls, g.rerollStat);
}

void Detour_BanishConfirm(void *self, const MethodInfo *method)
{
    SpendFree(g_originalBanishConfirm, self, method, g_banishes, g.banishStat);
}

typedef float (*StatTotal_t)(void *self, int32_t stat, const MethodInfo *method);
StatTotal_t g_originalStatTotal = nullptr;

/// The screen hides a button whose count is under one and refuses its action - so a count already
/// used up reads as one while it is free, and the button stays.
float Detour_StatTotal(void *self, int32_t stat, const MethodInfo *method)
{
    const float total = g_originalStatTotal(self, stat, method);
    const bool free = (stat == g.rerollStat && g_rerolls.on) || (stat == g.banishStat && g_banishes.on);
    return free && total < 1.0f ? 1.0f : total;
}

// ================================================================================================
// The frame hook
// ================================================================================================

Update_t g_originalTimerUpdate = nullptr;

/// Everything the cheats do to the game happens here, on the main thread, after the timers ticked
/// and before the frame's ECS systems run.
void Detour_TimerUpdate(void *self, const MethodInfo *method)
{
    g_originalTimerUpdate(self, method);

    // A managed exception from a direct call unwinds as a C++ one; it stays here rather than reach
    // the game's frame.
    try
    {
        Tick();
    }
    catch (...)
    {
        Log("A cheat failed this frame.");
    }
}

// ================================================================================================
// Setup
// ================================================================================================

std::mutex g_setupLock;
bool g_ready = false;
bool g_hooked = false;
bool g_equipHooked = false;
bool g_consoleHooked = false;
bool g_captureHooked = false;
bool g_pillarHooked = false;
bool g_rerollHooked = false;
bool g_banishHooked = false;
bool g_statTotalHooked = false;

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

    MH_STATUS status = MH_Initialize();
    if (status != MH_OK && status != MH_ERROR_ALREADY_INITIALIZED)
    {
        error = std::string("Failed to initialize MinHook: ") + MH_StatusToString(status);
        return false;
    }

    if (!Hook(g.timerUpdate, reinterpret_cast<void *>(&Detour_TimerUpdate),
              reinterpret_cast<void **>(&g_originalTimerUpdate), g_hooked, "TimerManager.Update", error) ||
        !Hook(g.equipBakedGun, reinterpret_cast<void *>(&Detour_EquipBakedGun),
              reinterpret_cast<void **>(&g_originalEquipBakedGun), g_equipHooked, "PlayerModelECS.EquipBakedGun", error) ||
        !Hook(g.deployConsole, reinterpret_cast<void *>(&Detour_DeployConsole),
              reinterpret_cast<void **>(&g_originalDeployConsole), g_consoleHooked, "PlanetSelectionStationView.WhenInteract", error) ||
        !Hook(g.captureTime, reinterpret_cast<void *>(&Detour_CaptureTime),
              reinterpret_cast<void **>(&g_originalCaptureTime), g_captureHooked, "MapUnlockEntity.get_CaptureTime", error) ||
        !Hook(g.pillarUpdate, reinterpret_cast<void *>(&Detour_PillarUpdate),
              reinterpret_cast<void **>(&g_originalPillarUpdate), g_pillarHooked, "UpgradeShrinePillar.Update", error) ||
        !Hook(g.globalReroll, reinterpret_cast<void *>(&Detour_GlobalReroll),
              reinterpret_cast<void **>(&g_originalGlobalReroll), g_rerollHooked, "UIGunUpgradeScreen.WhenGlobalReroll", error) ||
        !Hook(g.banishConfirm, reinterpret_cast<void *>(&Detour_BanishConfirm),
              reinterpret_cast<void **>(&g_originalBanishConfirm), g_banishHooked, "UIGunUpgradeScreen.WhenBanishConfirm", error) ||
        !Hook(g.statTotal, reinterpret_cast<void *>(&Detour_StatTotal),
              reinterpret_cast<void **>(&g_originalStatTotal), g_statTotalHooked, "PlayerModelECS.GetStatTotalValue", error))
        return false;

    g_ready = true;
    std::cout << "[+] Ready.\n";
    return true;
}
} // namespace

// ================================================================================================
// Talking to the trainer
// ================================================================================================

/** Send a string response back to the trainer through shared memory */
extern "C" __declspec(dllexport) void SendResponse(const char *message)
{
    if (!message)
        return;

    DWORD procId = GetCurrentProcessId();
    char mappingName[256];
    char eventName[256];

    snprintf(mappingName, sizeof(mappingName), "IL2CppResponseSharedMemory_%lu", procId);
    snprintf(eventName, sizeof(eventName), "IL2CppResponseEvent_%lu", procId);

    HANDLE hMapFile = OpenFileMappingA(FILE_MAP_ALL_ACCESS, FALSE, mappingName);
    if (!hMapFile)
    {
        std::cerr << "[!] Failed to open shared memory: " << mappingName << "\n";
        return;
    }

    LPVOID pBuf = MapViewOfFile(hMapFile, FILE_MAP_ALL_ACCESS, 0, 0, 1024 * 1024);
    if (!pBuf)
    {
        std::cerr << "[!] Failed to map view of file.\n";
        CloseHandle(hMapFile);
        return;
    }

    // [length][data...]
    size_t msgLen = strlen(message);
    if (msgLen > 1024 * 1024 - sizeof(size_t))
        msgLen = 1024 * 1024 - sizeof(size_t);

    memcpy(pBuf, &msgLen, sizeof(size_t));
    memcpy(static_cast<char *>(pBuf) + sizeof(size_t), message, msgLen);

    HANDLE hEvent = OpenEventA(EVENT_MODIFY_STATE, FALSE, eventName);
    if (hEvent)
    {
        SetEvent(hEvent);
        CloseHandle(hEvent);
    }
    else
    {
        std::cerr << "[!] Failed to open response event: " << eventName << "\n";
    }

    UnmapViewOfFile(pBuf);
    CloseHandle(hMapFile);
}

namespace
{
/// The shape of every export: copy the arguments before the trainer frees them, make sure the hook
/// is in, record the request and answer.
DWORD Answer(LPVOID param, Hold &hold, bool useInt, bool useFloat)
{
    CheatArgs args{};
    if (param)
        args = *static_cast<const CheatArgs *>(param);

    std::string reply;
    if (!EnsureReady(reply))
    {
        SendResponse(reply.c_str());
        return 0;
    }

    // The value is stored before the switch, so the next frame never sees the switch with an old one.
    if (useInt)
        hold.i = args.i;
    if (useFloat)
        hold.f = args.f;
    hold.on = args.enable != 0;
    SendResponse("OK");
    return 1;
}
} // namespace

#define HOLD_EXPORT(name, hold, useInt, useFloat)                       \
    extern "C" __declspec(dllexport) DWORD WINAPI name(LPVOID param)   \
    {                                                                   \
        return Answer(param, hold, useInt, useFloat);                   \
    }

HOLD_EXPORT(GodMode, g_god, false, false)
HOLD_EXPORT(NoClip, g_noclip, false, false)
HOLD_EXPORT(SetHealth, g_health, true, false)
HOLD_EXPORT(InfiniteAmmo, g_ammo, false, false)
HOLD_EXPORT(NoAbilityRecharge, g_abilities, false, false)
HOLD_EXPORT(StartWithStoredGun, g_storedGun, false, false)
HOLD_EXPORT(InfiniteRerolls, g_rerolls, false, false)
HOLD_EXPORT(InfiniteBanishes, g_banishes, false, false)

HOLD_EXPORT(SetCoins, g_currency[Coins], true, false)
HOLD_EXPORT(SetNux, g_currency[Nux], true, false)
HOLD_EXPORT(SetAdamantite, g_currency[Adamantite], true, false)
HOLD_EXPORT(SetFirestone, g_currency[Firestone], true, false)

HOLD_EXPORT(DamageMultiplier, g_scale[Damage], false, true)
HOLD_EXPORT(FireRateMultiplier, g_scale[FireRate], false, true)
HOLD_EXPORT(BulletCountMultiplier, g_scale[BulletCount], false, true)
HOLD_EXPORT(BulletSizeMultiplier, g_scale[BulletSize], false, true)
HOLD_EXPORT(CritChanceMultiplier, g_scale[CritChance], false, true)
HOLD_EXPORT(MoveSpeedMultiplier, g_scale[MoveSpeed], false, true)
HOLD_EXPORT(VisionRangeMultiplier, g_scale[VisionRange], false, true)
HOLD_EXPORT(CollectionRangeMultiplier, g_scale[CollectionRange], false, true)
HOLD_EXPORT(XPGainMultiplier, g_scale[XPGain], false, true)
HOLD_EXPORT(CaptureSpeedMultiplier, g_capture, false, true)

DWORD WINAPI MainThread(HMODULE)
{
#ifdef _DEBUG
    AllocConsole();
    freopen_s((FILE **)(stdout), "CONOUT$", "w", stdout);
#endif
    return 0;
}

BOOL APIENTRY DllMain(HMODULE hModule, DWORD ul_reason_for_call, LPVOID)
{
    if (ul_reason_for_call == DLL_PROCESS_ATTACH)
    {
        DisableThreadLibraryCalls(hModule);
        CreateThread(nullptr, 0, (LPTHREAD_START_ROUTINE)MainThread, hModule, 0, nullptr);
    }
    return TRUE;
}
