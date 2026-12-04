// IL2CPP.cpp
// The payload injected into Shift At Midnight. Each export runs on a thread the trainer starts in the
// game and answers through SendResponse(): "OK", "OK:<reading>" for a read, or the reason it refused.
//
// None of those threads touch the game. A held value is recorded and applied every frame from a hook
// on FusionNetworkManager.Update, which lives for the whole session, menus included. A one-off action
// is queued for that same frame and its outcome waited for. Game methods are called through
// il2cpp_runtime_invoke, so a managed exception comes back as text rather than unwinding through here.
#pragma warning(disable : 4996)

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <mutex>
#include <string>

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

/// Item ids InventoryManager.Update switches on (its holdingIndex).
constexpr int kPistol = 2;
constexpr int kShotgun = 45;
constexpr int kFlamethrower = 50;
constexpr int kSmg = 55;
constexpr int kRevolver = 59;

/// ReloadSMG fills the magazine to this. Unlike the other guns it has no HUD icon per round to size
/// the magazine from.
constexpr int kSmgMagazine = 30;

/// ShelfManager.InitObjectQueue counts a product slot as full at this many.
constexpr int kProductsPerSlot = 4;

/// A predicted refusal, so a translations.json key.
const char *kGameNotRunning = "The game is not responding. Switch back to the game and try again.";

// ================================================================================================
// What the cheats read and write, resolved by name once
// ================================================================================================

struct Game
{
    // UnityEngine
    int cachedPtr = 0;                            // Object.m_CachedPtr: zero once destroyed
    const MethodInfo *findObjectsOfType = nullptr; // Object.FindObjectsOfType(Type)
    const MethodInfo *setActive = nullptr;         // GameObject.SetActive(bool)

    // Singletons: each a static <Instance>k__BackingField
    FieldInfo *clientPlayer = nullptr;
    FieldInfo *saveManager = nullptr;
    FieldInfo *storeManager = nullptr;
    FieldInfo *purchaseManager = nullptr;
    FieldInfo *transactionManager = nullptr;

    // ClientPlayer
    int playerMan = 0, fpsScript = 0, inventoryMan = 0;

    // PlayerManager
    int stamina = 0, maxStamina = 0;
    const MethodInfo *setHealth = nullptr; // set_health: a networked property
    void *rpcTakeDamage = nullptr;

    // FPSController
    int moveMultiplier = 0;

    // InventoryManager
    int curInventorySlot = 0, holdingIndex = 0, itemStorages = 0, itemStorages2 = 0;
    int pistolBulletIcons = 0, shotgunBulletIcons = 0, revolverBulletIcons = 0;

    // SaveManager
    int tokens = 0, money = 0, refreshes = 0;

    // StoreManager / PurchaseManager
    const MethodInfo *setTokenBalance = nullptr;  // StoreManager.Rpc_SetTokenBalance(int)
    const MethodInfo *loadTotalBalance = nullptr; // PurchaseManager.LoadTotalBalance()
    const MethodInfo *setRefreshes = nullptr;     // PurchaseManager.Rpc_SetRefreshesForAllClients(int)

    // Personal funds: the player's own wallet, apart from the store's money
    FieldInfo *eodValues = nullptr;               // EODReportValues.Instance
    int personalFunds = 0;                        // EODReportValues.personalFunds
    const MethodInfo *setPersonalFunds = nullptr; // static SaveManager.set_PersonalFunds(int)

    // TransactionManager / StoreBrowseBehaviour
    int transactionInProgress = 0, curNpcScript = 0, isDoppelganger = 0;

    // Car / DialogueInteractable
    Il2CppObject *carType = nullptr;
    int carNpc = 0;         // Car.npc: the driver's DialogueInteractable
    int carFaded = 0;       // Car.alreadyFaded: set as the car fades out on leaving
    int pathfindScript = 0; // DialogueInteractable.pathfindScript: the driver's StoreBrowseBehaviour

