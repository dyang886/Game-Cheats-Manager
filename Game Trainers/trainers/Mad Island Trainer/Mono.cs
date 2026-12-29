using System;
using System.Collections.Generic;
using System.Reflection;
using UnityEngine;

public static partial class GCMInjection
{
    // What the user asked for, which Tick() and LateTick() hold whenever a save is being played.
    private static bool godModeEnabled;
    private static bool healthEnabled;
    private static double health;
    private static bool maxFoodEnabled;
    private static bool maxWaterEnabled;
    private static bool speedEnabled;
    private static float speedMultiplier = 1f;
    private static bool damageEnabled;
    private static float damageMultiplier = 1f;
    private static bool durabilityEnabled;
    private static bool freeCraftingEnabled;

    private static ManagersScript managers;

    /// <summary>Once per frame, on the game's main thread: holds the toggles.</summary>
    static partial void Tick()
    {
        ManagersScript mn = LoadedGame();
        if (mn == null)
            return;

        if (godModeEnabled)
            HoldGodMode(mn);

        if (healthEnabled)
            HoldHealth(mn);

        if (maxFoodEnabled || maxWaterEnabled)
            HoldFoodAndWater(mn);

        if (speedEnabled)
            HoldSpeed(mn);

        if (damageEnabled)
            powerDebuff.Hold(mn, damageMultiplier);

        if (durabilityEnabled)
            HoldDurability(mn);
    }

    /// <summary>
    /// After the frame's own updates and coroutines. God Mode is held here too, because a dodge or a
    /// cutscene that ended this frame has just cleared it and the next hit can come from the physics
    /// step, before Tick(). Free Crafting is held only here, once the game has filled its list.
    /// </summary>
    static partial void LateTick()
    {
        ManagersScript mn = LoadedGame();
        if (mn == null)
            return;

        if (godModeEnabled)
            HoldGodMode(mn);

        if (freeCraftingEnabled)
            HoldFreeCrafting(mn);
    }

    // ============================================================
    // Trainer entry points
    // ============================================================

    public static string SetGodMode(bool enabled)
    {
        return RunCheat(() =>
        {
            godModeEnabled = enabled;
            if (!enabled)
                ReleaseGodMode();
            return null;
        });
    }

    public static string SetHealth(bool enabled, int value)
    {
        return RunCheat(() =>
        {
            healthEnabled = enabled;
            health = value;
            return null;
        });
    }

    public static string SetMaxFood(bool enabled)
    {
        return RunCheat(() =>
        {
            maxFoodEnabled = enabled;
            return null;
        });
    }

    public static string SetMaxWater(bool enabled)
    {
        return RunCheat(() =>
        {
            maxWaterEnabled = enabled;
            return null;
        });
    }

    public static string SetSpeedMultiplier(bool enabled, float multiplier)
    {
        return RunCheat(() =>
        {
            speedEnabled = enabled;
            speedMultiplier = multiplier;
            if (!enabled)
                ReleaseSpeed();
            return null;
        });
    }

    public static string SetDamageMultiplier(bool enabled, float multiplier)
    {
        return RunCheat(() =>
        {
            damageEnabled = enabled;
            damageMultiplier = multiplier;
            if (!enabled)
                powerDebuff.Release();
            return null;
        });
    }

    public static string SetInfiniteDurability(bool enabled)
    {
        return RunCheat(() =>
        {
            durabilityEnabled = enabled;
            heldTool = null;
            return null;
        });
    }

    public static string SetStatusPoints(int points)
    {
        return RunCheat(() =>
        {
            ManagersScript mn = LoadedGame();
            if (mn == null)
                return "Please load a save first.";

            StatusPageCharacter(mn).statusPoint = points;
            RefreshPoints(mn);
            return null;
        });
    }

    public static string SetSkillPoints(int points)
    {
        return RunCheat(() =>
        {
            ManagersScript mn = LoadedGame();
            if (mn == null)
                return "Please load a save first.";

            mn.skillMN.skillPoint = points;
            RefreshPoints(mn);
            return null;
        });
    }

