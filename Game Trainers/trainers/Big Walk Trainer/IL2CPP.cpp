// Big Walk trainer payload (IL2CPP / Unity 6000.3.17f1).
//
// The trainer executable injects this DLL and calls the exported functions below on
// remote threads. Those threads only record the requested state; every game-side write
// happens inside a detour, which runs on the game's own runtime-attached thread.
// Each export answers through gcm::Serve() (NativePayload.h): "OK", or the reason it refused - for these
// cheats, a hook that could not go in or a name this version of the game no longer has,
// which is kept from the first call so every later one can say so.
//
// Always Day
//   The world clock is Enviro 3. Enviro.EnviroTimeModule.UpdateModule() advances the
//   clock and then rebuilds the date (and the sun/moon position) from the serial fields
//   on Enviro.EnviroTime - so EnviroTime.timeOfDay is an output, not the driver. Pinning
//   hourSerial/minSerial/secSerial to noon *before* the original runs makes it recompute
//   noon every frame. That also beats LobbyEnviroNetworking, which pushes the host's
//   clock onto clients and would fight a one-shot SkyManager.SetFixedTime().
//
// Movement Speed Multiplier
//   PlayerMover.GetForwardSpeed() returns the speed for the current movement mode (walk,
//   sprint, crouch, swim, ghost) after reading PlayerTunings, and is called from exactly
//   one place: PlayerMover.LocalFixedUpdate(), which FixedUpdate() only reaches behind an
//   isLocalPlayer check. Scaling the return value therefore covers every movement mode
//   for the local player only, and needs no state to restore when switched off.
//
// No Tripping
//   Landing from too high makes PlayerFaller sit you down, drop what you were holding and
//   daze you for sitPauseDuration. PlayerFaller.Update() is the only way in: it calls
//   TriggerFall() (in 1.4.8 that reaction was inlined there instead), and everything after
//   the fall test - the TriggerFall() call, the fall sound and animation - sits behind the
//   game's own `ignoreFalling` debug flag. So the detour raises ignoreFalling for the
//   duration of the tick and puts it back afterwards.
//   That flag also skips every write of heightLastGrounded, the height the next landing is
//   measured from, which would stay at the height the cheat was switched on at: switch it
//   off lower down and the next landing trips you on the spot. So the detour also calls the
//   game's own ClearNextFall() first, which disarms that height (-1e6) - the fall test at
//   the top of Update() then never finds you in danger, and once the cheat is off the first
//   grounded tick takes the height afresh.
//   Remote players' trips arrive through PlayerNetworking -> ProcessRemoteFall(), which is
//   untouched, so applying this to every faller costs other players nothing.
//
// Jump Height Multiplier
//   PlayerJumper.LocalFixedUpdate() is inlined into PlayerMover.LocalFixedUpdate() (it has
//   no call sites of its own), so the jumper itself is not hookable. Instead the detour
//   sits on PlayerMover.LocalFixedUpdate(out float velY) and scales the returned velY,
//   which is the vertical velocity the caller applies to the rigidbody. It only scales on
//   ticks where PlayerJumper.jumpInQueue was set going in - sampled before the original,
//   which consumes it - so falling and normal vertical motion are left alone.
//   That impulse alone is not enough: the original reads rigidbody.linearVelocity.y back in
//   on *every* tick and re-clamps it to PlayerTunings.maxUpwardsVelocity, so a boosted jump
//   is clawed back to the ceiling on the very next tick and the height plateaus once the
//   multiplier passes maxUpwardsVelocity/jumpForce. So the detour also lifts that ceiling by
//   the same multiplier for the duration of each call and restores it afterwards. (Only when
//   scaling up - multipliers below 1 want a shorter jump, not a lower ceiling on everything
//   else.) The other clamp in there is a constant Mathf.Clamp(velY, -500, 500) sanity guard,
//   which only bites at extreme settings and is left alone.
//   Note this multiplies jump *velocity*; height rises with its square.

#pragma warning(disable : 4703)
#pragma warning(disable : 4996)

#include <cstring>
#include <string>
#include "NativePayload.h"
#include "il2cpp/il2cpp.h"

using namespace IL2CPP;