    // RestockShelf / ShelfManager / ShelfItemManager / List<T>
    Il2CppObject *restockShelfType = nullptr;
    int shelfMan = 0, shelfItemManagers = 0, products = 0, listSize = 0;
    const MethodInfo *addItem = nullptr;     // ShelfItemManager.Rpc_CMD_AddItem(bool)
    const MethodInfo *recalculate = nullptr; // RestockShelf.Rpc_CMD_RecalculateProducts()

    // Spill / Moppable / Trash
    Il2CppObject *spillType = nullptr;
    Il2CppObject *moppableType = nullptr;
    Il2CppObject *trashType = nullptr;
    const MethodInfo *cleanSpill = nullptr;    // Spill.RequestClean()
    const MethodInfo *cleanMoppable = nullptr; // Moppable.RequestClean()
    int targetForPet = 0;
    const MethodInfo *deleteTrash = nullptr;  // Trash.Delete()

    // The frame hook
    void *networkUpdate = nullptr; // FusionNetworkManager.Update()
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

    /// paramType tells apart overloads with the same count, such as FindObjectsOfType(Type) from
    /// FindObjectsOfType<T>(bool).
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

    /// The class of a field's declared type, e.g. List<Transform> for a List<Transform> field.
    Il2CppClass *fieldClass(FieldInfo *found)
    {
        return found ? API::il2cpp_type_get_class_or_element_class(API::il2cpp_field_get_type(found)) : nullptr;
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
    const char *game = "Assembly-CSharp";

    Il2CppClass *object = r.type(unity, "UnityEngine", "Object");
    Il2CppClass *gameObject = r.type(unity, "UnityEngine", "GameObject");
    g.cachedPtr = r.offset(object, "m_CachedPtr");
    g.findObjectsOfType = r.method(object, "FindObjectsOfType", 1, "System.Type");
    g.setActive = r.method(gameObject, "SetActive", 1);

    Il2CppClass *clientPlayer = r.type(game, "", "ClientPlayer");
    g.clientPlayer = r.field(clientPlayer, "<Instance>k__BackingField");
    g.playerMan = r.offset(clientPlayer, "playerMan");
    g.fpsScript = r.offset(clientPlayer, "fpsScript");
    g.inventoryMan = r.offset(clientPlayer, "inventoryMan");

    Il2CppClass *playerManager = r.type(game, "", "PlayerManager");
    g.stamina = r.offset(playerManager, "stamina");
    g.maxStamina = r.offset(playerManager, "maxStamina");
    g.setHealth = r.method(playerManager, "set_health", 1);
    g.rpcTakeDamage = r.code(playerManager, "Rpc_TakeDamage", 3);

    Il2CppClass *fpsController = r.type(game, "", "FPSController");
    g.moveMultiplier = r.offset(fpsController, "moveMultiplier");

    Il2CppClass *inventoryManager = r.type(game, "", "InventoryManager");
    g.curInventorySlot = r.offset(inventoryManager, "curInventorySlot");
    g.holdingIndex = r.offset(inventoryManager, "holdingIndex");
    g.itemStorages = r.offset(inventoryManager, "itemStorages");
    g.itemStorages2 = r.offset(inventoryManager, "itemStorages2");
    g.pistolBulletIcons = r.offset(inventoryManager, "pistolBulletIcons");
    g.shotgunBulletIcons = r.offset(inventoryManager, "shotgunBulletIcons");
    g.revolverBulletIcons = r.offset(inventoryManager, "revolverBulletIcons");

    Il2CppClass *saveManager = r.type(game, "", "SaveManager");
    g.saveManager = r.field(saveManager, "<Instance>k__BackingField");
    g.tokens = r.offset(saveManager, "tokens");
    g.money = r.offset(saveManager, "money");
    g.refreshes = r.offset(saveManager, "refreshes");
    g.setPersonalFunds = r.method(saveManager, "set_PersonalFunds", 1);

    Il2CppClass *eodValues = r.type(game, "", "EODReportValues");
    g.eodValues = r.field(eodValues, "<Instance>k__BackingField");
    g.personalFunds = r.offset(eodValues, "personalFunds");

    Il2CppClass *storeManager = r.type(game, "", "StoreManager");
    g.storeManager = r.field(storeManager, "<Instance>k__BackingField");
    g.setTokenBalance = r.method(storeManager, "Rpc_SetTokenBalance", 1);

    Il2CppClass *purchaseManager = r.type(game, "", "PurchaseManager");
    g.purchaseManager = r.field(purchaseManager, "<Instance>k__BackingField");
    g.loadTotalBalance = r.method(purchaseManager, "LoadTotalBalance", 0);
    g.setRefreshes = r.method(purchaseManager, "Rpc_SetRefreshesForAllClients", 1);

    Il2CppClass *transactionManager = r.type(game, "", "TransactionManager");
    g.transactionManager = r.field(transactionManager, "<Instance>k__BackingField");
    g.transactionInProgress = r.offset(transactionManager, "transactionInProgress");
    g.curNpcScript = r.offset(transactionManager, "curNpcScript");

    Il2CppClass *customer = r.type(game, "", "StoreBrowseBehaviour");
    g.isDoppelganger = r.offset(customer, "isDoppelganger");

    Il2CppClass *car = r.type(game, "", "Car");
    g.carType = r.typeObject(car);
    g.carNpc = r.offset(car, "npc");
    g.carFaded = r.offset(car, "alreadyFaded");

    Il2CppClass *dialogue = r.type(game, "", "DialogueInteractable");
    g.pathfindScript = r.offset(dialogue, "pathfindScript");

    Il2CppClass *restockShelf = r.type(game, "", "RestockShelf");
    g.restockShelfType = r.typeObject(restockShelf);
    g.shelfMan = r.offset(restockShelf, "shelfMan");
    g.recalculate = r.method(restockShelf, "Rpc_CMD_RecalculateProducts", 0);

    Il2CppClass *shelfManager = r.type(game, "", "ShelfManager");
    g.shelfItemManagers = r.offset(shelfManager, "shelfItemManagers");

    Il2CppClass *shelfItemManager = r.type(game, "", "ShelfItemManager");
    FieldInfo *products = r.field(shelfItemManager, "products");
    g.products = products ? static_cast<int>(API::il2cpp_field_get_offset(products)) : 0;
    g.listSize = r.offset(r.fieldClass(products), "_size");
    g.addItem = r.method(shelfItemManager, "Rpc_CMD_AddItem", 1);

    Il2CppClass *spill = r.type(game, "", "Spill");
    g.spillType = r.typeObject(spill);
    g.cleanSpill = r.method(spill, "RequestClean", 0);

    Il2CppClass *moppable = r.type(game, "", "Moppable");
    g.moppableType = r.typeObject(moppable);
    g.cleanMoppable = r.method(moppable, "RequestClean", 0);

    Il2CppClass *trash = r.type(game, "", "Trash");
    g.trashType = r.typeObject(trash);
    g.targetForPet = r.offset(trash, "targetForPet");
    g.deleteTrash = r.method(trash, "Delete", 0);

    Il2CppClass *networkManager = r.type(game, "", "FusionNetworkManager");
    g.networkUpdate = r.code(networkManager, "Update", 0);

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

/// A Unity object whose native side still exists. A destroyed one keeps its managed shell, which C#
/// compares equal to null.
bool Alive(void *object)
{
    return object && At<void *>(object, g.cachedPtr) != nullptr;
}

/// A singleton's Instance, or null while the scene that owns it is not loaded.
void *Instance(FieldInfo *field)
{
    void *value = nullptr;
    API::il2cpp_field_static_get_value(field, &value);
    return Alive(value) ? value : nullptr;
}

/// A field holding a Unity object, or null when the owner is null or the object is gone.
void *Child(void *object, int offset)
{
    void *child = object ? At<void *>(object, offset) : nullptr;
    return Alive(child) ? child : nullptr;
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

/// Every active object with the component the type names.
bool FindAll(Il2CppObject *type, Il2CppArray *&found, std::string &error)
{
    void *params[] = {type};
    Il2CppObject *result = nullptr;
    if (!Invoke(g.findObjectsOfType, nullptr, params, error, &result))
        return false;
    found = reinterpret_cast<Il2CppArray *>(result);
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

// ================================================================================================
// What the trainer asked for. Written by the export threads, read by the game's main thread.
// ================================================================================================

struct Hold
{
    std::atomic<bool> on{false};
    std::atomic<int> i{0};
    std::atomic<float> f{0.0f};
};

Hold g_stamina, g_health, g_tokens, g_balance, g_refreshes, g_funds, g_ammo, g_speed;

/// Switching the speed off puts the game's own multiplier back once, on the next frame with a player.
std::atomic<bool> g_speedRestore{false};

/// The local player's PlayerManager as of the last frame, for the damage hook to recognise.
std::atomic<void *> g_localPlayer{nullptr};

/// The customers as the main thread last saw them; ReadCustomers answers with these. Ordered so the
/// larger of two is the one worth showing.
enum Customer
{
    NoCustomer = 0,
    NotDoppelganger = 1,
    Doppelganger = 2,
};
std::atomic<int> g_counterCustomer{NoCustomer};
std::atomic<int> g_carCustomer{NoCustomer};

// ================================================================================================
// Held values, applied every frame
// ================================================================================================

void HoldStamina(void *player)
{
    if (g_stamina.on && player)
        At<float>(player, g.stamina) = At<float>(player, g.maxStamina);
}

void HoldHealth(void *player)
{
    if (!g_health.on || !player)
        return;

    float value = g_health.f;
    void *params[] = {&value};
    std::string error;
    if (!Invoke(g.setHealth, player, params, error))
        Log(error);
}

void HoldSpeed(void *fps)
{
    if (!fps)
        return;

    if (g_speed.on)
        At<float>(fps, g.moveMultiplier) = g_speed.f;
    else if (g_speedRestore.exchange(false))
        At<float>(fps, g.moveMultiplier) = 1.0f;
}

/// Hides the icons past the rounds left, as firing does, so the HUD matches the count it is given.
void ShowRounds(Il2CppArray *icons, int rounds)
{
    std::string error;
    for (int i = 0; i < Length(icons); ++i)
    {
        void *icon = Items<void *>(icons)[i];
        if (!Alive(icon))
            continue;
        bool active = i < rounds;
        void *params[] = {&active};
        if (!Invoke(g.setActive, icon, params, error))
            Log(error);
    }
}

/// A gun whose HUD shows one icon per round: the icon count is its magazine size. Firing indexes the
/// icons by the rounds left, so a magazine above that size would throw on the next shot.
void HoldMagazine(int &magazine, Il2CppArray *icons, int value)
{
    const int size = Length(icons);
    const int rounds = value < size ? value : size;
    if (size == 0 || magazine == rounds)
        return;

    magazine = rounds;
    ShowRounds(icons, rounds);
}

void HoldAmmo(void *inventory)
{
    if (!g_ammo.on || !inventory)
        return;

    const int slot = At<int>(inventory, g.curInventorySlot);
    Il2CppArray *magazines = At<Il2CppArray *>(inventory, g.itemStorages);
    Il2CppArray *reserves = At<Il2CppArray *>(inventory, g.itemStorages2);
    if (slot < 0 || slot >= Length(magazines))
        return;

    int &magazine = Items<int>(magazines)[slot];
    int *reserve = slot < Length(reserves) ? &Items<int>(reserves)[slot] : nullptr;
    const int value = g_ammo.i;

    switch (At<int>(inventory, g.holdingIndex))
    {
    case kPistol:
        HoldMagazine(magazine, At<Il2CppArray *>(inventory, g.pistolBulletIcons), value);
        break;
    case kRevolver:
        HoldMagazine(magazine, At<Il2CppArray *>(inventory, g.revolverBulletIcons), value);
        break;
    case kShotgun:
        HoldMagazine(magazine, At<Il2CppArray *>(inventory, g.shotgunBulletIcons), value);
        if (reserve)
            *reserve = value;
        break;
    case kSmg:
        magazine = value < kSmgMagazine ? value : kSmgMagazine;
        if (reserve)
            *reserve = value;
        break;
    case kFlamethrower:
        magazine = value;
        break;
    default:
        break;
    }
}

/// A count kept on SaveManager that the game sets through an RPC on another singleton, the RPC that
/// also redraws it on screen. The field is written as well, for a client the RPC refuses.
void HoldSaveCount(Hold &hold, int field, FieldInfo *owner, const MethodInfo *rpc)
{
    if (!hold.on)
        return;

    void *save = Instance(g.saveManager);
    int value = hold.i;
    if (!save || At<int>(save, field) == value)
        return;

    if (void *self = Instance(owner))
    {
        void *params[] = {&value};
        std::string error;
        if (!Invoke(rpc, self, params, error))
            Log(error);
    }
    At<int>(save, field) = value;
}

/// StoreManager.Rpc_SetTokenBalance sets SaveManager.tokens and redraws both token counters.
void HoldTokens()
{
    HoldSaveCount(g_tokens, g.tokens, g.storeManager, g.setTokenBalance);
}

/// PurchaseManager.Rpc_SetRefreshesForAllClients sets SaveManager.refreshes - what TryRefresh spends
/// from - and redraws the shop's refresh counter.
void HoldRefreshes()
{
    HoldSaveCount(g_refreshes, g.refreshes, g.purchaseManager, g.setRefreshes);
}

/// EODReportValues.personalFunds is the wallet the story events charge the vet bills to, and the one
/// the funds counter ticks toward. SaveManager.PersonalFunds is its copy in the save slot, written
/// here as StoryModeManager.ChangeMoney writes it, so loading the save keeps the held value.
void HoldPersonalFunds()
{
    if (!g_funds.on)
        return;

    void *values = Instance(g.eodValues);
    int value = g_funds.i;
    if (!values || At<int>(values, g.personalFunds) == value)
        return;

    At<int>(values, g.personalFunds) = value;

    void *params[] = {&value};
    std::string error;
    if (!Invoke(g.setPersonalFunds, nullptr, params, error))
        Log(error);
}

/// SaveManager.money is what the shop computer shows as its balance and spends from.
void HoldBalance()
{
    if (!g_balance.on)
        return;

    void *save = Instance(g.saveManager);
    const float value = g_balance.f;
    if (!save || At<float>(save, g.money) == value)
        return;

    At<float>(save, g.money) = value;
    if (void *shop = Instance(g.purchaseManager))
    {
        std::string error;
        if (!Invoke(g.loadTotalBalance, shop, nullptr, error))
            Log(error);
    }
}

int Judge(void *customer)
{
    return At<bool>(customer, g.isDoppelganger) ? Doppelganger : NotDoppelganger;
}

/// The transaction's customer, the same one Rpc_CompleteTransaction checks isDoppelganger on. It is
/// set when a customer reaches the register; it stays set after the transaction, so the flag that a
/// transaction is open decides whether anyone is still there.
int CounterCustomer()
{
    void *transactions = Instance(g.transactionManager);
    if (!transactions || !At<bool>(transactions, g.transactionInProgress))
        return NoCustomer;

    void *customer = Child(transactions, g.curNpcScript);
    return customer ? Judge(customer) : NoCustomer;
}

/// The driver of every car still there, the same flag Car.Rpc_CarDone checks on car.npc. There is
/// no singleton for the car at the pump - Car.Instance is only set on a car marked for it - so the
/// cars are looked up; a car counts until it starts fading out on its way off. Of several, the
/// worst reading wins, so a doppelganger in any of them shows.
int CarCustomer()
{
    Il2CppArray *cars = nullptr;
    std::string error;
    if (!FindAll(g.carType, cars, error))
    {
        Log(error);
        return NoCustomer;
    }

    int worst = NoCustomer;
    for (int i = 0; i < Length(cars); ++i)
    {
        void *car = Items<void *>(cars)[i];
        if (!Alive(car) || At<bool>(car, g.carFaded))
            continue;

        void *driver = Child(Child(car, g.carNpc), g.pathfindScript);
        if (!driver)
            continue;

        const int reading = Judge(driver);
        worst = reading > worst ? reading : worst;
    }
    return worst;
}

/// The counter is a few field reads, so it is read every frame. Finding the cars searches the scene,
/// so that is done four times a second - twice as often as the trainer asks.
void PublishCustomers()
{
    g_counterCustomer = CounterCustomer();

    static ULONGLONG lastCarSearch = 0;
    const ULONGLONG now = GetTickCount64();
    if (now - lastCarSearch >= 250)
    {
        lastCarSearch = now;
        g_carCustomer = CarCustomer();
    }
}

// ================================================================================================
// One-off actions, run on the next frame while the export waits
// ================================================================================================

/// Rpc_CMD_AddItem is what stocking a product by hand calls. Every active shelf is found directly
/// rather than through Shelves.restockShelves, a list set up in the editor that nothing guarantees is
/// complete; a shelf not yet unlocked is inactive, so it is not found. The shelf flagged tutorialShelf
/// is filled like the rest: the flag only has it poll CheckIfFullTutorial until it is full, and it
/// stays a working shelf after the tutorial.
std::string DoRestock()
{
    Il2CppArray *restockShelves = nullptr;
    std::string error;
    if (!FindAll(g.restockShelfType, restockShelves, error))
        return error;
    if (Length(restockShelves) == 0)
        return "Please start a shift first.";

    int added = 0;

    for (int s = 0; s < Length(restockShelves); ++s)
    {
        void *restockShelf = Items<void *>(restockShelves)[s];
        if (!Alive(restockShelf))
            continue;

        void *shelfManager = Child(restockShelf, g.shelfMan);
        if (!shelfManager)
            continue;

        Il2CppArray *slots = At<Il2CppArray *>(shelfManager, g.shelfItemManagers);
        const int before = added;

        for (int i = 0; i < Length(slots); ++i)
        {
            void *slot = Items<void *>(slots)[i];
            void *products = Alive(slot) ? At<void *>(slot, g.products) : nullptr;
            if (!products)
                continue;

            for (int count = At<int>(products, g.listSize); count < kProductsPerSlot; ++count)
            {
                bool autoSort = true;
                void *params[] = {&autoSort};
                if (!Invoke(g.addItem, slot, params, error))
                    return error;
                ++added;
            }
        }

        // The shelf's own fill bar, which sums its slots.
        if (added != before && !Invoke(g.recalculate, restockShelf, nullptr, error))
            return error;
    }

    return added > 0 ? "OK" : "The shelves are already full.";
}

/// Mops every mess the mop can: InventoryManager.CleanSpill takes either a Spill or a Moppable and
/// calls RequestClean on it, so both are cleaned the same way here. That is blood, the bathroom
/// stains, and roaches - a roach is a Moppable too, and mopping one is how the game kills it.
std::string DoCleanFloorMesses()
{
    Il2CppArray *spills = nullptr;
    Il2CppArray *moppables = nullptr;
    std::string error;
    if (!FindAll(g.spillType, spills, error) || !FindAll(g.moppableType, moppables, error))
        return error;

    int cleaned = 0;
    for (int i = 0; i < Length(spills); ++i)
    {
        void *spill = Items<void *>(spills)[i];
        if (!Alive(spill))
            continue;
        if (!Invoke(g.cleanSpill, spill, nullptr, error))
            return error;
        ++cleaned;
    }

    for (int i = 0; i < Length(moppables); ++i)
    {
        void *mess = Items<void *>(moppables)[i];
        if (!Alive(mess))
            continue;
        if (!Invoke(g.cleanMoppable, mess, nullptr, error))
            return error;
        ++cleaned;
    }

    return cleaned > 0 ? "OK" : "There is nothing to clean.";
}

/// A kill scatters flesh as Trash marked for the pet to eat - the game keeps them in its allFlesh
/// list. Delete is what Trash calls on itself once picked up.
std::string DoCleanLimbs()
{
    Il2CppArray *trash = nullptr;
    std::string error;
    if (!FindAll(g.trashType, trash, error))
        return error;

    int cleaned = 0;
    for (int i = 0; i < Length(trash); ++i)
    {
        void *piece = Items<void *>(trash)[i];
        if (!Alive(piece) || !At<bool>(piece, g.targetForPet))
            continue;
        if (!Invoke(g.deleteTrash, piece, nullptr, error))
            return error;
        ++cleaned;
    }

    return cleaned > 0 ? "OK" : "There are no limbs to clean.";
}

enum class Action
{
    Restock,
    CleanFloorMesses,
    CleanLimbs,
};

enum ActionState
{
    Idle,
    Pending,
    Running,
    Done,
};

std::mutex g_actionLock; // one export waits on the main thread at a time
std::atomic<int> g_actionState{Idle};
Action g_action = Action::Restock;
std::string g_actionResult;
HANDLE g_actionDone = nullptr;

std::string Perform(Action action)
{
    switch (action)
    {
    case Action::Restock:
        return DoRestock();
    case Action::CleanFloorMesses:
        return DoCleanFloorMesses();
    case Action::CleanLimbs:
        return DoCleanLimbs();
    }
    return "Unknown action.";
}

/// Called from the frame hook: runs a queued action, if there is one.
void RunPendingAction()
{
    int pending = Pending;
    if (!g_actionState.compare_exchange_strong(pending, Running))
        return;

    g_actionResult = Perform(g_action);
    g_actionState = Done;
    SetEvent(g_actionDone);
}

/// Queues the action for the next frame and waits for its result. A game that has stopped running
/// frames - one left in the background with Run In Background off - never takes it, so after a few
/// seconds the request is withdrawn and refused, rather than firing later out of nowhere.
std::string RunOnMainThread(Action action)
{
    std::lock_guard<std::mutex> lock(g_actionLock);

    ResetEvent(g_actionDone);
    g_action = action;
    g_actionState = Pending;

    if (WaitForSingleObject(g_actionDone, 4000) != WAIT_OBJECT_0)
    {
        int pending = Pending;
        if (g_actionState.compare_exchange_strong(pending, Idle))
            return kGameNotRunning;

        // The frame took it as the wait ran out, so it is running now and will finish.
        WaitForSingleObject(g_actionDone, INFINITE);
    }

    std::string result = g_actionResult;
    g_actionState = Idle;
    return result;
}

// ================================================================================================
// Hooks
// ================================================================================================

typedef void (*Update_t)(void *self, const MethodInfo *method);
Update_t g_originalUpdate = nullptr;

typedef void (*RpcTakeDamage_t)(void *self, float damage, bool significantAnim, void *type, const MethodInfo *method);
RpcTakeDamage_t g_originalTakeDamage = nullptr;

/// Everything the cheats do to the game happens here, on the main thread, after the original Update.
void Detour_NetworkUpdate(void *self, const MethodInfo *method)
{
    g_originalUpdate(self, method);

    void *client = Instance(g.clientPlayer);
    void *player = Child(client, g.playerMan);
    g_localPlayer = player;

    HoldStamina(player);
    HoldHealth(player);
    HoldSpeed(Child(client, g.fpsScript));
    HoldAmmo(Child(client, g.inventoryMan));
    HoldTokens();
    HoldRefreshes();
    HoldPersonalFunds();
    HoldBalance();
    PublishCustomers();
    RunPendingAction();
}

/// With Set Health on, a hit on the local player still lands - the enemy attacks, the flinch plays -
/// but takes nothing off, so a blow bigger than the held value cannot down the player between frames.
void Detour_RpcTakeDamage(void *self, float damage, bool significantAnim, void *type, const MethodInfo *method)
{
    if (g_health.on && self == g_localPlayer.load())
        damage = 0.0f;
    g_originalTakeDamage(self, damage, significantAnim, type, method);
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
bool g_damageHooked = false;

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

    if (!g_actionDone)
        g_actionDone = CreateEventA(nullptr, FALSE, FALSE, nullptr);
    if (!g_actionDone)
    {
        error = "Failed to create the action event.";
        return false;
    }

    const MH_STATUS status = MH_Initialize();
    if (status != MH_OK && status != MH_ERROR_ALREADY_INITIALIZED)
    {
        error = std::string("Failed to initialize MinHook: ") + MH_StatusToString(status);
        return false;
    }

    // The damage hook reads what the frame hook publishes, so it goes in first.
    if (!Hook(g.rpcTakeDamage, reinterpret_cast<void *>(&Detour_RpcTakeDamage),
              reinterpret_cast<void **>(&g_originalTakeDamage), g_damageHooked, "PlayerManager.Rpc_TakeDamage", error) ||
        !Hook(g.networkUpdate, reinterpret_cast<void *>(&Detour_NetworkUpdate),
              reinterpret_cast<void **>(&g_originalUpdate), g_updateHooked, "FusionNetworkManager.Update", error))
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
/// The shape of every export: copy the arguments before the trainer frees them, make sure the hooks
/// are in, then answer with what body says.
template <class Body>
DWORD Answer(LPVOID param, Body body)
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

    reply = body(args);
    SendResponse(reply.c_str());
    return 1;
}

/// A held value takes effect on the next frame; the value is stored before the switch, so that frame
/// never sees the switch with an old value.
std::string Set(Hold &hold, const CheatArgs &args, int i, float f)
{
    hold.i = i;
    hold.f = f;
    hold.on = args.enable != 0;
    return "OK";
}
} // namespace

extern "C" __declspec(dllexport) DWORD WINAPI InfiniteStamina(LPVOID param)
{
    return Answer(param, [](const CheatArgs &a) { return Set(g_stamina, a, 0, 0.0f); });
}

extern "C" __declspec(dllexport) DWORD WINAPI SetHealth(LPVOID param)
{
    return Answer(param, [](const CheatArgs &a) { return Set(g_health, a, a.i, static_cast<float>(a.i)); });
}

extern "C" __declspec(dllexport) DWORD WINAPI SetTokens(LPVOID param)
{
    return Answer(param, [](const CheatArgs &a) { return Set(g_tokens, a, a.i, 0.0f); });
}

extern "C" __declspec(dllexport) DWORD WINAPI SetShopRefreshes(LPVOID param)
{
    return Answer(param, [](const CheatArgs &a) { return Set(g_refreshes, a, a.i, 0.0f); });
}

extern "C" __declspec(dllexport) DWORD WINAPI SetPersonalFunds(LPVOID param)
{
    return Answer(param, [](const CheatArgs &a) { return Set(g_funds, a, a.i, 0.0f); });
}

extern "C" __declspec(dllexport) DWORD WINAPI SetStoreBalance(LPVOID param)
{
    return Answer(param, [](const CheatArgs &a) { return Set(g_balance, a, a.i, static_cast<float>(a.i)); });
}

extern "C" __declspec(dllexport) DWORD WINAPI SetAmmo(LPVOID param)
{
    return Answer(param, [](const CheatArgs &a) { return Set(g_ammo, a, a.i, 0.0f); });
}

extern "C" __declspec(dllexport) DWORD WINAPI SetMovementSpeed(LPVOID param)
{
    return Answer(param, [](const CheatArgs &a)
                  {
                      if (!a.enable)
                          g_speedRestore = true;
                      return Set(g_speed, a, 0, a.f); });
}

extern "C" __declspec(dllexport) DWORD WINAPI InstantRestock(LPVOID param)
{
    return Answer(param, [](const CheatArgs &) { return RunOnMainThread(Action::Restock); });
}

extern "C" __declspec(dllexport) DWORD WINAPI CleanFloorMesses(LPVOID param)
{
    return Answer(param, [](const CheatArgs &) { return RunOnMainThread(Action::CleanFloorMesses); });
}

extern "C" __declspec(dllexport) DWORD WINAPI CleanLimbs(LPVOID param)
{
    return Answer(param, [](const CheatArgs &) { return RunOnMainThread(Action::CleanLimbs); });
}

/// "OK:<counter>,<car>", from what the main thread last published, so a read never waits on the game.
extern "C" __declspec(dllexport) DWORD WINAPI ReadCustomers(LPVOID param)
{
    return Answer(param, [](const CheatArgs &)
                  { return "OK:" + std::to_string(g_counterCustomer.load()) + "," + std::to_string(g_carCustomer.load()); });
}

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
