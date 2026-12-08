// Plants vs. Zombies: Replanted trainer payload (IL2CPP).
//
// The trainer injects this DLL and calls the exports below on remote threads. Each one answers
// through gcm::Serve() (NativePayload.h): "OK", "OK:<list>" for a lookup list, or the reason it
// refused.
//
// The commands act on the board, so they run inside Board.UpdateGame() on the game's main thread,
// from a gcm::CheatQueue of the board's own. Only a board on screen runs UpdateGame(), so a command
// queued with none would run in whatever level came next: UpdateGame() publishes the board it runs
// and DisposeBoard() withdraws it, and an export checks what was published before it queues. The
// game runs no frames while it is in the background - which it is whenever the trainer is clicked -
// so a command it has not picked up is answered OK and runs when the game resumes; one still queued
// when its board goes is dropped, and the trainer is told. Nothing is known until the game has run a
// frame with the hooks in, so the first call can only ask for one.

#pragma warning(disable : 4703)
#pragma warning(disable : 4996)

#include <algorithm>
#include <cstring>
#include <functional>
#include <mutex>
#include <sstream>
#include <string>
#include <vector>
#include "NativePayload.h"
#include "il2cpp/il2cpp.h"

using namespace IL2CPP;

const char *GAME_ASSEMBLY = "Assembly-CSharp";
const char *GAME_NAMESPACE = "Reloaded.Gameplay";
const char *ACTIVITY_NAMESPACE = "Reloaded.TreeStateActivities";
const char *DATA_NAMESPACE = "Reloaded.Data";
const char *SERVICES_NAMESPACE = "Reloaded.Services";

// Classes
const char *BOARD_CLASS = "Board";
const char *ZENGARDEN_CLASS = "ZenGarden";
const char *USERPROFILE_CLASS = "UserProfile";
const char *POTTED_PLANT_CLASS = "PottedPlant";
const char *USER_SERVICE_INTERFACE = "IUserService";
const char *GAMEPLAY_ACTIVITY_CLASS = "GameplayActivity";
const char *LEVEL_ENTRY_DATA_CLASS = "LevelEntryData";
const char *SEEDTYPE_ENUM = "SeedType";
const char *ZOMBIETYPE_ENUM = "ZombieType";
const char *GAMEMODE_ENUM = "GameMode";

// Methods
const char *UPDATE_METHOD = "UpdateGame";
const char *DISPOSE_BOARD_METHOD = "DisposeBoard";
const char *GIVE_PLANT_METHOD = "AttemptNewPlantUserdata";
const char *PLACE_PLANT_METHOD = "PlacePottedPlant";
const char *IS_GARDEN_FULL_METHOD = "IsZenGardenFull";
const char *SET_PLANT_AGE_METHOD = "set_PlantAge";
const char *GET_ACTIVE_PROFILE_METHOD = "get_ActiveUserProfile";
const char *NEW_PLANT_METHOD = "NewPlant";
const char *ADD_ZOMBIE_ROW_METHOD = "AddZombieInRow";
const char *GET_NUM_ROWS_METHOD = "GetNumRows";

// Fields
const char *FACING_FIELD = "mFacing";
const char *LEVEL_COMPLETE_FIELD = "mLevelComplete";
const char *APP_FIELD = "mApp";                           // Board -> GameplayActivity
const char *USER_SERVICE_FIELD = "m_userService";         // GameplayActivity
const char *ZEN_GARDEN_FIELD = "m_zenGarden";             // GameplayActivity
const char *LEVEL_DATA_FIELD = "m_levelData";             // GameplayActivity -> LevelEntryData
const char *GAME_MODE_FIELD = "m_gameMode";               // LevelEntryData
const char *NUM_POTTED_PLANTS_FIELD = "mNumPottedPlants"; // UserProfile
const char *POTTED_PLANTS_FIELD = "mPottedPlant";         // UserProfile
const char *ZEN_GARDEN_MODE = "ChallengeZenGarden";       // GameMode

// The lookup lists stop here; the enums go on with values that cannot be planted or spawned.
const int MAX_PLANT_ID = 39;  // Plants are 0-52 (40+ are not plantable)
const int MAX_ZOMBIE_ID = 35; // Zombies are 0-35

