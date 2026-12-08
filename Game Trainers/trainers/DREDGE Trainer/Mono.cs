using UnityEngine;
using UnityEngine.Localization.Settings;
using UnityEngine.Localization;
using System;
using System.Reflection;
using System.Collections.Generic;
using System.Text;

public static partial class GCMInjection
{
    // Player.IsGodModeEnabled has a private setter.
    private static readonly PropertyInfo godModeProperty =
        typeof(Player).GetProperty("IsGodModeEnabled", BindingFlags.Public | BindingFlags.Instance);

    private static readonly FieldInfo freezeTimeField =
        typeof(TimeController).GetField("_freezeTime", BindingFlags.NonPublic | BindingFlags.Instance);

    // What the user asked for, which Tick() holds whenever a save is being played.
    private static bool godModeEnabled;
    private static bool freezeTimeEnabled;

    // The clock Freeze Time stopped, so letting go restarts only that one - not one the game's own
    // dialogue or finale has stopped.
    private static TimeController frozenClock;

    /// <summary>The Spawn Item list, as the main thread last read it.</summary>
    private static readonly Snapshot itemList = new Snapshot();

    /// <summary>Once per frame, on the game's main thread: holds the toggles.</summary>
    static partial void Tick()
    {
        if (!IsSaveLoaded())
        {
            return;
        }

        if (godModeEnabled)
        {
            HoldGodMode(true);
        }

        if (freezeTimeEnabled)
        {
            HoldFrozenTime();
        }
    }

    // ============================================================
    // Trainer entry points
    // ============================================================

    public static string SetGodMode(bool enabled)
    {
        return RunCheat(() =>
        {
            godModeEnabled = enabled;
            return IsSaveLoaded() ? HoldGodMode(enabled) : null;
        });
    }

    public static string SpawnItem(int index)
    {
        return RunCheat(() =>
        {
            if (!IsSaveLoaded())
            {
                return "Please load a save first.";
            }

            List<ItemData> allItems = GameManager.Instance.ItemManager.allItems;
            if (index < 0 || index >= allItems.Count)
            {
                return "Pick an item from the list.";
            }

            // Messages and other items that take no room in the hold are NonSpatialItemData, for which
            // CreateItem<SpatialItemInstance>() has no instance to give.
            SpatialItemInstance spatialItemInstance = GameManager.Instance.ItemManager.CreateItem<SpatialItemInstance>(allItems[index]);
            if (spatialItemInstance == null)
            {
                return "This item cannot be spawned.";
            }

            Vector3Int position;
            if (!GameManager.Instance.SaveData.Inventory.FindPositionForObject(spatialItemInstance.GetItemData<SpatialItemData>(), out position, 0, false))
            {
                return "There is no room in the cargo hold.";
            }

            GameManager.Instance.ItemManager.AddObjectToInventory(spatialItemInstance, position, true);
            return null;
        });
    }

    public static string AddFunds(float amount)
    {
        return RunCheat(() =>
        {
            if (!IsSaveLoaded())
            {
                return "Please load a save first.";
            }

            decimal decimalAmount = new decimal(amount);
            GameManager.Instance.AddFunds(decimalAmount);
            return null;
        });
    }

    public static string RepairAll()
    {
        return RunCheat(() =>
        {
            if (!IsSaveLoaded())
            {
                return "Please load a save first.";
            }

            GameManager.Instance.ItemManager.RepairAllItemDurability();
            GameManager.Instance.ItemManager.RepairHullDamage(true);
            return null;
        });
    }

    public static string RestockAll()
    {
        return RunCheat(() =>
        {
            if (!IsSaveLoaded())
            {
                return "Please load a save first.";
            }

            HarvestPOI[] POIs = UnityEngine.Object.FindObjectsOfType<HarvestPOI>();
            foreach (HarvestPOI harvest in POIs)
            {
                harvest.AddStock(harvest.MaxStock, true);
            }
            return null;
        });
    }