// =============================================================
// IL2CPP names
// =============================================================

const char *GAME_ASSEMBLY = "Assembly-CSharp";
const char *GAME_NAMESPACE = ""; // PlayerMover lives in the global namespace
const char *ENVIRO_ASSEMBLY = "Enviro3.Runtime";
const char *ENVIRO_NAMESPACE = "Enviro";

// Classes
const char *PLAYER_MOVER_CLASS = "PlayerMover";
const char *PLAYER_CHARACTER_CLASS = "PlayerCharacter";
const char *PLAYER_JUMPER_CLASS = "PlayerJumper";
const char *PLAYER_TUNINGS_CLASS = "PlayerTunings";
const char *PLAYER_FALLER_CLASS = "PlayerFaller";
const char *ENVIRO_TIME_MODULE_CLASS = "EnviroTimeModule";
const char *ENVIRO_TIME_CLASS = "EnviroTime";

// Methods
const char *GET_FORWARD_SPEED_METHOD = "GetForwardSpeed";
const char *LOCAL_FIXED_UPDATE_METHOD = "LocalFixedUpdate";
const char *UPDATE_METHOD = "Update";
const char *UPDATE_MODULE_METHOD = "UpdateModule";
const char *CLEAR_NEXT_FALL_METHOD = "ClearNextFall";

// Fields
const char *SETTINGS_FIELD = "Settings";            // EnviroTimeModule -> EnviroTime
const char *SEC_SERIAL_FIELD = "secSerial";         // EnviroTime
const char *MIN_SERIAL_FIELD = "minSerial";         // EnviroTime
const char *HOUR_SERIAL_FIELD = "hourSerial";       // EnviroTime
const char *IGNORE_FALLING_FIELD = "ignoreFalling"; // PlayerFaller
const char *PC_FIELD = "pc";                        // PlayerMover -> PlayerCharacter
const char *JUMPER_FIELD = "jumper";                // PlayerCharacter -> PlayerJumper
const char *JUMP_IN_QUEUE_FIELD = "jumpInQueue";    // PlayerJumper
const char *TUNINGS_FIELD = "tunings";              // PlayerCharacter -> PlayerTunings
const char *MAX_UPWARDS_VELOCITY_FIELD = "maxUpwardsVelocity"; // PlayerTunings

// Typedefs (il2cpp passes a hidden trailing const MethodInfo*)
typedef float (*GetForwardSpeed_t)(void *instance, const void *method);
typedef void (*UpdateModule_t)(void *instance, const void *method);
typedef void (*FallerUpdate_t)(void *instance, const void *method);
typedef void (*ClearNextFall_t)(void *instance, const void *method);
typedef void (*LocalFixedUpdate_t)(void *instance, float *velY, const void *method);

// The hour Always Day pins the world clock to.
const int NOON_HOUR = 12;

// =============================================================
// Cheat state (written by the exports, read by the detours)
// =============================================================

bool g_AlwaysDay = false;

bool g_MovementSpeedEnabled = false;
float g_MovementSpeedMultiplier = 1.0f;

bool g_NoTripping = false;

bool g_JumpHeightEnabled = false;
float g_JumpHeightMultiplier = 1.0f;

HOOK *get_forward_speed_hook = nullptr;
HOOK *update_module_hook = nullptr;
HOOK *faller_update_hook = nullptr;
HOOK *local_fixed_update_hook = nullptr;

// Why each cheat's hook is missing; set whenever the hook above is left null.
std::string g_AlwaysDayError;
std::string g_MovementSpeedError;
std::string g_JumpHeightError;
std::string g_NoTrippingError;

size_t g_SettingsOffset = 0;
size_t g_SecSerialOffset = 0;
size_t g_MinSerialOffset = 0;
size_t g_HourSerialOffset = 0;
bool g_TimeOffsetsResolved = false;

size_t g_IgnoreFallingOffset = 0;
ClearNextFall_t g_ClearNextFall = nullptr;
const METHOD *g_ClearNextFallMethod = nullptr;
bool g_IgnoreFallingResolved = false;