// Typedefs. il2cpp passes a hidden trailing const MethodInfo*: a call hands on the METHOD it found
// (METHOD is a MethodInfo), and a detour passes on the one it was given.
typedef bool (*AttemptNewPlantUserdata_t)(int plantId, const void *method);
typedef void (*UpdateGame_t)(void *instance, const void *method);
typedef void *(*GetActiveUserProfile_t)(void *userService, const void *method);
typedef void (*SetPlantAge_t)(void *pottedPlant, int age, const void *method);
typedef void *(*PlacePottedPlant_t)(void *zenGardenInstance, int pottedPlantIndex, const void *method);
typedef void *(*NewPlant_t)(void *instance, int x, int y, int seedType, int imitaterType, bool forceDecemberContent,
                            bool forceNormalContent, const void *method);
typedef void *(*AddZombieInRow_t)(void *instance, int zombieType, int row, int fromWave, bool shakeBrush,
                                  const void *method);
typedef int (*GetNumRows_t)(void *instance, const void *method);
typedef void (*DisposeBoard_t)(void *instance, const void *method);
typedef bool (*IsZenGardenFull_t)(bool includeDroppedPresents, void *app, const void *method);

// Predicted refusals, so translations.json keys.
const char *kStartLevel = "Please start a level first.";
const char *kOpenZenGarden = "Please open the Zen Garden first.";
const char *kZenGardenFull = "The Zen Garden is full.";
const char *kSwitchToLevel = "Please switch back to the game with a level running, then try again.";
const char *kSwitchToZenGarden = "Please switch back to the game with the Zen Garden open, then try again.";
const char *kNoSuchZombie = "There is no zombie with that ID.";
const char *kNoSuchRow = "This lawn does not have that many rows.";
const char *kBoardClosed = "The level or Zen Garden closed before the cheat ran.";

/** Layout must match Trainer::PlantArgs in trainer.h */
struct PlantArgs
{
    int plantID;
    int direction;
};

/** Layout must match Trainer::ZombieArgs in trainer.h */
struct SpawnZombieArgs
{
    int type;
    int row;
    bool isEveryRow;
};

// The commands for the board on screen, run inside its UpdateGame() and dropped by its DisposeBoard().
gcm::CheatQueue g_BoardCommands;
void *g_UpdatingBoard = nullptr; // the board whose UpdateGame() is running them; main thread only

// Everything below the lock is shared by the exports and the game thread.
std::mutex g_StateLock;
void *g_Board = nullptr;         // the board UpdateGame last ran, until it is disposed
bool g_BoardKnown = false;       // UpdateGame or DisposeBoard has run since the hooks went in
bool g_BoardIsZenGarden = false; // g_Board is the Zen Garden
bool g_ZenGardenFull = false;    // ... and it has no room for another plant

HOOK *update_hook = nullptr;
HOOK *dispose_hook = nullptr;
bool g_IsInitialized = false;

// Why a cheat cannot work in this version of the game; empty when it can.
std::string g_BoardError; // the two board hooks, which every command needs
std::string g_PlantError;
std::string g_InstantWinError;
std::string g_ZombieError;
std::string g_JalapenoError;
std::string g_PlantListError;

// Resolved once, by name: each function with the METHOD it is called with
CLASS *g_SeedTypeEnum = nullptr;
CLASS *g_ZombieTypeEnum = nullptr;
std::vector<int> g_ZombieIds;
AttemptNewPlantUserdata_t g_AttemptNewPlantUserdata = nullptr;
METHOD *g_AttemptNewPlantUserdataMethod = nullptr;
PlacePottedPlant_t g_PlacePottedPlant = nullptr;
METHOD *g_PlacePottedPlantMethod = nullptr;
IsZenGardenFull_t g_IsZenGardenFull = nullptr;
METHOD *g_IsZenGardenFullMethod = nullptr;
FIELD *g_LevelCompleteField = nullptr;
AddZombieInRow_t g_AddZombieInRow = nullptr;
METHOD *g_AddZombieInRowMethod = nullptr;
GetNumRows_t g_GetNumRows = nullptr;
METHOD *g_GetNumRowsMethod = nullptr;
NewPlant_t g_NewPlant = nullptr;
METHOD *g_NewPlantMethod = nullptr;
size_t g_AppOffset = 0;
size_t g_LevelDataOffset = 0;
size_t g_GameModeOffset = 0;
int g_ZenGardenMode = -1;