    public static string ClearWeather()
    {
        return RunCheat(() =>
        {
            if (!IsSaveLoaded())
            {
                return "Please load a save first.";
            }

            WeatherController weather = GameManager.Instance.WeatherController;
            weather.ChangeWeather("clear");
            return null;
        });
    }

    public static string FreezeTime(int freeze)
    {
        bool enabled = freeze != 0;
        return RunCheat(() =>
        {
            freezeTimeEnabled = enabled;
            if (enabled)
            {
                if (IsSaveLoaded())
                {
                    HoldFrozenTime();
                }
            }
            else
            {
                ReleaseFrozenTime();
            }
            return null;
        });
    }

    /// <summary>The Spawn Item list: one row per item, "index>name", named in the game's current language.</summary>
    public static string GetItemList()
    {
        return ReadFromGame(itemList, () =>
        {
            StringBuilder sb = new StringBuilder();
            int i = 0;
            foreach (ItemData itemData in GameManager.Instance.ItemManager.allItems)
            {
                string localizedString = LocalizationSettings.StringDatabase.GetLocalizedString(itemData.itemNameKey.TableReference, itemData.itemNameKey.TableEntryReference, null, FallbackBehavior.UseProjectSettings, Array.Empty<object>());
                sb.AppendLine(i.ToString() + ">" + localizedString);
                i++;
            }
            return sb.ToString();
        });
    }

    // ============================================================
    // Cheats
    // ============================================================

    /// <summary>
    /// The game's own debug switches: IsGodModeEnabled is what Player.Die() and the damage-threshold
    /// check both give way to, and IsImmuneModeEnabled is what keeps GridManager from putting damage
    /// on the cargo grid at all. Both live on the player's boat, which every save load builds anew,
    /// and the teleport ability switches immune mode off when it lands - so Tick() holds them. Null,
    /// or why they could not be set.
    /// </summary>
    private static string HoldGodMode(bool enabled)
    {
        Player player = GameManager.Instance.Player;
        if (player.IsGodModeEnabled != enabled)
        {
            MethodInfo setter = (godModeProperty != null) ? godModeProperty.GetSetMethod(true) : null;
            if (setter == null)
            {
                return "Player.IsGodModeEnabled was not found.";
            }
            setter.Invoke(player, new object[] { enabled });
        }

        if (player.IsImmuneModeEnabled != enabled)
        {
            player.IsImmuneModeEnabled = enabled;
        }
        return null;
    }

    /// <summary>
    /// TimeController's own freeze switch, which zeroes the time the clock advances each frame. Every
    /// save load brings a new TimeController, and the game's dialogue can switch it back off, so
    /// Tick() holds it. A clock the game has stopped itself - its dialogue and its finale both do -
    /// is left as it is, and only taken over once the game lets it run again.
    /// </summary>
    private static void HoldFrozenTime()
    {
        TimeController clock = GameManager.Instance.Time;
        if (clock != null && !IsFrozen(clock))
        {
            clock.ToggleFreezeTime(true);
            frozenClock = clock;
        }
    }

    /// <summary>TimeController._freezeTime, which the game only ever sets.</summary>
    private static bool IsFrozen(TimeController clock)
    {
        return freezeTimeField != null && (bool)freezeTimeField.GetValue(clock);
    }

    private static void ReleaseFrozenTime()
    {
        if (frozenClock != null && IsSaveLoaded() && GameManager.Instance.Time == frozenClock)
        {
            frozenClock.ToggleFreezeTime(false);
        }
        frozenClock = null;
    }

    /// <summary>
    /// Whether a save is being played. The player's boat is what says so: Player.Awake() registers
    /// it with the GameManager and its OnDisable() clears it again, so it is there only in the game
    /// scene. SaveData is no guide - the last save stays in memory after quitting to the title
    /// screen, where a cheat would quietly change a save that is no longer being played.
    /// </summary>
    private static bool IsSaveLoaded()
    {
        return GameManager.Instance != null && GameManager.Instance.Player != null;
    }
}