size_t g_PcOffset = 0;
size_t g_JumperOffset = 0;
size_t g_JumpInQueueOffset = 0;
size_t g_TuningsOffset = 0;
size_t g_MaxUpwardsVelocityOffset = 0;
bool g_JumpOffsetsResolved = false;

bool g_IsInitialized = false;

// =============================================================
// Detours
// =============================================================

/** Enviro's per-frame clock tick - rewind it to noon before it rebuilds the date. */
void Detour_UpdateModule(void *instance, const void *method)
{
    if (g_AlwaysDay && instance && g_TimeOffsetsResolved)
    {
        char *timeModule = static_cast<char *>(instance);
        char *settings = *reinterpret_cast<char **>(timeModule + g_SettingsOffset);
        if (settings)
        {
            *reinterpret_cast<int32_t *>(settings + g_SecSerialOffset) = 0;
            *reinterpret_cast<int32_t *>(settings + g_MinSerialOffset) = 0;
            *reinterpret_cast<int32_t *>(settings + g_HourSerialOffset) = NOON_HOUR;
        }
    }

    if (update_module_hook && update_module_hook->get_original<UpdateModule_t>())
    {
        update_module_hook->get_original<UpdateModule_t>()(instance, method);
    }
}

/** Local player's movement speed for the current movement mode. */
float Detour_GetForwardSpeed(void *instance, const void *method)
{
    float speed = 0.0f;

    if (get_forward_speed_hook && get_forward_speed_hook->get_original<GetForwardSpeed_t>())
    {
        speed = get_forward_speed_hook->get_original<GetForwardSpeed_t>()(instance, method);
    }

    if (g_MovementSpeedEnabled)
    {
        speed *= g_MovementSpeedMultiplier;
    }

    return speed;
}

/** Local player's per-tick movement step, which hands back the vertical velocity. */
void Detour_LocalFixedUpdate(void *instance, float *velY, const void *method)
{
    // The original consumes jumpInQueue, so sample it before handing over.
    bool jumping = false;
    // Raised for the duration of the call so the original does not clamp the ascent back
    // down to the stock ceiling on the ticks after the jump.
    float *maxUpwardsVelocity = nullptr;
    float previousMaxUpwardsVelocity = 0.0f;

    if (g_JumpHeightEnabled && instance && g_JumpOffsetsResolved)
    {
        char *playerCharacter = *reinterpret_cast<char **>(static_cast<char *>(instance) + g_PcOffset);
        if (playerCharacter)
        {
            char *jumper = *reinterpret_cast<char **>(playerCharacter + g_JumperOffset);
            if (jumper)
                jumping = *reinterpret_cast<bool *>(jumper + g_JumpInQueueOffset);

            char *tunings = *reinterpret_cast<char **>(playerCharacter + g_TuningsOffset);
            if (tunings && g_JumpHeightMultiplier > 1.0f)
            {
                maxUpwardsVelocity = reinterpret_cast<float *>(tunings + g_MaxUpwardsVelocityOffset);
                previousMaxUpwardsVelocity = *maxUpwardsVelocity;
                *maxUpwardsVelocity = previousMaxUpwardsVelocity * g_JumpHeightMultiplier;
            }
        }
    }

    if (local_fixed_update_hook && local_fixed_update_hook->get_original<LocalFixedUpdate_t>())
    {
        local_fixed_update_hook->get_original<LocalFixedUpdate_t>()(instance, velY, method);
    }

    if (maxUpwardsVelocity)
    {
        *maxUpwardsVelocity = previousMaxUpwardsVelocity;
    }

    if (jumping && velY)
    {
        *velY *= g_JumpHeightMultiplier;
    }
}

/** Per-player fall bookkeeping - disarm the next fall and raise the game's own ignoreFalling
 *  flag for this tick. */
void Detour_FallerUpdate(void *instance, const void *method)
{
    bool *ignoreFalling = nullptr;
    bool previous = false;

    if (g_NoTripping && instance && g_IgnoreFallingResolved)
    {
        g_ClearNextFall(instance, g_ClearNextFallMethod);

        ignoreFalling = reinterpret_cast<bool *>(static_cast<char *>(instance) + g_IgnoreFallingOffset);
        previous = *ignoreFalling;
        *ignoreFalling = true;
    }

    if (faller_update_hook && faller_update_hook->get_original<FallerUpdate_t>())
    {
        faller_update_hook->get_original<FallerUpdate_t>()(instance, method);
    }

    // Restore through the pointer rather than re-reading g_NoTripping, which the trainer
    // can flip on its own thread while the original is running.
    if (ignoreFalling)
    {
        *ignoreFalling = previous;
    }
}