std::string HandlePlantSpawn(void *boardInstance, const PlantArgs &command)
{
    // It refuses only when the garden is full, which the export checked as it queued this.
    if (!g_AttemptNewPlantUserdata(command.plantID, g_AttemptNewPlantUserdataMethod))
        return kZenGardenFull;

    OBJECT *board = (OBJECT *)boardInstance;
    OBJECT *app = board->GetValue<OBJECT *>(APP_FIELD);
    OBJECT *userService = app ? app->GetValue<OBJECT *>(USER_SERVICE_FIELD) : nullptr;
    OBJECT *zenGarden = app ? app->GetValue<OBJECT *>(ZEN_GARDEN_FIELD) : nullptr;

    if (userService && zenGarden)
    {
        auto getProfileMethod = userService->Class()->Method(GET_ACTIVE_PROFILE_METHOD, 0);
        if (getProfileMethod)
        {
            auto GetActiveUserProfile = getProfileMethod->FindFunction<GetActiveUserProfile_t>();
            OBJECT *userProfile = (OBJECT *)GetActiveUserProfile(userService, getProfileMethod);

            if (userProfile)
            {
                int count = userProfile->GetValue<int>(NUM_POTTED_PLANTS_FIELD);
                ARRAY *plantsArray = userProfile->GetArray(POTTED_PLANTS_FIELD);

                if (plantsArray && count > 0)
                {
                    int newPlantIndex = count - 1;
                    OBJECT *newPlantData = plantsArray->GetObject(newPlantIndex);

                    if (newPlantData)
                    {
                        auto setAgeMethod = newPlantData->Class()->Method(SET_PLANT_AGE_METHOD, 1);
                        if (setAgeMethod)
                        {
                            auto SetPlantAge = setAgeMethod->FindFunction<SetPlantAge_t>();
                            SetPlantAge(newPlantData, 3, setAgeMethod);
                        }
                        int direction = command.direction;
                        newPlantData->SetValue(FACING_FIELD, &direction);
                        g_PlacePottedPlant(zenGarden, newPlantIndex, g_PlacePottedPlantMethod);
                        gcm::Log() << "[+] Plant added to Zen Garden: ID=" << command.plantID << " Direction=" << command.direction;
                        return gcm::kOk;
                    }
                }
            }
        }
    }

    // The plant is in the save by now, so it shows the next time the garden opens.
    gcm::Log() << "[!] Plant " << command.plantID << " was added but could not be placed in the garden.";
    return gcm::kOk;
}

std::string HandleInstantWin(void *boardInstance)
{
    bool won = true;
    g_LevelCompleteField->SetValue((OBJECT *)boardInstance, &won);
    gcm::Log() << "[+] Level Complete set to TRUE";
    return gcm::kOk;
}

std::string HandleZombieSpawn(void *boardInstance, const SpawnZombieArgs &command)
{
    int zombieType = command.type;
    int row = command.row;
    bool isEveryRow = command.isEveryRow;
    int fromWave = 0;
    bool shakeBrush = true;
    const int rows = g_GetNumRows(boardInstance, g_GetNumRowsMethod);

    if (isEveryRow)
    {
        for (int r = 0; r < rows; r++)
        {
            g_AddZombieInRow(boardInstance, zombieType, r, fromWave, shakeBrush, g_AddZombieInRowMethod);
            gcm::Log() << "[+] Zombie Spawned: ID=" << zombieType << " Row=" << r;
        }
    }
    else
    {
        // The trainer offers six rows; most lawns have five.
        if (row < 0 || row >= rows)
            return kNoSuchRow;

        g_AddZombieInRow(boardInstance, zombieType, row, fromWave, shakeBrush, g_AddZombieInRowMethod);
        gcm::Log() << "[+] Zombie Spawned: ID=" << zombieType << " Row=" << row;
    }
    return gcm::kOk;
}

/** A jalapeno burns its whole row, so one in the first column of every row clears the lawn.
 *  NewPlant is the game's own way to put a plant down, without the planting checks; a row past
 *  GetNumRows() does not exist on this lawn. */