    public static string SetFreeCrafting(bool enabled)
    {
        return RunCheat(() =>
        {
            if (enabled)
            {
                string missing = MissingCraftMember();
                if (missing != null)
                    return "InventoryManager." + missing + " was not found.";
            }

            freeCraftingEnabled = enabled;
            if (!enabled)
                ReleaseFreeCrafting();
            return null;
        });
    }

    // ============================================================
    // The save being played
    // ============================================================

    /// <summary>
    /// The game's managers while a save is being played, otherwise null. GameManager switches itself
    /// off in the title and gallery scenes, and SaveStatic.loaded is true while a save is still being
    /// read in, when what a cheat wrote would be overwritten.
    /// </summary>
    private static ManagersScript LoadedGame()
    {
        if (managers == null)
        {
            GameObject found = GameObject.Find("Managers");
            managers = found != null ? found.GetComponent<ManagersScript>() : null;
        }

        if (managers == null || !managers.allSet)
            return null;

        GameManager game = managers.gameMN;
        bool playing = game != null && game.enabled && game.player != null
            && game.mapGen != null && game.mapGen.generated
            && !SaveManager.SaveStatic.loaded;
        return playing ? managers : null;
    }

    // ============================================================
    // God Mode
    // ============================================================

    private static CommonStates guarded;

    /// <summary>
    /// CommonStates.invincible is what every way of hurting the player gives way to: hits, stuns,
    /// slows, traps and hunger. No enemy looks at it, so they still attack. The game sets it for dodges
    /// and cutscenes and clears it after them, so it is held. The stun bar is kept full as well, because
    /// a grapple drains it past invincible, and empty it counts as a defeat.
    /// </summary>
    private static void HoldGodMode(ManagersScript mn)
    {
        CommonStates player = mn.gameMN.CurrentPlayer;
        if (player != guarded)
        {
            // The game has two characters to play as, and the one left behind goes back to normal.
            if (guarded != null)
                guarded.invincible = false;
            guarded = player;
        }

        player.invincible = true;
        if (player.dead == 0 && player.faint < player.maxFaint)
        {
            player.faint = player.maxFaint;
            mn.gameMN.FaintImageChange();
        }
    }

    /// <summary>
    /// While the game has taken control away, in a cutscene or a menu, it may want invincible for
    /// itself. It is left on then: GameManager.Controlable() clears it when it gives control back.
    /// </summary>
    private static void ReleaseGodMode()
    {
        if (guarded != null && (guarded.pMove == null || guarded.pMove.controllable))
            guarded.invincible = false;
        guarded = null;
    }

    // ============================================================
    // Health, food and water
    // ============================================================

    /// <summary>
    /// Never above maxLife: a Free Mode save with more health than its maximum is refused as damaged.
    /// A death already under way is left to run its course.
    /// </summary>
    private static void HoldHealth(ManagersScript mn)
    {
        CommonStates player = mn.gameMN.CurrentPlayer;
        if (player.dead != 0 || player.life <= 0.0)
            return;

        double wanted = health < player.maxLife ? health : player.maxLife;
        if (player.life != wanted)
        {
            player.life = wanted;
            mn.gameMN.LifeImageChange();
        }
    }

    private static void HoldFoodAndWater(ManagersScript mn)
    {
        CommonStates player = mn.gameMN.CurrentPlayer;
        bool changed = false;
        if (maxFoodEnabled && player.food != player.maxFood)
        {
            player.food = player.maxFood;
            changed = true;
        }
        if (maxWaterEnabled && player.water != player.maxWater)
        {
            player.water = player.maxWater;
            changed = true;
        }
        if (changed)
            mn.gameMN.PlayerStatesCheck();
    }

    // ============================================================
    // Movement speed and damage
    // ============================================================

    /// <summary>
    /// One of the player's debuffs, which the game takes off a value as value * (1 - debuff), held at
    /// what makes the result a multiple of the game's own. The value itself is not touched, because it is
    /// saved, and grows with status points: a save made while the cheat is on would keep the multiplied
    /// one for good. A debuff is not saved. The game writes it again whenever equipment changes, and the
    /// multiplier is then put on the new one.
    /// </summary>
    private sealed class HeldDebuff
    {
        private readonly Func<CommonStates.Debuff, float> read;
        private readonly Action<CommonStates.Debuff, float> write;
        private float gameValue;
        private float heldValue;