// =============================================================
// Initialization
// =============================================================

/** The reason a cheat gives when names it needs are gone from this version of the game. */
std::string NotFound(const std::string &names)
{
    return "Not found in this version of the game: " + names;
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

/** Reads the EnviroTime field offsets and hooks the clock tick */
void InitializeAlwaysDay(MEMORY &memory)
{
    auto assembly = IL2CPP::Assembly(ENVIRO_ASSEMBLY);
    if (!assembly)
    {
        g_AlwaysDayError = NotFound(ENVIRO_ASSEMBLY);
        return;
    }

    auto ns = assembly->Namespace(ENVIRO_NAMESPACE);
    if (!ns)
    {
        g_AlwaysDayError = NotFound(ENVIRO_NAMESPACE);
        return;
    }

    std::string missing;
    auto timeModuleClass = FindClass(ns, ENVIRO_TIME_MODULE_CLASS, missing);
    auto timeClass = FindClass(ns, ENVIRO_TIME_CLASS, missing);
    auto settingsField = FindField(timeModuleClass, ENVIRO_TIME_MODULE_CLASS, SETTINGS_FIELD, missing);
    auto secField = FindField(timeClass, ENVIRO_TIME_CLASS, SEC_SERIAL_FIELD, missing);
    auto minField = FindField(timeClass, ENVIRO_TIME_CLASS, MIN_SERIAL_FIELD, missing);
    auto hourField = FindField(timeClass, ENVIRO_TIME_CLASS, HOUR_SERIAL_FIELD, missing);
    auto updateModule = FindMethod(timeModuleClass, ENVIRO_TIME_MODULE_CLASS, UPDATE_MODULE_METHOD, 0, missing);
    if (!missing.empty())
    {
        g_AlwaysDayError = NotFound(missing);
        return;
    }

    g_SettingsOffset = settingsField->Offset();
    g_SecSerialOffset = secField->Offset();
    g_MinSerialOffset = minField->Offset();
    g_HourSerialOffset = hourField->Offset();
    g_TimeOffsetsResolved = true;

    update_module_hook = updateModule->Hook<UpdateModule_t>(memory, Detour_UpdateModule);
    if (!update_module_hook || !update_module_hook->active)
    {
        g_AlwaysDayError = std::string("Failed to hook ") + ENVIRO_TIME_MODULE_CLASS + "." + UPDATE_MODULE_METHOD + ".";
        update_module_hook = nullptr;
        return;
    }

    gcm::Log() << "[+] Always Day ready.";
}

/** Hooks the local player's forward speed getter */
void InitializeMovementSpeed(MEMORY &memory)
{
    auto assembly = IL2CPP::Assembly(GAME_ASSEMBLY);
    if (!assembly)
    {
        g_MovementSpeedError = NotFound(GAME_ASSEMBLY);
        return;
    }

    auto ns = assembly->Namespace(GAME_NAMESPACE);
    if (!ns)
    {
        g_MovementSpeedError = NotFound("the global namespace");
        return;
    }

    std::string missing;
    auto moverClass = FindClass(ns, PLAYER_MOVER_CLASS, missing);
    auto getForwardSpeed = FindMethod(moverClass, PLAYER_MOVER_CLASS, GET_FORWARD_SPEED_METHOD, 0, missing);
    if (!missing.empty())
    {
        g_MovementSpeedError = NotFound(missing);
        return;
    }

    get_forward_speed_hook = getForwardSpeed->Hook<GetForwardSpeed_t>(memory, Detour_GetForwardSpeed);
    if (!get_forward_speed_hook || !get_forward_speed_hook->active)
    {
        g_MovementSpeedError = std::string("Failed to hook ") + PLAYER_MOVER_CLASS + "." + GET_FORWARD_SPEED_METHOD + ".";
        get_forward_speed_hook = nullptr;
        return;
    }

    gcm::Log() << "[+] Movement Speed Multiplier ready.";
}

/** Reads the jump-queue field chain and hooks the local player's movement step */
void InitializeJumpHeight(MEMORY &memory)
{
    auto assembly = IL2CPP::Assembly(GAME_ASSEMBLY);
    if (!assembly)
    {
        g_JumpHeightError = NotFound(GAME_ASSEMBLY);
        return;
    }

    auto ns = assembly->Namespace(GAME_NAMESPACE);
    if (!ns)
    {
        g_JumpHeightError = NotFound("the global namespace");
        return;
    }

    std::string missing;
    auto moverClass = FindClass(ns, PLAYER_MOVER_CLASS, missing);
    auto characterClass = FindClass(ns, PLAYER_CHARACTER_CLASS, missing);
    auto jumperClass = FindClass(ns, PLAYER_JUMPER_CLASS, missing);
    auto tuningsClass = FindClass(ns, PLAYER_TUNINGS_CLASS, missing);
    auto pcField = FindField(moverClass, PLAYER_MOVER_CLASS, PC_FIELD, missing);
    auto jumperField = FindField(characterClass, PLAYER_CHARACTER_CLASS, JUMPER_FIELD, missing);
    auto jumpInQueueField = FindField(jumperClass, PLAYER_JUMPER_CLASS, JUMP_IN_QUEUE_FIELD, missing);
    auto tuningsField = FindField(characterClass, PLAYER_CHARACTER_CLASS, TUNINGS_FIELD, missing);
    auto maxUpwardsVelocityField = FindField(tuningsClass, PLAYER_TUNINGS_CLASS, MAX_UPWARDS_VELOCITY_FIELD, missing);
    auto localFixedUpdate = FindMethod(moverClass, PLAYER_MOVER_CLASS, LOCAL_FIXED_UPDATE_METHOD, 1, missing);
    if (!missing.empty())
    {
        g_JumpHeightError = NotFound(missing);
        return;
    }

    g_PcOffset = pcField->Offset();
    g_JumperOffset = jumperField->Offset();
    g_JumpInQueueOffset = jumpInQueueField->Offset();
    g_TuningsOffset = tuningsField->Offset();
    g_MaxUpwardsVelocityOffset = maxUpwardsVelocityField->Offset();
    g_JumpOffsetsResolved = true;

    local_fixed_update_hook = localFixedUpdate->Hook<LocalFixedUpdate_t>(memory, Detour_LocalFixedUpdate);
    if (!local_fixed_update_hook || !local_fixed_update_hook->active)
    {
        g_JumpHeightError = std::string("Failed to hook ") + PLAYER_MOVER_CLASS + "." + LOCAL_FIXED_UPDATE_METHOD + ".";
        local_fixed_update_hook = nullptr;
        return;
    }

    gcm::Log() << "[+] Jump Height Multiplier ready.";
}

/** Reads the PlayerFaller debug flag offset and the fall reset, and hooks its per-frame tick */
void InitializeNoTripping(MEMORY &memory)
{
    auto assembly = IL2CPP::Assembly(GAME_ASSEMBLY);
    if (!assembly)
    {
        g_NoTrippingError = NotFound(GAME_ASSEMBLY);
        return;
    }

    auto ns = assembly->Namespace(GAME_NAMESPACE);
    if (!ns)
    {
        g_NoTrippingError = NotFound("the global namespace");
        return;
    }

    std::string missing;
    auto fallerClass = FindClass(ns, PLAYER_FALLER_CLASS, missing);
    auto ignoreFallingField = FindField(fallerClass, PLAYER_FALLER_CLASS, IGNORE_FALLING_FIELD, missing);
    auto fallerUpdate = FindMethod(fallerClass, PLAYER_FALLER_CLASS, UPDATE_METHOD, 0, missing);
    auto clearNextFall = FindMethod(fallerClass, PLAYER_FALLER_CLASS, CLEAR_NEXT_FALL_METHOD, 0, missing);
    if (!missing.empty())
    {
        g_NoTrippingError = NotFound(missing);
        return;
    }

    g_IgnoreFallingOffset = ignoreFallingField->Offset();
    g_ClearNextFall = clearNextFall->FindFunction<ClearNextFall_t>();
    g_ClearNextFallMethod = clearNextFall;
    g_IgnoreFallingResolved = true;

    faller_update_hook = fallerUpdate->Hook<FallerUpdate_t>(memory, Detour_FallerUpdate);
    if (!faller_update_hook || !faller_update_hook->active)
    {
        g_NoTrippingError = std::string("Failed to hook ") + PLAYER_FALLER_CLASS + "." + UPDATE_METHOD + ".";
        faller_update_hook = nullptr;
        return;
    }

    gcm::Log() << "[+] No Tripping ready.";
}

/** Initialize IL2CPP and install the hooks. Each cheat keeps its own reason for a missing hook,
 *  so one missing target does not take the other options down with it. */
bool InitializeIL2CPP(std::string &error)
{
    if (g_IsInitialized)
        return true;

    MEMORY memory;
    if (!IL2CPP::Initialize(memory))
    {
        error = "Failed to reach the game's IL2CPP runtime.";
        return false;
    }

    IL2CPP::Attach();

    InitializeAlwaysDay(memory);
    InitializeMovementSpeed(memory);
    InitializeJumpHeight(memory);
    InitializeNoTripping(memory);

    g_IsInitialized = true;
    gcm::Log() << "[+] IL2CPP initialization complete!";
    return true;
}

// =============================================================
// Exports (called by the trainer on remote threads; see NativePayload.h)
// =============================================================

/** Layout must match Trainer::MultiplierArgs in trainer.h */
struct MultiplierArgs
{
    bool enable;
    float multiplier;
};

extern "C" __declspec(dllexport) DWORD WINAPI ToggleAlwaysDay(LPVOID call)
{
    return gcm::Serve<bool>(call, [](bool enable) -> std::string
    {
        std::string error;
        if (!InitializeIL2CPP(error))
            return error;
        if (!update_module_hook)
            return g_AlwaysDayError;

        g_AlwaysDay = enable;
        gcm::Log() << "[+] Always Day: " << (g_AlwaysDay ? "ON" : "OFF");
        return gcm::kOk;
    });
}

extern "C" __declspec(dllexport) DWORD WINAPI SetMovementSpeedMultiplier(LPVOID call)
{
    return gcm::Serve<MultiplierArgs>(call, [](const MultiplierArgs &args) -> std::string
    {
        std::string error;
        if (!InitializeIL2CPP(error))
            return error;
        if (!get_forward_speed_hook)
            return g_MovementSpeedError;

        g_MovementSpeedMultiplier = args.multiplier;
        g_MovementSpeedEnabled = args.enable;
        gcm::Log() << "[+] Movement Speed Multiplier: " << (g_MovementSpeedEnabled ? "ON" : "OFF")
                   << " x" << g_MovementSpeedMultiplier;
        return gcm::kOk;
    });
}

extern "C" __declspec(dllexport) DWORD WINAPI SetJumpHeightMultiplier(LPVOID call)
{
    return gcm::Serve<MultiplierArgs>(call, [](const MultiplierArgs &args) -> std::string
    {
        std::string error;
        if (!InitializeIL2CPP(error))
            return error;
        if (!local_fixed_update_hook)
            return g_JumpHeightError;

        g_JumpHeightMultiplier = args.multiplier;
        g_JumpHeightEnabled = args.enable;
        gcm::Log() << "[+] Jump Height Multiplier: " << (g_JumpHeightEnabled ? "ON" : "OFF")
                   << " x" << g_JumpHeightMultiplier;
        return gcm::kOk;
    });
}

extern "C" __declspec(dllexport) DWORD WINAPI ToggleNoTripping(LPVOID call)
{
    return gcm::Serve<bool>(call, [](bool enable) -> std::string
    {
        std::string error;
        if (!InitializeIL2CPP(error))
            return error;
        if (!faller_update_hook)
            return g_NoTrippingError;

        g_NoTripping = enable;
        gcm::Log() << "[+] No Tripping: " << (g_NoTripping ? "ON" : "OFF");
        return gcm::kOk;
    });
}
