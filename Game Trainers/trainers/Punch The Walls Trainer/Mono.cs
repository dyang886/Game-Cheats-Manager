using System;
using System.Collections;
using System.Collections.Generic;
using System.Reflection;
using PunchForEscape;
using UnityEngine;

public static partial class GCMInjection
{
    // Wallet.Money has a private setter. Wallet.Set() is the public way in, but it also empties the
    // income-per-second window the HUD reads, which holding it every frame would keep at zero.
    private static readonly MethodInfo moneySetter =
        typeof(Wallet).GetProperty("Money", BindingFlags.Public | BindingFlags.Static).GetSetMethod(true);

    // The moment the next charged punch is allowed, on PunchRig's own cooldown clock.
    private static readonly FieldInfo chargeReadyField =
        typeof(PunchRig).GetField("chargeReady", BindingFlags.NonPublic | BindingFlags.Instance);

    // The cubes a broken wall has queued, waiting for DebrisPool's next FixedUpdate to create them.
    private static readonly FieldInfo debrisPendingField =
        typeof(DebrisPool).GetField("pending", BindingFlags.NonPublic | BindingFlags.Instance);

    // What VoxelWall.TierValue() returns for a rock tier under the V2 and V4 rules, in place of the
    // layer table. Readonly fields, but arrays: their values can be changed in place.
    private static readonly FieldInfo rockValuesV2Field =
        typeof(VoxelWall).GetField("ValueV2", BindingFlags.NonPublic | BindingFlags.Static);
    private static readonly FieldInfo rockValuesV4Field =
        typeof(VoxelWall).GetField("ValueV4", BindingFlags.NonPublic | BindingFlags.Static);

    // ------------------------------------------------------------------
    // What the user asked for, which Tick() holds. Main thread only, like everything below.
    // ------------------------------------------------------------------

    private const int Off = -1;

    private static int coinsTarget = Off;
    private static int dynamiteTarget = Off;
    private static int c4Target = Off;
    private static int vacuumCapacityTarget = Off;
    private static bool noDebris;
    private static bool noChargeCooldown;

    /// <summary>1 is off: a multiplier of one changes nothing.</summary>
    private static float shredderMultiplierRequest = 1f;

    // ------------------------------------------------------------------
    // What Tick() has actually done.
    // ------------------------------------------------------------------

    /// <summary>Whether the vacuum's capacity is ours, so letting go puts the upgrade's back once.</summary>
    private static bool vacuumCapacityHeld;

    // DebrisPool.pending for the pool it was read from; a new scene brings a new pool.
    private static DebrisPool debrisPool;
    private static IList debrisPending;

    private static float shredderMultiplierHandled = 1f;
    private static float shredderMultiplierActive = 1f;

    // The game's own per-tier cube values, kept while the multiplier is applied over them. Null means
    // the table currently holds the game's values, which is what stops a second apply from taking an
    // already-scaled table as the original.
    private static float[] baseLayerValues;
    private static float[] baseRockValuesV2;
    private static float[] baseRockValuesV4;

    // Every treasure the multiplier has scaled, with the value it had before.
    private static readonly Dictionary<Valuable, int> baseTreasureValues = new Dictionary<Valuable, int>();
    private static readonly List<Valuable> deadTreasures = new List<Valuable>();

    /// <summary>Once per frame, on the game's main thread: where every cheat is actually applied.</summary>
    static partial void Tick()
    {
        // A new game and a loaded save both start by resetting the wallet and the item counts, so
        // these hold only inside a running game and pick up again right after it has loaded.
        if (GameSession.Playing)
        {
            HoldCoins(coinsTarget);

            bool countsChanged = HoldCount(ShopItemId.Dynamite, dynamiteTarget);
            countsChanged |= HoldCount(ShopItemId.C4, c4Target);

            // Progress.Changed is what the shop and the hotbar listen to.
            if (countsChanged)
                Progress.NotifyChanged();

            // After the counts: NotifyChanged() re-applies the upgrades, vacuum capacity included.
            HoldVacuumCapacity(vacuumCapacityTarget);
        }

        if (noChargeCooldown)
            ClearChargeCooldown();

        ApplyShredderMultiplier();
    }

