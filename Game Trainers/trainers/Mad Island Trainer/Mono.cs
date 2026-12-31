using System;
using System.Collections;
using System.Collections.Generic;
using System.Reflection;
using MadIsland.FreeMode;
using UnityEngine;
using UnityEngine.UI;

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
    private static bool instantReviveAndRecruitEnabled;
    private static bool forceSexEnabled;
    private static bool alwaysDayEnabled;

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
        if (alwaysDayEnabled)
            HoldAlwaysDay(mn);

        if (instantReviveAndRecruitEnabled)
            ReviveSelectedTarget(mn);

        if (forceSexEnabled)
            HoldSexButton(mn);

        if (pendingPair != null)
            SelectNpcPair(mn);

        if (mn == null)
        {
            if (freeShopID >= 0)
                ReleaseFreeShop();
            return;
        }

        if (godModeEnabled)
            HoldGodMode(mn);

        if (freeCraftingEnabled)
        {
            HoldFreeCrafting(mn);
            HoldFreeShop(mn);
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

    public static string SetNpcStats(string affection, string morale, string libido, string pregnancy)
    {
        return RunCheat(() =>
        {
            ManagersScript mn = LoadedGame();
            if (mn == null)
                return "Please load a save first.";
            if (FreeCoopSession.NetworkScene(mn.gameMN))
                return "NPC stats can only be edited in single-player.";

            CommonStates target = SelectedLivingNpc(mn);
            if (target == null)
                return "Open a living NPC's menu or status page first.";

            if (!ReadStat(affection, -999999, 999999, out int? love)
                || !ReadStat(morale, -100, 100, out int? mood)
                || !ReadStat(libido, 0, 100, out int? libidoValue)
                || !ReadStat(pregnancy, -1, 12, out int? days))
                return "Enter whole numbers within the allowed ranges.";
            if (!love.HasValue && !mood.HasValue && !libidoValue.HasValue && !days.HasValue)
                return "Enter at least one NPC stat.";

            // Check the whole request before changing any of the selected NPC's stats.
            CommonStates father = null;
            if (days.HasValue)
            {
                if (target.pregnant == null)
                    return "Pregnancy is unavailable for this NPC.";

                if (days.Value >= 0 && target.pregnant[0] == -1)
                {
                    // The game's /preg command uses the male protagonist. Resolve his
                    // actual friend ID, since Free Mode can replace the player in this slot.
                    CommonStates[] players = mn.gameMN.playerCommons;
                    father = players != null && players.Length > 1 ? players[1] : null;
                    if (father == null || father == target || father.friendID < 0
                        || mn.npcMN.GetFriend(father.friendID) != father)
                        return "The male protagonist is unavailable.";
                }
            }

            if (love.HasValue)
            {
                CommonStates actor = mn.gameMN.CurrentPlayer;
                if (actor.friendID < 0 || actor.friendID != RelationshipFriendID(mn, actor))
                    return "Affection is unavailable for this NPC.";
                if (!SetAffection(mn, target, actor, love.Value))
                    return "This NPC's relationship list is full.";
            }
            if (mood.HasValue)
            {
                target.MoralChange(mood.Value - target.moral);
                mn.uiMN.FriendStatusChange(target, true);
            }
            if (libidoValue.HasValue)
                target.libido = Mathf.Clamp(libidoValue.Value, 0f, target.maxLibido);
            if (days.HasValue)
                SetPregnancyDays(mn, target, father, days.Value);

            if (mn.uiMN.statusPanel.activeInHierarchy && target.employ != CommonStates.Employ.None)
                mn.uiMN.StatusChange(target);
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

    public static string SetInstantReviveAndRecruit(bool enabled)
    {
        return RunCheat(() =>
        {
            instantReviveAndRecruitEnabled = enabled;
            if (!enabled)
                searchedNPC = null;
            return null;
        });
    }

    public static string SetForceSex(bool enabled)
    {
        return RunCheat(() =>
        {
            forceSexEnabled = enabled;
            if (!enabled)
                ReleaseSexButton(LoadedGame());
            return null;
        });
    }

    public static string ForceNpcSex(bool mutualAffection)
    {
        // CallOrigin is thread-local. Capture the Apply click before RunCheat queues the selection.
        ulong origin = CallOrigin();
        return RunCheat(() =>
        {
            pendingPair = null;
            ManagersScript mn = LoadedGame();
            if (mn == null)
                return "Please load a save first.";
            if (FreeCoopSession.NetworkScene(mn.gameMN))
                return "NPC pairing is only available in single-player.";

            pendingPair = new NpcPairSelection
            {
                origin = origin,
                game = mn.gameMN,
                last = SelectedLivingNpc(mn),
                mutualAffection = mutualAffection
            };
            return null;
        });
    }

    public static string SetAlwaysDay(bool enabled)
    {
        return RunCheat(() =>
        {
            alwaysDayEnabled = enabled;
            if (!enabled)
                ReleaseAlwaysDay(LoadedGame());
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
    // Set NPC Stats
    // ============================================================

    private static CommonStates SelectedLivingNpc(ManagersScript mn)
    {
        // Both NPCMenuOpen and the roster's FriendSlot set menuNPC. The search
        // panel also writes it, and the player's own status page has no NPC.
        CommonStates target = mn.gameMN.menuNPC;
        CommonStates actor = mn.gameMN.CurrentPlayer;
        UIManager ui = mn.uiMN;
        if (target == null || actor == null || target == actor || target.dead != 0 || target.life <= 0.0
            || (target.maxFaint > 0.0 && target.faint <= 0.0) || target.sex != CommonStates.SexState.None
            || (target.nMove != null && target.nMove.actType == NPCMove.ActType.Dead)
            || ui.npcSearchPanel.activeInHierarchy)
            return null;

        bool statusOpen = ui.statusPanel.activeInHierarchy && target.employ != CommonStates.Employ.None;
        return ui.npcPanel.activeInHierarchy || statusOpen ? target : null;
    }

    private static bool ReadStat(string text, int min, int max, out int? value)
    {
        value = null;
        if (string.IsNullOrEmpty(text))
            return true;
        if (!int.TryParse(text, out int number) || number < min || number > max)
            return false;
        value = number;
        return true;
    }

    private static bool SetAffection(ManagersScript mn, CommonStates target, CommonStates actor, int value)
    {
        int index = mn.npcMN.GetLoversID(target, actor.friendID);
        if (index >= 0)
        {
            // A negative LoveChange can lower morale. Keep history and other stats intact.
            target.lovers[index].love = value;
            return true;
        }
        if (value == 0)
            return true;

        // Let the game enforce its limit when creating a new relationship.
        if (target.lovers == null)
            target.lovers = new List<CommonStates.Lovers>();
        int count = target.lovers.Count;
        target.LoveChange(actor, value);
        return target.lovers.Count > count;
    }

    private static void SetPregnancyDays(ManagersScript mn, CommonStates target, CommonStates father, int days)
    {
        bool wasDue = mn.sexMN.IsDueDate(target);
        if (days < 0)
        {
            if (target.pregnant[0] == -1)
                return;
            mn.sexMN.Pregnancy(target, null, false);
        }
        else
        {
            if (father != null)
                mn.sexMN.Pregnancy(target, father, true);
            target.pregnant[1] = days;
            // The game shows the visible change only at zero days. Delivery
            // itself stays under the player's control.
            if (wasDue != (days == 0))
                mn.randChar.SetPregnantState(target, days == 0, false);
        }
        mn.uiMN.FriendHealthCheck(target);
        if (mn.uiMN.npcPanel.activeInHierarchy && wasDue != mn.sexMN.IsDueDate(target))
            mn.uiMN.NPCPanelStateChange(target, false);
    }

    // ============================================================
    // Always Day
    // ============================================================

    private static GameManager daylightGame;

    private static void HoldAlwaysDay(ManagersScript mn)
    {
        GameManager game = mn != null ? mn.gameMN : null;
        if (game == null || !game.dayLightable || game.tmpStage != 0 || GameManager.nowEvent
            || FreeDungeonRuntime.LocalEnvironment(game) || game.dayColor == null || game.dayColor.Length < 4)
        {
            ReleaseAlwaysDay(mn);
            return;
        }

        // Only the sun, HUD and ambient phase see noon. FixedUpdate and saves still
        // see the actual clock, including the scheduled work and day rollover times.
        daylightGame = game;
        float time = game.tmpDayTime;
        try
        {
            game.tmpDayTime = game.dayTime * 0.5f;
            if (game.ambient != GameManager.Ambient.Noon)
                game.AmbientCheck();
            game.DayLightChange();
        }
        finally
        {
            game.tmpDayTime = time;
        }

        // AmbientColor cancels the game's transition, which can repeat scheduled
        // checks throughout the same minute. Let the transition run behind the override.
        Color noon = game.dayColor[(int)GameManager.Ambient.Noon];
        if (RenderSettings.ambientLight != noon)
            RenderSettings.ambientLight = noon;
    }

    private static void ReleaseAlwaysDay(ManagersScript mn)
    {
        GameManager game = daylightGame;
        daylightGame = null;
        if (game == null || mn == null || mn.gameMN != game || game.ambient != GameManager.Ambient.Noon)
            return;

        int phase = game.AmbientCheck();
        game.DayLightChange();
        // A stage or cutscene may already have installed its own lighting.
        if (game.dayColor != null && game.dayColor.Length >= 4
            && RenderSettings.ambientLight == game.dayColor[(int)GameManager.Ambient.Noon])
            RenderSettings.ambientLight = game.dayColor[phase];
    }

    // ============================================================
    // Instant Revive & Recruit
    // ============================================================

    private const float RecruitAffection = 100f; // LoveChange has no cap. Preserve higher values.
    private static CommonStates searchedNPC;

    /// <summary>
    /// PlayerMove.SearchNPC opens the search panel for the downed NPC the player selected.
    /// The combat HUD can still be showing a completely different character.
    /// </summary>
    private static void ReviveSelectedTarget(ManagersScript mn)
    {
        PlayerMove player = mn != null ? mn.gameMN.pMove : null;
        CommonStates target = player != null ? player.searchNPC : null;
        if (target == null || mn.gameMN.menuNPC != target || mn.uiMN.npcSearchPanel == null
            || !mn.uiMN.npcSearchPanel.activeInHierarchy)
        {
            searchedNPC = null;
            return;
        }

        // Process the clicked NPC only once, after the game finishes loading its inventory.
        if (target == searchedNPC || mn.inventory.lockSubInventory || !mn.inventory.subInventory.activeSelf)
            return;
        searchedNPC = target;

        NPCMove move = target.nMove;
        if (target.dead != 1 || (target.life > 0.0 && target.faint > 0.0)
            || target.maxLife <= 0.0
            || target.employ != CommonStates.Employ.None || target.sex != CommonStates.SexState.None
            || move == null || !move.isActiveAndEnabled || move.actType != NPCMove.ActType.Dead
            || move.npcType == NPCMove.NPCType.Event || !mn.npcMN.CarriableNPCCheck(target.npcID)
            || GameManager.nowEvent || GameManager.eventBattle || FreeCoopSession.NetworkScene(mn.gameMN))
            return;

        CommonStates actor = mn.gameMN.CurrentPlayer;
        if (actor == null || actor == target || actor.dead != 0)
            return;

        string itemKey = mn.itemMN.NPCIDToItem(target.npcID);
        bool animal = itemKey.StartsWith("animal_", StringComparison.Ordinal);
        BreedInfo.TrapType size = mn.npcMN.CheckNPCSize(itemKey);
        if (!animal && size != BreedInfo.TrapType.NPC)
            return;

        // Taming ends in the same NPCtoFriend call as recruiting a person. Keep
        // the selected animal and skip the enclosure and inventory steps.
        NPCMove.PatrolState patrol = move.patrolState;
        if (!animal || CanTameAnimal(mn.itemMN, itemKey, size))
        {
            // Free Mode assigns its own persistent identity and can refuse a full roster.
            if (target.friendID < 10 && !FreeModeScene.IsFreeMode(mn.gameMN))
                target.friendID = mn.npcMN.CreateFriendID();
            mn.npcMN.NPCtoFriend(target.gameObject);
        }

        Revive(mn, target);
        if (!mn.npcMN.IsActiveFriend(target))
        {
            // A full roster or an unsupported species still gets revived. Replaying
            // the click while the target is wild would attack it again.
            mn.inventory.SubInventoryVisible();
            return;
        }

        // Some recruitable NPCs also spawn through AnimalSpawn. Map cleanup destroys
        // anyone left in its wild spawn list, even after they have joined the roster.
        mn.npcMN.animalList?.Remove(target);
        if (patrol != NPCMove.PatrolState.None)
            LeaveEnemyGroup(mn.npcMN, target);
        move.tmpEnemy = null;
        move.target = null;
        move.territory = move.preTerritory = target.transform.position;
        move.territoryRad = 0f;
        move.fixedHouseID = target.houseID;

        if (target.lovers == null)
            target.lovers = new List<CommonStates.Lovers>();
        int index = mn.npcMN.GetLoversID(target, actor.friendID);
        float affection = index < 0 ? 0f : target.lovers[index].love;
        if (affection < RecruitAffection)
            target.LoveChange(actor, RecruitAffection - affection);

        mn.uiMN.FriendStatusChange(target, true);
        player.StartCoroutine(OpenRecruitedAlly(mn, player, target));
    }

    private static bool CanTameAnimal(ItemManager items, string itemKey, BreedInfo.TrapType size)
    {
        // PetCheck requires a matching fence, and using the animal item must
        // lead to SummonNPC. Some wildlife can only be picked up as resources.
        if (size != BreedInfo.TrapType.Small && size != BreedInfo.TrapType.Medium && size != BreedInfo.TrapType.Large)
            return false;

        ItemData item = items.FindItem(itemKey);
        return item != null && item.itemType == ItemData.ItemType.Animal && item.toolType == ItemData.ToolType.Animal;
    }

    private static void Revive(ManagersScript mn, CommonStates target)
    {
        // Both lethal damage and a knockout run NPCMove.Dead. Leaving that state lets
        // the game clear the downed flag and restore collision and movement.
        target.life = target.maxLife;
        if (target.maxFaint > 0.0)
            target.faint = target.maxFaint;
        if (target.maxFood > 0f)
            target.food = target.maxFood;
        if (target.maxWater > 0f)
            target.water = target.maxWater;
        target.MoralChange(100f - target.moral);
        target.nMove.actType = NPCMove.ActType.Idle;

        // A lethal hit can also remove body parts. Rebuild the same NPC's appearance.
        if (target.dissect != null && target.IsDissected())
        {
            Array.Clear(target.dissect, 0, target.dissect.Length);
            if (target.anim != null && target.anim.Skeleton != null)
            {
                target.anim.Skeleton.SetSlotsToSetupPose();
                mn.randChar.LoadNPC(target);
                mn.randChar.VisibleAllEquip(target);
            }
        }
    }

    private static IEnumerator OpenRecruitedAlly(ManagersScript mn, PlayerMove player, CommonStates ally)
    {
        // Closing the bag returns the items and clears the clicked collider. Let SearchNPC
        // finish its cleanup before PlayerMove.InteractAction handles the same click as an ally.
        GameObject clicked = player.target;
        mn.inventory.SubInventoryVisible();
        yield return null;
        if (player.searchNPC == ally)
            yield return null;

        if (instantReviveAndRecruitEnabled && mn != null && mn == LoadedGame() && mn.gameMN.pMove == player
            && player.controllable && !player.wasd && !player.guard && !player.toolAction
            && player.target == null && player.searchNPC == null && !mn.gameMN.nowAction
            && ally != null && clicked != null && clicked.activeInHierarchy && clicked.transform.parent == ally.transform)
            player.target = clicked;
    }

    // NPCtoFriend clears patrolState, but the departing group's coroutine still holds the NPC.
    // Assaults use empty slots. PatrolPointMove expects every entry to be a character.
    private static void LeaveEnemyGroup(NPCManager npcs, CommonStates target)
    {
        CommonStates[] enemies = npcs.assault?.enemies;
        if (enemies != null)
        {
            int index = Array.IndexOf(enemies, target);
            if (index >= 0)
                enemies[index] = null;
        }

        if (npcs.patrolList == null)
            return;

        foreach (NPCManager.PatrolNPC patrol in npcs.patrolList)
        {
            if (patrol?.patroller == null || Array.IndexOf(patrol.patroller, target) < 0)
                continue;

            List<CommonStates> remaining = new List<CommonStates>(patrol.patroller);
            remaining.Remove(target);
            patrol.patroller = remaining.ToArray();
        }
    }

    // ============================================================
    // Force Sex Button
    // ============================================================

    private const int SexButtonIndex = 11; // UIManager.NPCPanelStateChange, under TalkPanel
    private static CommonStates invitationActor;
    private static CommonStates invitationTarget;
    private static Button forcedSexButton;
    private static Button.ButtonClickedEvent originalSexClick;
    private static Button.ButtonClickedEvent invitationClick;

    // NPCManager.SexButton uses the selected protagonist unless the player is controlling an NPC.
    private static CommonStates InvitationActor(GameManager game)
    {
        CommonStates player = game.CurrentPlayer;
        return game.IsControlledNpc(player) ? player : game.playerCommons[GameManager.selectPlayer];
    }

    private static bool TryInvitation(ManagersScript mn, CommonStates actor, CommonStates target,
        Button.ButtonClickedEvent click = null)
    {
        if (actor == null || target == null || actor == target)
            return false;

        int limit = SaveManager.SaveSettingStatic.sexLimit;
        try
        {
            SaveManager.SaveSettingStatic.sexLimit = 0;
            if (click != null)
                InvokeInvitation(mn, actor, target, click);
            return true;
        }
        finally
        {
            SaveManager.SaveSettingStatic.sexLimit = limit;
        }
    }

    private static void HoldSexButton(ManagersScript mn)
    {
        UIManager ui = mn != null ? mn.uiMN : null;
        if (ui == null || ui.talkPanel == null || !ui.talkPanel.activeInHierarchy || mn.gameMN.menuNPC == null
            || ui.npcPanelState == null || ui.npcPanelState.Length <= SexButtonIndex)
        {
            ReleaseSexButton(mn);
            return;
        }

        CommonStates actor = InvitationActor(mn.gameMN);
        CommonStates target = mn.gameMN.menuNPC;
        GameObject item = ui.npcPanelState[SexButtonIndex];
        if (item == null || !TryInvitation(mn, actor, target))
        {
            ReleaseSexButton(mn);
            return;
        }

        // Reuse the listener, not the eligibility result. The NPC's state or the
        // underlying button can change while the same conversation stays open.
        if (actor != invitationActor || target != invitationTarget || forcedSexButton == null
            || forcedSexButton.gameObject != item || forcedSexButton.onClick != invitationClick)
        {
            ReleaseSexButton(mn);
            OverrideSexButton(mn, actor, target, item);
        }
        if (forcedSexButton != null && !item.activeSelf)
            item.SetActive(true);
    }

    private static void OverrideSexButton(ManagersScript mn, CommonStates actor, CommonStates target, GameObject item)
    {
        forcedSexButton = item.GetComponent<Button>();
        if (forcedSexButton == null)
            return;

        invitationActor = actor;
        invitationTarget = target;
        originalSexClick = forcedSexButton.onClick;
        Button.ButtonClickedEvent click = new Button.ButtonClickedEvent();
        click.AddListener(() =>
        {
            if (forceSexEnabled && forcedSexButton != null && forcedSexButton.onClick == click
                && mn.uiMN.talkPanel.activeInHierarchy
                && mn.gameMN.menuNPC == target && InvitationActor(mn.gameMN) == actor)
                TryInvitation(mn, actor, target, originalSexClick);
        });
        invitationClick = click;
        forcedSexButton.onClick = click;
    }

    private static int RelationshipFriendID(ManagersScript mn, CommonStates actor)
    {
        // Use the same identity as NPCManager.GetLoveValue, including solo Free Mode.
        return mn.gameMN.IsControlledNpc(actor) ? actor.friendID
            : FreePersonRuntime.LocalFriend(mn.npcMN, GameManager.selectPlayer);
    }

    private static void InvokeInvitation(ManagersScript mn, CommonStates actor, CommonStates target,
        Button.ButtonClickedEvent click)
    {
        // Both SexButton and the invitation dialogue check for more than 50 affection.
        int friendID = RelationshipFriendID(mn, actor);
        List<CommonStates.Lovers> original = target.lovers;
        int index = mn.npcMN.GetLoversID(target, friendID);
        if (index >= 0 && original[index].love > 50f)
        {
            click.Invoke();
            return;
        }

        // Give only this click a temporary relationship entry. The saved list and its
        // individual entries stay intact, including when the original listener throws.
        var temporary = original == null ? new List<CommonStates.Lovers>() : new List<CommonStates.Lovers>(original);
        var entry = new CommonStates.Lovers { friendID = friendID, love = 51f };
        if (index < 0)
            temporary.Add(entry);
        else
            temporary[index] = entry;

        try
        {
            target.lovers = temporary;
            click.Invoke();
        }
        finally
        {
            target.lovers = original;
        }
    }

    private static void ReleaseSexButton(ManagersScript mn)
    {
        // If the game replaced the listener, leave the replacement in place.
        if (forcedSexButton != null && forcedSexButton.onClick == invitationClick)
        {
            forcedSexButton.onClick = originalSexClick;
            CommonStates target = mn != null ? mn.gameMN.menuNPC : null;
            CommonStates actor = target != null ? InvitationActor(mn.gameMN) : null;
            forcedSexButton.gameObject.SetActive(actor != null && actor != target && mn.sexMN.SexCheck(actor, target));
        }
        forcedSexButton = null;
        originalSexClick = null;
        invitationClick = null;
        invitationActor = null;
        invitationTarget = null;
    }

    // ============================================================
    // Force NPC Sex
    // ============================================================

    private sealed class NpcPairSelection
    {
        public ulong origin;
        public GameManager game;
        public CommonStates last;
        public CommonStates first;
        public bool mutualAffection;
    }

    private static NpcPairSelection pendingPair;

    private static bool AvailablePartner(ManagersScript mn, CommonStates npc)
    {
        NPCMove move = npc.nMove;
        return npc != mn.gameMN.CurrentPlayer && !mn.gameMN.IsPreparingControlledCharacter(npc)
            && npc.dead == 0 && npc.life > 0 && npc.faint > 0 && npc.sex == CommonStates.SexState.None
            && move != null && move.isActiveAndEnabled && move.SexableNPC() && move.tmpEnemy == null
            && move.actType != NPCMove.ActType.Dead && move.npcType != NPCMove.NPCType.Event
            && mn.npcMN.IsActiveFriend(npc) && npc.friendID >= 0 && mn.npcMN.GetFriend(npc.friendID) == npc;
    }

    private static void SelectNpcPair(ManagersScript mn)
    {
        NpcPairSelection request = pendingPair;
        if (mn == null || mn.gameMN != request.game || FreeCoopSession.NetworkScene(mn.gameMN)
            || Input.GetKeyDown(KeyCode.Backspace) || GameManager.nowEvent)
        {
            pendingPair = null;
            return;
        }

        // NPC menus and roster clicks both select menuNPC. An already open panel isn't a new click.
        CommonStates next = SelectedLivingNpc(mn);
        if (next == request.last)
            return;
        request.last = next;
        if (next == null || next == request.first)
            return;

        CommonStates first = request.first;
        bool pickingFirst = ReferenceEquals(first, null);
        if (!AvailablePartner(mn, next) || (!pickingFirst && !AvailablePartner(mn, first)))
        {
            pendingPair = null;
            WriteFailure(request.origin, "Choose two available allies.");
            return;
        }

        // Let PlayerMove.CheckNPC close the clicked ally's bag before the next selection.
        PlayerMove player = mn.gameMN.pMove;
        if (mn.uiMN.npcPanel.activeInHierarchy && !mn.inventory.lockSubInventory && player != null && player.target != null
            && player.target.transform.parent == next.transform)
            player.target = null;

        if (pickingFirst)
        {
            request.first = next;
            return;
        }

        pendingPair = null;
        if (request.mutualAffection && (!HasRelationshipSlot(mn, first, next) || !HasRelationshipSlot(mn, next, first)))
        {
            WriteFailure(request.origin, "This NPC's relationship list is full.");
            return;
        }
        mn.sexMN.StartCoroutine(PairNpcs(mn, request, next));
    }

    private static bool HasRelationshipSlot(ManagersScript mn, CommonStates npc, CommonStates partner)
    {
        // CommonStates.LoveChange limits NPCs to 200 entries. Check both before changing either.
        return npc.lovers == null || npc.lovers.Count < 200 || mn.npcMN.GetLoversID(npc, partner.friendID) >= 0;
    }

    private static IEnumerator PairNpcs(ManagersScript mn, NpcPairSelection request, CommonStates second)
    {
        CommonStates first = request.first;
        // CommonSexNPC needs a destination with a "pos" child. If no bed is nearby, meet at
        // the first ally's position without adding furniture to the map or the save.
        SexPlace place = mn.npcMN.FindSexPlaceListed(first, 10f);
        GameObject temporary = null;
        bool started = false;
        try
        {
            if (place == null)
            {
                temporary = new GameObject("GCM NPC meeting point");
                temporary.transform.position = first.transform.position;
                new GameObject("pos").transform.SetParent(temporary.transform, false);
                place = temporary.AddComponent<SexPlace>();
            }

            first.lovers ??= new List<CommonStates.Lovers>();
            second.lovers ??= new List<CommonStates.Lovers>();
            IEnumerator action = mn.sexMN.CommonSexNPC(first, second, place);
            while (action.MoveNext())
            {
                // The game assigns user only after both arrive and it finds a supported animation.
                if (!started && place != null && place.user != null)
                {
                    started = true;
                    if (request.mutualAffection)
                        SetMutualAffection(mn, first, second);
                }
                yield return action.Current;
            }
        }
        finally
        {
            if (temporary != null)
                UnityEngine.Object.Destroy(temporary);
        }

        if (mn == null || mn != LoadedGame() || first == null || second == null)
            yield break;
        if (!started)
            WriteFailure(request.origin, "The pair couldn't start.");
        else if (request.mutualAffection)
            SetMutualAffection(mn, first, second); // CommonSexNPC adds 10 on completion.
    }

    private static void SetMutualAffection(ManagersScript mn, CommonStates first, CommonStates second)
    {
        SetAffection(mn, first, second, 100);
        SetAffection(mn, second, first, 100);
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
        ReleaseFreeShop();
        givenRows.Clear();

        ManagersScript mn = LoadedGame();
        if (mn == null || mn.inventory.craftPanelID == int.MaxValue)
            return;

        // The game's own list, and which of it the materials at hand are enough for.
        refreshCraftRows.Invoke(mn.inventory, new object[] { true });
        CheckMaterials(mn.inventory);
    }

    // ============================================================
    // Free Crafting — NPC shops
    // ============================================================

    private static ShopManager freeShop;
    private static int freeShopID = -1;
    private static readonly List<(Button button, Button.ButtonClickedEvent original, Button.ButtonClickedEvent free)>
        shopButtons = new List<(Button, Button.ButtonClickedEvent, Button.ButtonClickedEvent)>();

    private static void HoldFreeShop(ManagersScript mn)
    {
        ShopManager shop = mn.shop;
        if (shop == null || mn.uiMN.shopPanel == null || !mn.uiMN.shopPanel.activeInHierarchy
            || shop.activeShopID < 0 || shop.activeShopID >= shop.shops.Length || FreeCoopSession.NetworkScene(mn.gameMN))
        {
            if (freeShopID >= 0)
                ReleaseFreeShop();
            return;
        }

        if (freeShop != shop || freeShopID != shop.activeShopID)
            BindFreeShop(mn, shop);

        // ShopLoad can refresh prices even if the same merchant stays open.
        foreach (var entry in shopButtons)
        {
            Button button = entry.button;
            if (button != null && button.onClick == entry.free && !button.interactable)
            {
                button.interactable = true;
                button.GetComponent<Image>().color = Color.white;
            }
        }
    }

    private static void BindFreeShop(ManagersScript mn, ShopManager shop)
    {
        ReleaseFreeShop();
        freeShop = shop;
        freeShopID = shop.activeShopID;
        ItemData[] products = shop.shops[freeShopID].shopItems;
        for (int i = 0; i < products.Length && i < shop.shopSlot.Length; i++)
        {
            ItemSlot slot = shop.shopSlot[i];
            ItemData item = products[i];
            if (slot == null || !slot.gameObject.activeSelf || item == null)
                continue;

            CraftInfo recipe = item.GetComponent<CraftInfo>();
            if (!shop.HasTradeMaterials(recipe, true))
                continue;

            // Creative mode passes the price check but TradeItem still takes any materials
            // the player has. Replace only the purchase click, leaving prices and stock intact.
            Button button = slot.GetComponent<Button>();
            var click = new Button.ButtonClickedEvent();
            click.AddListener(() => FreePurchase(mn, slot, item, recipe));
            shopButtons.Add((button, button.onClick, click));
            button.onClick = click;
        }
    }

    private static void FreePurchase(ManagersScript mn, ItemSlot slot, ItemData item, CraftInfo recipe)
    {
        if (!freeCraftingEnabled || mn == null || mn != LoadedGame() || mn.shop != freeShop
            || mn.shop.activeShopID != freeShopID || !slot.gameObject.activeInHierarchy
            || mn.inventory.hoverSlot.gameObject.activeSelf || FreeCoopSession.NetworkScene(mn.gameMN))
            return;

        // TradeItem interprets fractional prices as a bundle. Keep ItemSlot's Shift-click
        // behavior and let GetItem handle stacking, inventory capacity and overflow.
        int count = 1;
        foreach (CraftInfo.Required price in recipe.shopTrade)
            if (price.count < 1f)
                count = (int)(1f / price.count);

        int trades = Input.GetKey(KeyCode.LeftShift) ? 10 : 1;
        for (int i = 0; i < trades; i++)
            mn.itemMN.GetItem(item, count);
        mn.npcMN.CarryWeightCheck();
    }

    private static void ReleaseFreeShop()
    {
        foreach (var entry in shopButtons)
            if (entry.button != null && entry.button.onClick == entry.free)
                entry.button.onClick = entry.original;
        shopButtons.Clear();
        if (freeShop != null)
            freeShop.TradableCheck();
        freeShop = null;
        freeShopID = -1;
    }
}
