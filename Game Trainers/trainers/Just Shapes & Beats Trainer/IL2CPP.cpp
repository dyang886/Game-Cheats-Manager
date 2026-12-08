// Just Shapes & Beats trainer payload (IL2CPP).
//
// The trainer injects this DLL and calls the exports below on remote threads. Each one answers
// through gcm::Serve() (NativePayload.h): "OK", or the reason it refused.
//
// God Mode only flips a flag its hooks read. Add Beat Points and Finish Level call into the game,
// so they run on the main thread through gcm::RunCheat(), drained inside GameSceneManager.update().
// The game keeps running frames in the background, so the export normally has the outcome a frame
// later.

#include <cstring>
#include <mutex>
#include <string>
#include "NativePayload.h"
#include "il2cpp/il2cpp.h"

using namespace IL2CPP;

// =============================================================
// Constants & Config
// =============================================================

const char *ASSEMBLY_GAME = "Assembly-CSharp";
const char *NAMESPACE_GLOBAL = "";

// Class Names
const char *CLASS_METAGAME = "MetaGameProgress";
const char *CLASS_SAVE_MANAGER = "SaveGameManager";
const char *CLASS_SCENE_MANAGER = "GameSceneManager";
const char *CLASS_GAMEPLAY_SCENE = "GameplayScene";
const char *CLASS_LIFECOMPONENT = "LifeComponent";
const char *CLASS_HERO_COLLISION = "HeroCollisionWithEnemy";
const char *CLASS_LEVEL_LOGIC = "ActorNormalLevelLogic";
const char *CLASS_LOGIC_CHECKPOINT = "LogicCheckPointCheck";

// Method Names
const char *METHOD_ADD_BP_AND_BANK = "addBPToPlayerAndBank";
const char *METHOD_SAVE = "Save";
const char *METHOD_UPDATE = "update";
const char *METHOD_DAMAGE = "damage";
const char *METHOD_ON_COLLISION = "onCollision";
const char *METHOD_ON_COMPLETE_LAST_CP = "onCompleteLastCheckpoint";

// Field Names
const char *FIELD_INSTANCE = "instance";
const char *FIELD_GAME_SCENE = "gameScene";             // GameSceneManager -> GameScene
const char *FIELD_ACTOR = "actor";                      // LifeComponent -> Actor (inherited, see InitializeGodMode)
const char *FIELD_LOGIC_CHECKPOINT = "logicCheckPoint"; // ActorNormalLevelLogic -> LogicCheckPointCheck

// Typedefs. il2cpp passes a hidden trailing const MethodInfo*: a call hands on the METHOD it found
// (METHOD is a MethodInfo), and a detour passes on the one it was given.
typedef void (*UpdateGame_t)(void *instance, const void *method);
typedef void (*AddBpAndBank_t)(void *instance, uint32_t amount, const void *method);
typedef void (*SaveGame_t)(void *instance, const void *method);
typedef void (*LifeComponent_damage_t)(void *instance, float amount, const void *method);
typedef void (*HeroCollision_t)(void *instance, const void *method);
typedef void (*OnCompleteLastCheckpoint_t)(void *instance, const void *method);

// Predicted refusals, so translations.json keys.
const char *kStartLevel = "Please start a level first.";
const char *kCannotFinish = "This level cannot be finished instantly.";
const char *kLoadSave = "Please load a save first.";

// Global State
bool g_GodModeEnabled = false;
bool g_IsInitialized = false;

// The GameSceneManager whose update() is running the queued cheats; set and read on the main thread.
void *g_SceneManager = nullptr;

// Hooks
HOOK *update_hook = nullptr;
HOOK *damage_hook = nullptr;
HOOK *collision_hook = nullptr;

// Why a cheat cannot work in this version of the game; empty when it can.
std::string g_GodModeError;
std::string g_BeatPointsError; // also covers the update hook, which both queued cheats need
std::string g_FinishLevelError;

// Resolved by name, so a game update that moves a field is caught rather than read blindly.
size_t g_GameSceneOffset = 0;
size_t g_ActorOffset = 0;
size_t g_CheckpointOffset = 0;
Il2CppClass *g_GameplaySceneClass = nullptr;
Il2CppClass *g_LevelLogicClass = nullptr;
FIELD *g_MetaInstanceField = nullptr;
FIELD *g_SaveInstanceField = nullptr;
AddBpAndBank_t g_AddBp = nullptr;
METHOD *g_AddBpMethod = nullptr;
SaveGame_t g_Save = nullptr;
METHOD *g_SaveMethod = nullptr;
OnCompleteLastCheckpoint_t g_OnCompleteLastCheckpoint = nullptr;
METHOD *g_OnCompleteLastCheckpointMethod = nullptr;