    /// <summary>
    /// Once per frame after every Update(): the last point before the next FixedUpdate() at which
    /// what this frame did can still be undone.
    /// </summary>
    static partial void LateTick()
    {
        if (noDebris)
            DropWallDebris();
    }

    // ============================================================
    // Trainer entry points
    // ============================================================

    public static string SetCoins(bool enabled, int value)
    {
        return RunCheat(delegate
        {
            coinsTarget = enabled ? NotNegative(value) : Off;
            return null;
        });
    }

    public static string SetDynamite(bool enabled, int value)
    {
        return RunCheat(delegate
        {
            dynamiteTarget = enabled ? NotNegative(value) : Off;
            return null;
        });
    }

    public static string SetC4(bool enabled, int value)
    {
        return RunCheat(delegate
        {
            c4Target = enabled ? NotNegative(value) : Off;
            return null;
        });
    }

    public static string SetVacuumCapacity(bool enabled, int value)
    {
        return RunCheat(delegate
        {
            vacuumCapacityTarget = enabled ? ((value < 1) ? 1 : value) : Off;
            return null;
        });
    }

    public static string ClearVacuum()
    {
        return RunCheat(delegate
        {
            if (!GameSession.Playing || Vacuum.I == null)
                return "Please load a save first.";

            ClearVacuumTank();
            return null;
        });
    }

    public static string ToggleNoDebris(bool enabled)
    {
        return RunCheat(delegate
        {
            noDebris = enabled;
            return null;
        });
    }

    public static string ToggleNoChargeCooldown(bool enabled)
    {
        return RunCheat(delegate
        {
            noChargeCooldown = enabled;
            return null;
        });
    }

    public static string SetShredderPayoutsMultiplier(bool enabled, float value)
    {
        return RunCheat(delegate
        {
            shredderMultiplierRequest = (enabled && value > 0f) ? value : 1f;
            return ApplyShredderMultiplier();
        });
    }

    // ============================================================
    // Cheats
    // ============================================================

    private static void HoldCoins(int coins)
    {
        if (coins != Off && Wallet.Money != coins)
            moneySetter.Invoke(null, new object[] { coins });
    }

    /// <summary>
    /// The count behind the hotbar slot, the "xN" beside it and PunchRig.Has(), which is what lets the
    /// tool be equipped at all. Dynamite.TryPlace() and C4.TryPlace() spend from it, so holding it is
    /// what makes them free.
    /// </summary>
    private static bool HoldCount(ShopItemId id, int count)
    {
        if (count == Off || Progress.Count(id) == count)
            return false;

        Progress.SetCount(id, count);
        return true;
    }

    /// <summary>
    /// Vacuum.capacity is what Suck(), Collect() and the tank display all read. Progress.Apply() puts
    /// the upgrade's value back on every upgrade, purchase and item change, so it is held. It goes in
    /// through the game's own SetStats(), with the range and range level Progress.Apply() passes, so
    /// the cone and the tube keep their size. SetStats() also sets the suction the game gives a tank
    /// of that size (Progress.SuckRate: the capacity over the flow-rate upgrade's fill time).
    ///
    /// Letting go re-runs Progress.Apply() for the capacity and suction the upgrades actually give.
    /// </summary>
    private static void HoldVacuumCapacity(int capacity)
    {
        if (capacity == Off)
        {
            if (vacuumCapacityHeld)
            {
                vacuumCapacityHeld = false;
                Progress.Apply();
            }
            return;
        }

        vacuumCapacityHeld = true;

        Vacuum vacuum = Vacuum.I;
        if (vacuum == null)
            return;

        if (vacuum.capacity != capacity)
            vacuum.SetStats(vacuum.range, capacity, Progress.Level(UpgradeId.VacuumRange));
    }