        public HeldDebuff(Func<CommonStates.Debuff, float> read, Action<CommonStates.Debuff, float> write)
        {
            this.read = read;
            this.write = write;
        }

        /// <summary>Whose debuff is held, or null.</summary>
        public CommonStates Player { get; private set; }

        public void Hold(ManagersScript mn, float multiplier)
        {
            CommonStates player = mn.gameMN.CurrentPlayer;
            if (player != Player)
            {
                Release();
                Player = player;
                gameValue = read(player.debuff);
            }
            else if (read(player.debuff) != heldValue)
            {
                gameValue = read(player.debuff);
            }

            heldValue = 1f - multiplier * (1f - gameValue);
            if (read(player.debuff) != heldValue)
            {
                write(player.debuff, heldValue);
                mn.uiMN.AllDebuffUICheck(player);
            }
        }

        public void Release()
        {
            CommonStates player = Player;
            Player = null;
            if (player == null || read(player.debuff) != heldValue)
                return;

            write(player.debuff, gameValue);
            ManagersScript mn = LoadedGame();
            if (mn != null && mn.gameMN.IsCurrentPlayer(player))
                mn.uiMN.AllDebuffUICheck(player);
        }
    }

    /// <summary>In CommonStates.MoveSpeed().</summary>
    private static readonly HeldDebuff speedDebuff = new HeldDebuff(d => d.speed, (d, value) => d.speed = value);

    /// <summary>In CommonStates.DamageCheck() and CalculateStunDamage(), on the weapon and the attack together.</summary>
    private static readonly HeldDebuff powerDebuff = new HeldDebuff(d => d.power, (d, value) => d.power = value);

    private const float NoSpeedLimit = 100f;             // what the status page's slider writes at its top end
    private static float gameSpeedLimit = NoSpeedLimit;  // the limit NoSpeedLimit took the place of, if it did

    /// <summary>
    /// The status page has a slider that limits the speed, and shows its top end, 10, as no limit. Moving
    /// it there writes 100, but a character starts with 10, which would cap the multiplier. So that is
    /// raised to 100 too while the cheat is on. A limit the player has set lower is kept.
    /// </summary>
    private static void HoldSpeed(ManagersScript mn)
    {
        CommonStates player = mn.gameMN.CurrentPlayer;
        if (player != speedDebuff.Player)
            ReleaseSpeed();

        if (player.speedLimit >= mn.uiMN.speedLimitSlider.maxValue && player.speedLimit < NoSpeedLimit)
        {
            gameSpeedLimit = player.speedLimit;
            player.speedLimit = NoSpeedLimit;
        }

        speedDebuff.Hold(mn, speedMultiplier);
    }

    private static void ReleaseSpeed()
    {
        CommonStates player = speedDebuff.Player;
        if (player != null && player.speedLimit == NoSpeedLimit)
            player.speedLimit = gameSpeedLimit;
        gameSpeedLimit = NoSpeedLimit;

        speedDebuff.Release();
    }

    // ============================================================
    // Tool durability
    // ============================================================

    private const int ToolSlot = 1; // in CommonStates.equip: the tool or weapon in hand

    /// <summary>
    /// A use costs 1, so more than a few at once is another tool of the same kind taken in hand.
    /// </summary>
    private const float MostWear = 5f;

    /// <summary>A tool at 1 breaks within the use that takes it to 0, before it could be put back.</summary>
    private const float LeastLife = 2f;

    // The tool in hand, and the durability it is kept at.
    private static ItemSlot heldTool;
    private static string heldToolKey;
    private static float heldToolLife;