// =============================================================
std::string AddBeatPointsNow(uint32_t amount)
{
    OBJECT *metaGameInstance = g_MetaInstanceField->GetStaticObject();
    OBJECT *saveManagerInstance = g_SaveInstanceField->GetStaticObject();
    if (!metaGameInstance || !saveManagerInstance)
        return kLoadSave;

    // 1. Add Points
    g_AddBp(metaGameInstance, amount, g_AddBpMethod);
    gcm::Log() << "[+] Added " << amount << " BP.";

    // 2. Force Save
    g_Save(saveManagerInstance, g_SaveMethod);
    gcm::Log() << "[+] Game Saved.";
    return gcm::kOk;
}

// =============================================================
/** The level logic of a gameplay scene. Each kind of level (story, arcade, challenge, tutorial...)
 *  keeps it in a field of its own name and type, all of them ActorNormalLevelLogic or a subclass,
 *  so it is found by type rather than at one scene's offset. */
void *FindLevelLogic(void *scene)
{
    for (Il2CppClass *klass = API::il2cpp_object_get_class((Il2CppObject *)scene); klass;
         klass = API::il2cpp_class_get_parent(klass))
    {
        void *iter = nullptr;
        while (FieldInfo *field = API::il2cpp_class_get_fields(klass, &iter))
        {
            if (API::il2cpp_field_get_flags(field) & FIELD_ATTRIBUTE_STATIC)
                continue;

            Il2CppClass *fieldClass = API::il2cpp_class_from_type(API::il2cpp_field_get_type(field));
            if (fieldClass && API::il2cpp_class_is_subclass_of(fieldClass, g_LevelLogicClass, false))
                return *(void **)((uintptr_t)scene + API::il2cpp_field_get_offset(field));
        }
    }
    return nullptr;
}

std::string FinishLevelNow()
{
    void *gameScenePtr = g_SceneManager ? *(void **)((uintptr_t)g_SceneManager + g_GameSceneOffset) : nullptr;
    if (!gameScenePtr ||
        !API::il2cpp_class_is_subclass_of(API::il2cpp_object_get_class((Il2CppObject *)gameScenePtr), g_GameplaySceneClass, false))
        return kStartLevel;

    void *levelLogicPtr = FindLevelLogic(gameScenePtr);
    void *checkpointLogicPtr = levelLogicPtr ? *(void **)((uintptr_t)levelLogicPtr + g_CheckpointOffset) : nullptr;
    if (!checkpointLogicPtr)
        return kCannotFinish;

    g_OnCompleteLastCheckpoint(checkpointLogicPtr, g_OnCompleteLastCheckpointMethod);
    gcm::Log() << "[+] Triggered Last Checkpoint Event.";
    return gcm::kOk;
}

// =============================================================
bool IsPlayerActor(void *actorPtr)
{
    if (!actorPtr)
        return false;

    OBJECT *actorObj = (OBJECT *)actorPtr;

    if (!actorObj)
        return false;

    CLASS *klass = actorObj->Class();
    if (!klass)
        return false;

    const char *className = klass->Name();
    if (!className)
        return false;

    return (strcmp(className, "Hero") == 0);
}

void Detour_LifeComponent_Damage(void *instance, float amount, const void *method)
{
    if (g_GodModeEnabled && instance != nullptr)
    {
        void *actorPtr = *(void **)((uintptr_t)instance + g_ActorOffset);

        if (IsPlayerActor(actorPtr))
        {
            // Prevent damage to player
            return;
        }
    }

    if (damage_hook && damage_hook->get_original<LifeComponent_damage_t>())
    {
        damage_hook->get_original<LifeComponent_damage_t>()(instance, amount, method);
    }
}

void Detour_HeroCollision_OnCollision(void *instance, const void *method)
{
    if (g_GodModeEnabled)
    {
        // Prevent knockback/hit animation
        return;
    }

    if (collision_hook && collision_hook->get_original<HeroCollision_t>())
    {
        collision_hook->get_original<HeroCollision_t>()(instance, method);
    }
}

// =============================================================
// Initialization
// =============================================================

void Detour_Update(void *instance, const void *method)
{
    if (update_hook && update_hook->get_original<UpdateGame_t>())
    {
        update_hook->get_original<UpdateGame_t>()(instance, method);
    }

    g_SceneManager = instance;
    gcm::RunQueued();
}

/** The lookups below add what they cannot find to one list, so a game update that renames
 *  several names is reported in full rather than one name per attempt. */