std::string HandleFullScreenJalapeno(void *boardInstance)
{
    const int jalapeno = 20;   // SeedType.Jalapeno
    const int noImitater = -1; // SeedType.None
    const int rows = g_GetNumRows(boardInstance, g_GetNumRowsMethod);

    for (int y = 0; y < rows; y++)
        g_NewPlant(boardInstance, 0, y, jalapeno, noImitater, false, false, g_NewPlantMethod);

    gcm::Log() << "[+] Full screen Jalapeno: " << rows << " rows.";
    return gcm::kOk;
}

/** Whether a board is the Zen Garden, from the game mode its level was entered with. */
bool IsZenGardenBoard(void *board)
{
    if (g_ZenGardenMode < 0)
        return false;

    char *app = *(char **)((char *)board + g_AppOffset);
    char *levelData = app ? *(char **)(app + g_LevelDataOffset) : nullptr;
    return levelData && *(int32_t *)(levelData + g_GameModeOffset) == g_ZenGardenMode;
}

/** Main game thread hook - publishes the board and processes its command queue */
void Detour_UpdateGame(void *instance, const void *method)
{
    const bool zenGarden = IsZenGardenBoard(instance);
    {
        std::lock_guard<std::mutex> lock(g_StateLock);
        g_Board = instance;
        g_BoardKnown = true;
        g_BoardIsZenGarden = zenGarden;
    }

    if (update_hook && update_hook->get_original<UpdateGame_t>())
    {
        update_hook->get_original<UpdateGame_t>()(instance, method);
    }

    // The same test AttemptNewPlantUserdata makes before it adds a plant.
    const bool zenGardenFull =
        zenGarden && g_IsZenGardenFull && g_IsZenGardenFull(true, nullptr, g_IsZenGardenFullMethod);

    {
        std::lock_guard<std::mutex> lock(g_StateLock);
        if (g_Board != instance)
            return; // disposed during its own update, and its commands with it
        g_ZenGardenFull = zenGardenFull;
    }

    g_UpdatingBoard = instance;
    g_BoardCommands.RunQueued();
    g_UpdatingBoard = nullptr;
}

/** Leaving a level or the garden - a command still queued for this board is dropped with it. */
void Detour_DisposeBoard(void *instance, const void *method)
{
    {
        std::lock_guard<std::mutex> lock(g_StateLock);
        g_Board = nullptr;
        g_BoardKnown = true;
        g_BoardIsZenGarden = false;
        g_ZenGardenFull = false;
    }
    g_BoardCommands.DropQueued(kBoardClosed);

    if (dispose_hook && dispose_hook->get_original<DisposeBoard_t>())
    {
        dispose_hook->get_original<DisposeBoard_t>()(instance, method);
    }
}

// =============================================================
// Initialization
// =============================================================