    /// <summary>
    /// Puts back what the tool in hand has lost since the last frame, through the game's own method, which
    /// also updates the number shown. Something with no durability of its own is left alone.
    /// </summary>
    private static void HoldDurability(ManagersScript mn)
    {
        CommonStates player = mn.gameMN.CurrentPlayer;
        ItemSlot tool = player.equip != null && player.equip.Length > ToolSlot ? player.equip[ToolSlot] : null;
        if (tool == null || string.IsNullOrEmpty(tool.itemKey) || tool.itemLife <= 0f)
        {
            heldTool = null;
            return;
        }

        float worn = heldToolLife - tool.itemLife;
        bool used = tool == heldTool && tool.itemKey == heldToolKey && worn > 0f && worn <= MostWear;
        float wanted = Mathf.Max(used ? heldToolLife : tool.itemLife, LeastLife);
        if (tool.itemLife < wanted)
            player.pMove.DurabilityChange(ToolSlot, Mathf.CeilToInt(wanted - tool.itemLife));

        heldTool = tool;
        heldToolKey = tool.itemKey;
        heldToolLife = tool.itemLife;
    }

    // ============================================================
    // Status and skill points
    // ============================================================

    /// <summary>
    /// Status points belong to one character, and the status page shows an ally's when it was opened
    /// from theirs. Skill points are shared. This is the character the page is for, or the player.
    /// </summary>
    private static CommonStates StatusPageCharacter(ManagersScript mn)
    {
        CommonStates ally = mn.gameMN.menuNPC;
        bool allyShown = mn.uiMN.statusPanel.activeSelf && ally != null && ally.employ != CommonStates.Employ.None;
        return allyShown ? ally : mn.gameMN.CurrentPlayer;
    }

    private static void RefreshPoints(ManagersScript mn)
    {
        if (mn.uiMN.statusPanel.activeInHierarchy)
            mn.skillMN.PointChange(StatusPageCharacter(mn));
    }

    // ============================================================
    // Free Crafting
    // ============================================================

    private const BindingFlags Hidden = BindingFlags.NonPublic | BindingFlags.Instance;
    private const BindingFlags HiddenStatic = BindingFlags.NonPublic | BindingFlags.Static;

    // The panel of the surroundings bench, which makes the parts a story boss is fought with.
    private const int StoryPanel = 28;

    // The rows of the crafting list, each a recipe's panel and its index there.
    private static readonly FieldInfo craftRows = typeof(InventoryManager).GetField("displayedCraftRows", Hidden);
    private static readonly FieldInfo craftCategory = typeof(InventoryManager).GetField("craftCategory", Hidden);
    private static readonly MethodInfo categoryOf = typeof(InventoryManager).GetMethod("GetCraftCategory", HiddenStatic);
    private static readonly MethodInfo drawCraftPage = typeof(InventoryManager).GetMethod("DrawCraftPage", Hidden);
    private static readonly MethodInfo refreshCraftRows = typeof(InventoryManager).GetMethod("RefreshCraftRows", Hidden);
    private static readonly FieldInfo collectionOf = typeof(InventoryManager).GetField("itemToCollectionID", HiddenStatic);

    // The game whose creative switch is held on, and what it was before.
    private static GameManager creativeGame;
    private static bool creativeBefore;

    // The rows the list was last given, to tell when the game has filled it again.
    private static readonly List<(int panel, int index)> givenRows = new List<(int, int)>();

    private static string MissingCraftMember()
    {
        if (craftRows == null) return "displayedCraftRows";
        if (craftCategory == null) return "craftCategory";
        if (categoryOf == null) return "GetCraftCategory";
        if (drawCraftPage == null) return "DrawCraftPage";
        if (refreshCraftRows == null) return "RefreshCraftRows";
        if (collectionOf == null) return "itemToCollectionID";
        return null;
    }

    /// <summary>
    /// GameManager.creative is the game's own switch for crafting without materials. It also makes
    /// shops free and stops the clock that brings raids, so it is on only while the crafting list is
    /// open. The list itself is filled with the recipes that need a workbench or a find.
    /// </summary>
    private static void HoldFreeCrafting(ManagersScript mn)
    {
        InventoryManager inventory = mn.inventory;
        if (inventory.craftPanel == null || !inventory.craftPanel.activeInHierarchy)
        {
            ReleaseCreative();
            return;
        }

        bool opened = creativeGame != mn.gameMN;
        if (opened)
        {
            ReleaseCreative();
            creativeGame = mn.gameMN;
            creativeBefore = creativeGame.creative;
        }
        creativeGame.creative = true;

        if (FillCraftList(mn, inventory) || opened)
            CheckMaterials(inventory);
    }