void AddMissing(std::string &missing, const std::string &name)
{
    missing += missing.empty() ? name : ", " + name;
}

CLASS *FindClass(NAMESPACE *ns, const char *className, std::string &missing)
{
    CLASS *cls = ns->Class(className);
    if (!cls)
        AddMissing(missing, className);
    return cls;
}

/** A member of a class that is itself missing is not listed a second time. */
FIELD *FindField(CLASS *cls, const char *className, const char *fieldName, std::string &missing)
{
    if (!cls)
        return nullptr;

    FIELD *field = cls->Field(fieldName);
    if (!field)
        AddMissing(missing, std::string(className) + "." + fieldName);
    return field;
}

METHOD *FindMethod(CLASS *cls, const char *className, const char *methodName, int paramCount, std::string &missing)
{
    if (!cls)
        return nullptr;

    METHOD *method = cls->Method(methodName, paramCount);
    if (!method)
        AddMissing(missing, std::string(className) + "." + methodName);
    return method;
}

std::string NotFound(const std::string &missing)
{
    return "Not found in this version of the game: " + missing;
}

/** Hooks method, leaving hook null and the reason in error when that fails. */
template <class T>
void InstallHook(METHOD *method, void *detour, HOOK *&hook, const char *className, const char *methodName,
                 MEMORY &memory, std::string &error)
{
    hook = method->Hook<T>(memory, detour);
    if (!hook || !hook->active)
    {
        hook = nullptr;
        if (error.empty())
            error = std::string("Failed to hook ") + className + "." + methodName + ".";
    }
}

void InitializeGodMode(NAMESPACE *ns, MEMORY &memory)
{
    std::string missing;
    auto lifeClass = FindClass(ns, CLASS_LIFECOMPONENT, missing);
    auto collisionClass = FindClass(ns, CLASS_HERO_COLLISION, missing);
    // actor is declared on ActorComponent, which lives in Assembly-CSharp-firstpass, not in ns.
    // The damage hook reads it off a LifeComponent, and the field lookup searches base classes.
    auto actorField = FindField(lifeClass, CLASS_LIFECOMPONENT, FIELD_ACTOR, missing);
    auto dmgMethod = FindMethod(lifeClass, CLASS_LIFECOMPONENT, METHOD_DAMAGE, 1, missing);
    auto colMethod = FindMethod(collisionClass, CLASS_HERO_COLLISION, METHOD_ON_COLLISION, 0, missing);
    if (!missing.empty())
    {
        g_GodModeError = NotFound(missing);
        return;
    }

    g_ActorOffset = actorField->Offset();
    InstallHook<LifeComponent_damage_t>(dmgMethod, (void *)Detour_LifeComponent_Damage, damage_hook,
                                        CLASS_LIFECOMPONENT, METHOD_DAMAGE, memory, g_GodModeError);
    InstallHook<HeroCollision_t>(colMethod, (void *)Detour_HeroCollision_OnCollision, collision_hook,
                                 CLASS_HERO_COLLISION, METHOD_ON_COLLISION, memory, g_GodModeError);
}

void InitializeBeatPoints(NAMESPACE *ns)
{
    std::string missing;
    auto metaGameClass = FindClass(ns, CLASS_METAGAME, missing);
    auto saveClass = FindClass(ns, CLASS_SAVE_MANAGER, missing);
    g_MetaInstanceField = FindField(metaGameClass, CLASS_METAGAME, FIELD_INSTANCE, missing);
    g_SaveInstanceField = FindField(saveClass, CLASS_SAVE_MANAGER, FIELD_INSTANCE, missing);
    auto addMethod = FindMethod(metaGameClass, CLASS_METAGAME, METHOD_ADD_BP_AND_BANK, 1, missing);
    auto saveMethod = FindMethod(saveClass, CLASS_SAVE_MANAGER, METHOD_SAVE, 0, missing);
    if (!missing.empty())
    {
        g_BeatPointsError = NotFound(missing);
        return;
    }

    g_AddBp = addMethod->FindFunction<AddBpAndBank_t>();
    g_AddBpMethod = addMethod;
    g_Save = saveMethod->FindFunction<SaveGame_t>();
    g_SaveMethod = saveMethod;
}