std::string NotFound(const std::string &missing)
{
    return "Not found in this version of the game: " + missing;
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

/** Overloads differ in their parameter count, so a miss names the count it looked for. */
METHOD *FindMethod(CLASS *cls, const char *className, const char *methodName, int paramCount, std::string &missing)
{
    if (!cls)
        return nullptr;

    METHOD *method = cls->Method(methodName, paramCount);
    if (!method)
        AddMissing(missing, std::string(className) + "." + methodName + " (" + std::to_string(paramCount) + " parameters)");
    return method;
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

/** The enum's values from 0 to maxValue, as "<value>><name>" lines; values, if given, gets them too. */
std::string EnumList(CLASS *enumClass, int maxValue, std::vector<int> *values = nullptr)
{
    std::stringstream ss;

    void *iter = nullptr;
    FieldInfo *field = nullptr;

    while ((field = IL2CPP::API::il2cpp_class_get_fields(enumClass, &iter)))
    {
        const char *fieldName = IL2CPP::API::il2cpp_field_get_name(field);

        // Skip the internal value field generated by IL2CPP
        if (strcmp(fieldName, "value__") == 0)
            continue;

        int32_t value = 0;
        IL2CPP::API::il2cpp_field_static_get_value(field, &value);

        if (value >= 0 && value <= maxValue)
        {
            ss << value << ">" << fieldName << "\n";
            if (values)
                values->push_back(value);
        }
    }

    return ss.str();
}

void InitializeBoardHooks(NAMESPACE *gameplay, MEMORY &memory)
{
    std::string missing;
    auto boardClass = FindClass(gameplay, BOARD_CLASS, missing);
    auto updateMethod = FindMethod(boardClass, BOARD_CLASS, UPDATE_METHOD, 0, missing);
    auto disposeMethod = FindMethod(boardClass, BOARD_CLASS, DISPOSE_BOARD_METHOD, 0, missing);
    if (!missing.empty())
    {
        g_BoardError = NotFound(missing);
        return;
    }

    // DisposeBoard goes in first, so a board UpdateGame publishes is always withdrawn again.
    InstallHook<DisposeBoard_t>(disposeMethod, (void *)Detour_DisposeBoard, dispose_hook, BOARD_CLASS,
                                DISPOSE_BOARD_METHOD, memory, g_BoardError);
    if (dispose_hook)
        InstallHook<UpdateGame_t>(updateMethod, (void *)Detour_UpdateGame, update_hook, BOARD_CLASS, UPDATE_METHOD,
                                  memory, g_BoardError);
}

void InitializePlant(NAMESPACE *gameplay, NAMESPACE *activities, NAMESPACE *data, NAMESPACE *services)
{
    std::string missing;
    auto boardClass = FindClass(gameplay, BOARD_CLASS, missing);
    auto zenClass = FindClass(gameplay, ZENGARDEN_CLASS, missing);
    auto pottedPlantClass = FindClass(gameplay, POTTED_PLANT_CLASS, missing);
    auto gameModeEnum = FindClass(gameplay, GAMEMODE_ENUM, missing);
    auto activityClass = FindClass(activities, GAMEPLAY_ACTIVITY_CLASS, missing);
    auto levelDataClass = FindClass(data, LEVEL_ENTRY_DATA_CLASS, missing);
    auto userServiceInterface = FindClass(services, USER_SERVICE_INTERFACE, missing);
    auto profileClass = FindClass(services, USERPROFILE_CLASS, missing);

    auto giveMethod = FindMethod(zenClass, ZENGARDEN_CLASS, GIVE_PLANT_METHOD, 1, missing);
    auto placeMethod = FindMethod(zenClass, ZENGARDEN_CLASS, PLACE_PLANT_METHOD, 1, missing);
    auto fullMethod = FindMethod(zenClass, ZENGARDEN_CLASS, IS_GARDEN_FULL_METHOD, 2, missing);
    FindMethod(pottedPlantClass, POTTED_PLANT_CLASS, SET_PLANT_AGE_METHOD, 1, missing);
    FindMethod(userServiceInterface, USER_SERVICE_INTERFACE, GET_ACTIVE_PROFILE_METHOD, 0, missing);

    auto appField = FindField(boardClass, BOARD_CLASS, APP_FIELD, missing);
    auto levelDataField = FindField(activityClass, GAMEPLAY_ACTIVITY_CLASS, LEVEL_DATA_FIELD, missing);
    auto gameModeField = FindField(levelDataClass, LEVEL_ENTRY_DATA_CLASS, GAME_MODE_FIELD, missing);
    auto zenModeField = FindField(gameModeEnum, GAMEMODE_ENUM, ZEN_GARDEN_MODE, missing);
    FindField(activityClass, GAMEPLAY_ACTIVITY_CLASS, USER_SERVICE_FIELD, missing);
    FindField(activityClass, GAMEPLAY_ACTIVITY_CLASS, ZEN_GARDEN_FIELD, missing);
    FindField(profileClass, USERPROFILE_CLASS, NUM_POTTED_PLANTS_FIELD, missing);
    FindField(profileClass, USERPROFILE_CLASS, POTTED_PLANTS_FIELD, missing);
    FindField(pottedPlantClass, POTTED_PLANT_CLASS, FACING_FIELD, missing);
    if (!missing.empty())
    {
        g_PlantError = NotFound(missing);
        return;
    }

    g_AttemptNewPlantUserdata = giveMethod->FindFunction<AttemptNewPlantUserdata_t>();
    g_AttemptNewPlantUserdataMethod = giveMethod;
    g_PlacePottedPlant = placeMethod->FindFunction<PlacePottedPlant_t>();
    g_PlacePottedPlantMethod = placeMethod;
    g_IsZenGardenFull = fullMethod->FindFunction<IsZenGardenFull_t>();
    g_IsZenGardenFullMethod = fullMethod;
    g_AppOffset = appField->Offset();
    g_LevelDataOffset = levelDataField->Offset();
    g_GameModeOffset = gameModeField->Offset();
    g_ZenGardenMode = zenModeField->GetStaticValue<int32_t>();
}

void InitializeBoardCheats(NAMESPACE *gameplay)
{
    std::string missing;
    auto boardClass = FindClass(gameplay, BOARD_CLASS, missing);
    g_LevelCompleteField = FindField(boardClass, BOARD_CLASS, LEVEL_COMPLETE_FIELD, missing);
    if (!missing.empty())
        g_InstantWinError = NotFound(missing);

    // Board is looked up again for each cheat, so a missing Board is named in every reason.
    missing.clear();
    boardClass = FindClass(gameplay, BOARD_CLASS, missing);
    auto zombieEnum = FindClass(gameplay, ZOMBIETYPE_ENUM, missing);
    auto addZombieMethod = FindMethod(boardClass, BOARD_CLASS, ADD_ZOMBIE_ROW_METHOD, 4, missing);
    auto getRowsMethod = FindMethod(boardClass, BOARD_CLASS, GET_NUM_ROWS_METHOD, 0, missing);
    if (!missing.empty())
    {
        g_ZombieError = NotFound(missing);
    }
    else
    {
        g_AddZombieInRow = addZombieMethod->FindFunction<AddZombieInRow_t>();
        g_AddZombieInRowMethod = addZombieMethod;
        g_GetNumRows = getRowsMethod->FindFunction<GetNumRows_t>();
        g_GetNumRowsMethod = getRowsMethod;
        g_ZombieTypeEnum = zombieEnum;
        EnumList(zombieEnum, MAX_ZOMBIE_ID, &g_ZombieIds);
    }

    // NewPlant(x, y, seed, imitater, forceDecemberContent, forceNormalContent) since 1.5.
    missing.clear();
    boardClass = FindClass(gameplay, BOARD_CLASS, missing);
    auto newPlantMethod = FindMethod(boardClass, BOARD_CLASS, NEW_PLANT_METHOD, 6, missing);
    auto jalapenoRowsMethod = FindMethod(boardClass, BOARD_CLASS, GET_NUM_ROWS_METHOD, 0, missing);
    if (!missing.empty())
    {
        g_JalapenoError = NotFound(missing);
    }
    else
    {
        g_NewPlant = newPlantMethod->FindFunction<NewPlant_t>();
        g_NewPlantMethod = newPlantMethod;
        g_GetNumRows = jalapenoRowsMethod->FindFunction<GetNumRows_t>();
        g_GetNumRowsMethod = jalapenoRowsMethod;
    }

    missing.clear();
    g_SeedTypeEnum = FindClass(gameplay, SEEDTYPE_ENUM, missing);
    if (!missing.empty())
        g_PlantListError = NotFound(missing);
}

std::mutex g_InitLock;

/** Initialize IL2CPP hooks and methods. Each cheat keeps its own reason for what it lacks, so one
 *  missing name does not take the others down with it. */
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

    auto assembly = IL2CPP::Assembly(GAME_ASSEMBLY);
    if (!assembly)
    {
        error = NotFound(GAME_ASSEMBLY);
        return false;
    }

    auto gameplay = assembly->Namespace(GAME_NAMESPACE);
    InitializePlant(gameplay, assembly->Namespace(ACTIVITY_NAMESPACE), assembly->Namespace(DATA_NAMESPACE),
                    assembly->Namespace(SERVICES_NAMESPACE));
    InitializeBoardCheats(gameplay);
    // Last, since the update hook reads what the two above resolve.
    InitializeBoardHooks(gameplay, memory);

    g_IsInitialized = true;
    gcm::Log() << "[+] IL2CPP initialization complete!";
    return true;
}

// =============================================================
// Exports (called by the trainer on remote threads; see NativePayload.h)
// =============================================================

/** Why a command cannot be queued at all, or empty when it can be. */
std::string CheckCommand(const std::string &cheatError)
{
    std::string error;
    if (!InitializeIL2CPP(error))
        return error;
    if (!g_BoardError.empty())
        return g_BoardError;
    return cheatError;
}

/** Runs command on the board on screen, inside its UpdateGame(), or answers why there is none to
 *  run it on. */
std::string RunOnBoard(bool zenGarden, std::function<std::string(void *board)> command)
{
    void *board = nullptr;
    {
        std::lock_guard<std::mutex> lock(g_StateLock);
        if (!g_BoardKnown)
            return zenGarden ? kSwitchToZenGarden : kSwitchToLevel;
        if (!g_Board)
            return zenGarden ? kOpenZenGarden : kStartLevel;
        if (zenGarden && !g_BoardIsZenGarden)
            return kOpenZenGarden;
        if (zenGarden && g_ZenGardenFull)
            return kZenGardenFull;
        board = g_Board;
    }

    return g_BoardCommands.Run([board, command]
    {
        // Queued just as its board was disposed, and taken by the next one.
        if (board != g_UpdatingBoard)
            return std::string(kBoardClosed);
        return command(board);
    });
}

extern "C" __declspec(dllexport) DWORD WINAPI GetPlantList(LPVOID call)
{
    return gcm::Serve(call, []() -> std::string
    {
        std::string error;
        if (!InitializeIL2CPP(error))
            return error;
        if (!g_PlantListError.empty())
            return g_PlantListError;

        const std::string list = EnumList(g_SeedTypeEnum, MAX_PLANT_ID);
        if (list.empty())
            return std::string("Found no plant IDs in ") + SEEDTYPE_ENUM + ".";
        return "OK:" + list;
    });
}

extern "C" __declspec(dllexport) DWORD WINAPI GetZombieList(LPVOID call)
{
    return gcm::Serve(call, []() -> std::string
    {
        std::string error;
        if (!InitializeIL2CPP(error))
            return error;
        if (!g_ZombieError.empty())
            return g_ZombieError;

        const std::string list = EnumList(g_ZombieTypeEnum, MAX_ZOMBIE_ID);
        if (list.empty())
            return std::string("Found no zombie IDs in ") + ZOMBIETYPE_ENUM + ".";
        return "OK:" + list;
    });
}

extern "C" __declspec(dllexport) DWORD WINAPI InstantCompleteLevel(LPVOID call)
{
    return gcm::Serve(call, []() -> std::string
    {
        const std::string error = CheckCommand(g_InstantWinError);
        if (!error.empty())
            return error;

        gcm::Log() << "[+] Command queued: Instant Win";
        return RunOnBoard(false, HandleInstantWin);
    });
}

extern "C" __declspec(dllexport) DWORD WINAPI SpawnZombie(LPVOID call)
{
    return gcm::Serve<SpawnZombieArgs>(call, [](const SpawnZombieArgs &args) -> std::string
    {
        const std::string error = CheckCommand(g_ZombieError);
        if (!error.empty())
            return error;
        if (std::find(g_ZombieIds.begin(), g_ZombieIds.end(), args.type) == g_ZombieIds.end())
            return kNoSuchZombie;

        gcm::Log() << "[+] Command queued: Spawn Zombie ID=" << args.type << " Row=" << args.row;
        return RunOnBoard(false, [args](void *board) { return HandleZombieSpawn(board, args); });
    });
}

extern "C" __declspec(dllexport) DWORD WINAPI FullScreenJalapeno(LPVOID call)
{
    return gcm::Serve(call, []() -> std::string
    {
        const std::string error = CheckCommand(g_JalapenoError);
        if (!error.empty())
            return error;

        gcm::Log() << "[+] Command queued: Full Screen Jalapeno";
        return RunOnBoard(false, HandleFullScreenJalapeno);
    });
}

extern "C" __declspec(dllexport) DWORD WINAPI AddPlantToGarden(LPVOID call)
{
    return gcm::Serve<PlantArgs>(call, [](const PlantArgs &args) -> std::string
    {
        const std::string error = CheckCommand(g_PlantError);
        if (!error.empty())
            return error;

        gcm::Log() << "[+] Plant command queued: ID=" << args.plantID << " Direction=" << args.direction;
        return RunOnBoard(true, [args](void *board) { return HandlePlantSpawn(board, args); });
    });
}