    /// <summary>Has the list work out again which of its recipes can be made.</summary>
    private static void CheckMaterials(InventoryManager inventory)
    {
        // A workbench's list counts what lies in the bench, so without one it cannot be worked out.
        if (inventory.craftPanelID == 0 || inventory.tmpSubInventory != null)
            inventory.CraftableCheck(false);
    }

    /// <summary>
    /// In the bag's own list, every recipe of every workbench but the story's; at a workbench, all of
    /// its own. True when the list changed. Cassie's machine combines benches in a way of its own, and
    /// its list is left alone.
    /// </summary>
    private static bool FillCraftList(ManagersScript mn, InventoryManager inventory)
    {
        int open = inventory.craftPanelID;
        CraftManager.CraftData[] panels = mn.craftMN.craftData;
        if (open < 0 || open >= panels.Length)
            return false;

        List<(int panel, int index)> rows = (List<(int panel, int index)>)craftRows.GetValue(inventory);
        if (SameRows(rows, givenRows))
            return false;

        int category = (int)craftCategory.GetValue(inventory);
        List<string> listed = new List<string>();
        givenRows.Clear();
        AddRecipes(inventory, panels, open, category, listed);
        if (open == 0)
        {
            for (int panel = 1; panel < panels.Length; panel++)
            {
                if (panel != StoryPanel)
                    AddRecipes(inventory, panels, panel, category, listed);
            }
        }

        if (SameRows(rows, givenRows))
            return false;

        rows.Clear();
        rows.AddRange(givenRows);
        drawCraftPage.Invoke(inventory, null);
        return true;
    }

    private static void AddRecipes(InventoryManager inventory, CraftManager.CraftData[] panels, int panel, int category, List<string> listed)
    {
        CraftInfo[] recipes = panels[panel] != null ? panels[panel].craftInfo : null;
        if (recipes == null)
            return;

        for (int i = 0; i < recipes.Length; i++)
        {
            CraftInfo recipe = recipes[i];
            ItemData product = recipe != null ? recipe.GetComponent<ItemData>() : null;
            if (product == null || listed.Contains(product.name) || !Listable(inventory, product))
                continue;

            if (category != 0 && (int)categoryOf.Invoke(null, new object[] { recipe, product }) != category)
                continue;

            listed.Add(product.name);
            givenRows.Add((panel, i));
        }
    }

    /// <summary>
    /// What the game lists, plus the recipes that wait for an item of the collection to be found. Those
    /// that wait for a quest stay hidden until it: some are what the quest itself hands out or builds.
    /// </summary>
    private static bool Listable(InventoryManager inventory, ItemData product)
    {
        return inventory.CraftListCheck(product)
            || ((Dictionary<string, int>)collectionOf.GetValue(null)).ContainsKey(product.name);
    }

    private static bool SameRows(List<(int panel, int index)> a, List<(int panel, int index)> b)
    {
        if (a.Count != b.Count)
            return false;

        for (int i = 0; i < a.Count; i++)
        {
            if (a[i].panel != b[i].panel || a[i].index != b[i].index)
                return false;
        }
        return true;
    }

    private static void ReleaseCreative()
    {
        if (creativeGame != null)
            creativeGame.creative = creativeBefore;
        creativeGame = null;
    }

    private static void ReleaseFreeCrafting()
    {
        ReleaseCreative();
        givenRows.Clear();

        ManagersScript mn = LoadedGame();
        if (mn == null || mn.inventory.craftPanelID == int.MaxValue)
            return;

        // The game's own list, and which of it the materials at hand are enough for.
        refreshCraftRows.Invoke(mn.inventory, new object[] { true });
        CheckMaterials(mn.inventory);
    }
}