    /// <summary>
    /// The tank is StoredTiers - one entry per cube, which is all Stored, Full, the display, Eject()
    /// and the save read. Nothing else counts it, so emptying the list empties the tank. Cubes still
    /// flying into the nozzle land through Collect() afterwards, as they would have anyway.
    /// </summary>
    private static void ClearVacuumTank()
    {
        Vacuum vacuum = Vacuum.I;
        if (GameSession.Playing && vacuum != null)
            vacuum.StoredTiers.Clear();
    }

    /// <summary>
    /// Every cube a wall lets go of - punched, charged-punched, blown by dynamite or C4, or dropped
    /// once nothing holds it up - goes through DebrisPool.SpawnNextStep(), which only queues it in
    /// pending; DebrisPool.FixedUpdate() creates the queued cubes at the next physics step. Nothing
    /// else queues there (the vacuum and the shredder make their cubes through SpawnNow() and Spawn()
    /// directly), and every wall break happens in an Update() - PunchRig's, through the hand's impact
    /// callback, the sledgehammer's, Dynamite's and C4's - so emptying the queue here, after all of them, drops exactly the wall's cubes before any
    /// exists. The wall still breaks and counts as broken; cubes already lying around are left alone.
    /// </summary>
    private static void DropWallDebris()
    {
        DebrisPool pool = DebrisPool.I;
        if (pool == null)
            return;

        if ((object)pool != (object)debrisPool)
        {
            debrisPool = pool;
            debrisPending = (IList)debrisPendingField.GetValue(pool);
        }

        if (debrisPending != null && debrisPending.Count > 0)
            debrisPending.Clear();
    }

    /// <summary>
    /// A charged punch pushes chargeReady ahead by the cooldown upgrade's time, and Update() refuses to
    /// start a new charge until PunchRig's cooldown clock passes it. That clock starts at zero, so
    /// zero is always ready: pulling it back is the whole cheat. The HUD dial reads the same field
    /// through CooldownLeft, so it shows ready too.
    /// </summary>
    private static void ClearChargeCooldown()
    {
        PunchRig rig = PunchRig.I;
        if (rig == null || rig.CooldownLeft <= 0f)
            return;

        chargeReadyField.SetValue(rig, 0f);
    }

    /// <summary>
    /// Brings the shredder's payouts in line with the latest request: back to the game's values
    /// whenever the request changes, then scaled to the new one. Each request is tried once, as it is
    /// made, so a failure is the answer to it - and the request is dropped, so asking again tries
    /// again - rather than repeated every frame. Null, or why the request could not be met.
    /// </summary>
    private static string ApplyShredderMultiplier()
    {
        float wanted = shredderMultiplierRequest;
        if (wanted != shredderMultiplierHandled)
        {
            shredderMultiplierHandled = wanted;
            shredderMultiplierActive = 1f;
            RestoreLayerValues();
            RestoreTreasureValues();

            if (wanted != 1f)
            {
                try
                {
                    ScaleLayerValues(wanted);
                    shredderMultiplierActive = wanted;
                }
                catch (Exception ex)
                {
                    RestoreLayerValues();
                    shredderMultiplierRequest = 1f;
                    shredderMultiplierHandled = 1f;
                    LogException("Shredder Payouts Multiplier failed", ex);
                    return ex.GetType().Name + ": " + ex.Message;
                }
            }
        }

        if (shredderMultiplierActive != 1f)
            ScaleTreasureValues(shredderMultiplierActive);
        return null;
    }