void InitializeFinishLevel(NAMESPACE *ns)
{
    std::string missing;
    auto gameplaySceneClass = FindClass(ns, CLASS_GAMEPLAY_SCENE, missing);
    auto levelLogicClass = FindClass(ns, CLASS_LEVEL_LOGIC, missing);
    auto cpClass = FindClass(ns, CLASS_LOGIC_CHECKPOINT, missing);
    auto checkpointField = FindField(levelLogicClass, CLASS_LEVEL_LOGIC, FIELD_LOGIC_CHECKPOINT, missing);
    auto cpMethod = FindMethod(cpClass, CLASS_LOGIC_CHECKPOINT, METHOD_ON_COMPLETE_LAST_CP, 0, missing);
    if (!missing.empty())
    {
        g_FinishLevelError = NotFound(missing);
        return;
    }

    g_GameplaySceneClass = gameplaySceneClass;
    g_LevelLogicClass = levelLogicClass;
    g_CheckpointOffset = checkpointField->Offset();
    g_OnCompleteLastCheckpoint = cpMethod->FindFunction<OnCompleteLastCheckpoint_t>();
    g_OnCompleteLastCheckpointMethod = cpMethod;
}

/** Both queued cheats run inside the update hook, so without it neither can. */
void InitializeUpdateHook(NAMESPACE *ns, MEMORY &memory)
{
    std::string missing;
    auto updateClass = FindClass(ns, CLASS_SCENE_MANAGER, missing);
    auto gameSceneField = FindField(updateClass, CLASS_SCENE_MANAGER, FIELD_GAME_SCENE, missing);
    auto updateMethod = FindMethod(updateClass, CLASS_SCENE_MANAGER, METHOD_UPDATE, 0, missing);

    std::string error;
    if (!missing.empty())
    {
        error = NotFound(missing);
    }
    else
    {
        g_GameSceneOffset = gameSceneField->Offset();
        InstallHook<UpdateGame_t>(updateMethod, (void *)Detour_Update, update_hook, CLASS_SCENE_MANAGER,
                                  METHOD_UPDATE, memory, error);
    }

    if (!error.empty())
    {
        g_BeatPointsError = error;
        g_FinishLevelError = error;
    }
}

std::mutex g_InitLock;

bool InitializeIL2CPP(std::string &error)
{
    std::lock_guard<std::mutex> lock(g_InitLock);
    if (g_IsInitialized)
        return true;

    MEMORY memory;
    if (!IL2CPP::Initialize(memory))
    {
        error = "Failed to reach the game's IL2CPP runtime.";
        return false;
    }

    IL2CPP::Attach();

    auto assembly = IL2CPP::Assembly(ASSEMBLY_GAME);
    if (!assembly)
    {
        error = std::string("Not found in this version of the game: ") + ASSEMBLY_GAME;
        return false;
    }

    auto ns = assembly->Namespace(NAMESPACE_GLOBAL);
    if (!ns)
    {
        error = "Not found in this version of the game: the global namespace";
        return false;
    }

    // The cheats that need the update hook take its error over their own, so it goes last.
    InitializeGodMode(ns, memory);
    InitializeBeatPoints(ns);
    InitializeFinishLevel(ns);
    InitializeUpdateHook(ns, memory);

    g_IsInitialized = true;
    gcm::Log() << "[+] IL2CPP initialization complete!";
    return true;
}

// =============================================================
// Exports (called by the trainer on remote threads; see NativePayload.h)
// =============================================================

extern "C" __declspec(dllexport) DWORD WINAPI GodMode(LPVOID call)
{
    return gcm::Serve<bool>(call, [](bool enabled) -> std::string
    {
        std::string error;
        if (!InitializeIL2CPP(error))
            return error;
        if (!g_GodModeError.empty())
            return g_GodModeError;

        g_GodModeEnabled = enabled;
        gcm::Log() << "[+] God Mode set to: " << (enabled ? "ON" : "OFF");
        return gcm::kOk;
    });
}

extern "C" __declspec(dllexport) DWORD WINAPI AddBeatPoints(LPVOID call)
{
    return gcm::Serve<int>(call, [](int amount) -> std::string
    {
        if (amount <= 0)
            return "AddBeatPoints was called with an amount of " + std::to_string(amount) + ".";

        std::string error;
        if (!InitializeIL2CPP(error))
            return error;
        if (!g_BeatPointsError.empty())
            return g_BeatPointsError;

        gcm::Log() << "[+] Queueing BP Add: " << amount;
        return gcm::RunCheat([amount] { return AddBeatPointsNow(static_cast<uint32_t>(amount)); });
    });
}

extern "C" __declspec(dllexport) DWORD WINAPI FinishLevel(LPVOID call)
{
    return gcm::Serve(call, []() -> std::string
    {
        std::string error;
        if (!InitializeIL2CPP(error))
            return error;
        if (!g_FinishLevelError.empty())
            return g_FinishLevelError;

        gcm::Log() << "[+] Queueing Instant Finish...";
        return gcm::RunCheat(FinishLevelNow);
    });
}