    /// <summary>
    /// The shredder and the hose both pay a cube through RockPay.Pay(), which credits
    /// VoxelWall.TierValue(tier) - plus a share of the dust pool, itself filled with TierValue - times
    /// the income upgrade. TierValue reads the layer table, or for a rock tier under the V2 or V4 rules
    /// one of two rock tables, and nothing but RockPay reads any of them. Scaling all three scales
    /// exactly the cube income, fractions included, whichever rules the save plays by.
    /// </summary>
    private static void ScaleLayerValues(float multiplier)
    {
        VoxelWall.Layer[] layers = VoxelWall.Layers;
        if (layers != null)
        {
            if (baseLayerValues == null)
            {
                baseLayerValues = new float[layers.Length];
                for (int i = 0; i < layers.Length; i++)
                    baseLayerValues[i] = (layers[i] != null) ? layers[i].value : 0f;
            }

            for (int i = 0; i < layers.Length; i++)
            {
                if (layers[i] != null)
                    layers[i].value = baseLayerValues[i] * multiplier;
            }
        }

        ScaleRockValues(rockValuesV2Field, ref baseRockValuesV2, multiplier);
        ScaleRockValues(rockValuesV4Field, ref baseRockValuesV4, multiplier);
    }

    private static void ScaleRockValues(FieldInfo field, ref float[] baseValues, float multiplier)
    {
        float[] values = (field != null) ? field.GetValue(null) as float[] : null;
        if (values == null)
            return;

        if (baseValues == null)
            baseValues = (float[])values.Clone();

        for (int i = 0; i < values.Length && i < baseValues.Length; i++)
            values[i] = baseValues[i] * multiplier;
    }

    private static void RestoreLayerValues()
    {
        if (baseLayerValues != null)
        {
            VoxelWall.Layer[] layers = VoxelWall.Layers;
            if (layers != null)
            {
                for (int i = 0; i < layers.Length && i < baseLayerValues.Length; i++)
                {
                    if (layers[i] != null)
                        layers[i].value = baseLayerValues[i];
                }
            }

            baseLayerValues = null;
        }

        RestoreRockValues(rockValuesV2Field, ref baseRockValuesV2);
        RestoreRockValues(rockValuesV4Field, ref baseRockValuesV4);
    }

    private static void RestoreRockValues(FieldInfo field, ref float[] baseValues)
    {
        if (baseValues == null)
            return;

        float[] values = (field != null) ? field.GetValue(null) as float[] : null;
        if (values != null)
        {
            for (int i = 0; i < values.Length && i < baseValues.Length; i++)
                values[i] = baseValues[i];
        }

        baseValues = null;
    }

    /// <summary>
    /// Shredder.PayTreasure() and the hose's PayTreasure() credit Valuable.value as-is. That field is
    /// read nowhere else and is never saved - a loaded world rebuilds it from the treasure's definition - so a treasure is
    /// scaled once when first seen, and new ones are picked up as the world spawns them.
    /// </summary>
    private static void ScaleTreasureValues(float multiplier)
    {
        List<Valuable> all = Valuable.All;
        if (all == null)
            return;

        for (int i = 0; i < all.Count; i++)
        {
            Valuable treasure = all[i];
            if (treasure == null || baseTreasureValues.ContainsKey(treasure))
                continue;

            baseTreasureValues[treasure] = treasure.value;

            // Plain arithmetic on purpose: the game's mscorlib is stripped, and Math.Min(double,
            // double) is one of the overloads that did not survive.
            double scaled = treasure.value * (double)multiplier;
            treasure.value = (scaled <= 0.0) ? 0 : (scaled >= int.MaxValue) ? int.MaxValue : (int)(scaled + 0.5);
        }

        // Shredded and unloaded treasures are destroyed; drop them so the map does not grow forever.
        if (baseTreasureValues.Count > all.Count)
        {
            deadTreasures.Clear();
            foreach (Valuable treasure in baseTreasureValues.Keys)
            {
                if (treasure == null)
                    deadTreasures.Add(treasure);
            }

            for (int i = 0; i < deadTreasures.Count; i++)
                baseTreasureValues.Remove(deadTreasures[i]);

            deadTreasures.Clear();
        }
    }

    private static void RestoreTreasureValues()
    {
        foreach (KeyValuePair<Valuable, int> entry in baseTreasureValues)
        {
            if (entry.Key != null)
                entry.Key.value = entry.Value;
        }

        baseTreasureValues.Clear();
    }

    // ============================================================
    // Helpers
    // ============================================================

    private static int NotNegative(int value)
    {
        return (value < 0) ? 0 : value;
    }
}
