using System;
using System.Collections.Generic;
using System.Reflection;
using UnityEngine;

public static partial class GCMInjection
{
    private const float SpikeImmunitySeconds = 1f;

    private static bool godModeEnabled;
    private static bool godModeOriginalCaptured;
    private static bool godModeOriginalUseNoFail;

    private static bool gameSpeedEnabled;
    private static float gameSpeed = 1f;
    private static bool gameSpeedOriginalCaptured;
    private static float gameSpeedOriginalCurrent = 1f;
    private static float gameSpeedOriginalNext = 1f;

    private static bool autoPlayEnabled;
    private static scrController autoPlayGuardedController;
    private static bool autoPlayOriginalKeyLimiter;
    private static int autoPlayOriginalMaxKeys;

    static partial void Tick()
    {
        ApplyAutoPlay();

        if (godModeEnabled)
            ApplyGodMode();

        if (gameSpeedEnabled)
            ApplyGameSpeedMultiplier();
    }

    // ============================================================
    // Trainer entry points
    // ============================================================

    public static string ToggleAutoPlay(bool enabled)
    {
        return RunCheat(delegate
        {
            autoPlayEnabled = enabled;
            ApplyAutoPlay();

            Log("Auto Play " + (enabled ? "enabled" : "disabled") + ".");
            return null;
        });
    }

    public static string ToggleGodMode(bool enabled)
    {
        return RunCheat(delegate
        {
            godModeEnabled = enabled;

            if (enabled)
            {
                CaptureGodModeOriginal();
                ApplyGodMode();
            }
            else
            {
                RestoreGodMode();
            }

            Log("God Mode " + (enabled ? "enabled" : "disabled") + ".");
            return null;
        });
    }

    public static string SetGameSpeedMultiplier(bool enabled, float value)
    {
        return RunCheat(delegate
        {
            gameSpeedEnabled = enabled;
            gameSpeed = NormalizeMultiplier(value);

            if (enabled)
            {
                CaptureGameSpeedOriginal();
                ApplyGameSpeedMultiplier();
            }
            else
            {
                RestoreGameSpeedMultiplier();
            }

            Log("Game Speed Multiplier " + (enabled ? "set to " + gameSpeed + " (applies when the level starts)" : "disabled") + ".");
            return null;
        });
    }

    /// <summary>Clears the level at 100% completion, leaving the accuracy the player actually earned.</summary>
    public static string FinishLevel()
    {
        return RunCheat(delegate { return CompleteCurrentLevel(purePerfect: false); });
    }

    /// <summary>Clears the level at 100% completion and rewrites the run as a pure perfect clear.</summary>
    public static string FinishLevelPerfectly()
    {
        return RunCheat(delegate { return CompleteCurrentLevel(purePerfect: true); });
    }

    // ============================================================
    // Cheat implementations
    // ============================================================

    /// <summary>
    /// Drives the game's own autoplay, and keeps the resulting run out of the save file.
    ///
    /// scrController.Awake clears RDC.auto on every level load and restart, so holding the toggle on
    /// means re-asserting it each frame. It is only asserted while gameworld is true: menus and the
    /// hub run a scrController and let you move over tiles too, but leave that flag false.
    ///
    /// The game has no autoplay guard of its own - RDC.auto never reaches Save or SaveCustom - so
    /// this borrows the flag it does use to disqualify a run: scrController.unlockKeyLimiter, which
    /// makes scrMistakesManager.Save return before it writes anything. SaveCustom pairs that flag
    /// with a key count, so CLS levels need both. Awake re-seeds unlockKeyLimiter from
    /// GCS.useUnlockKeyLimiter alongside noFail, so neither flag can leak into a later level.
    /// </summary>
    private static void ApplyAutoPlay()
    {
        scrController controller = ADOBase.controller;

        if (autoPlayEnabled && controller != null && controller.gameworld)
        {
            if (autoPlayGuardedController != controller)
            {
                autoPlayGuardedController = controller;
                autoPlayOriginalKeyLimiter = controller.unlockKeyLimiter;
                autoPlayOriginalMaxKeys = controller.maximumUsedKeys;
            }

            RDC.auto = true;
            controller.unlockKeyLimiter = true;

            // Only custom levels need the key count, and it shows up on the results screen once it
            // passes 10 - so leave it alone everywhere it is not load-bearing.
            if (ADOBase.isCLSLevel && controller.maximumUsedKeys <= 1000)
                controller.maximumUsedKeys = 1001;

            ClearPendingSectionMedals();
            return;
        }

        if (autoPlayGuardedController == null)
            return;

        // Switched off inside the level we were driving; hand everything back. A level change needs
        // no undo - that controller is already gone and its replacement re-seeds both flags.
        if (autoPlayGuardedController == controller)
        {
            RDC.auto = false;
            controller.unlockKeyLimiter = autoPlayOriginalKeyLimiter;
            controller.maximumUsedKeys = autoPlayOriginalMaxKeys;
        }

        autoPlayGuardedController = null;
    }

    /// <summary>
    /// Keeps the DLC section medals out of an autoplayed run. They never go through
    /// scrMistakesManager.Save, so unlockKeyLimiter does not cover them: each Taro level's script
    /// judges a section into its own *_Stats.sectionStats list, and TaroBGScript.SaveMedals writes
    /// that list to Persistence at the results screen and from the pause menu.
    ///
    /// Autoplay actually makes this worse on its own - the mistake trackers those scripts keep are
    /// all written behind "&amp;&amp; !RDC.auto", so with autoplay on nothing ever marks a section as
    /// flawed and every section is judged a gold 3. Since SaveMedals only ever raises a medal
    /// (newMedals[i] &gt; stored[i]), holding the list at zero makes the write a no-op.
    ///
    /// GCS.pauseMedalStatsCurrent is the same List instance the running level's script judges into -
    /// each level's Awake points it at its own stats - so clearing it covers both save paths.
    /// </summary>
    private static void ClearPendingSectionMedals()
    {
        List<int> sectionMedals = GCS.pauseMedalStatsCurrent;
        if (sectionMedals == null)
            return;

        for (int i = 0; i < sectionMedals.Count; i++)
        {
            if (sectionMedals[i] != 0)
                sectionMedals[i] = 0;
        }
    }

    private static void ApplyGodMode()
    {
        // scrController.Awake copies GCS.useNoFail into scrController.noFail, so setting both keeps
        // God Mode alive across level loads and restarts.
        GCS.useNoFail = true;

        scrController controller = ADOBase.controller;
        if (controller == null)
            return;

        controller.noFail = true;

        // scrPlayer.Die skips the whole noFail branch when it is called with hitbox: true, so
        // hitbox deaths need their own cover. Laser beams (LaserSpawner) check
        // freeroamInvulnerability, which the game's own No Fail sets in scrController.Awake.
        // Spikes check the planet's i-frames, a plain countdown field we keep topped up. The kill
        // floors in the Divine Intervention level check neither, so they still kill.
        controller.freeroamInvulnerability = true;

        foreach (scrPlayer player in ADOBase.playerManager)
        {
            if (player == null || player.planetarySystem == null || player.planetarySystem.planetList == null)
                continue;

            foreach (scrPlanet planet in player.planetarySystem.planetList)
            {
                if (planet != null && planet.iFrames < SpikeImmunitySeconds)
                    planet.iFrames = SpikeImmunitySeconds;
            }
        }
    }

    private static void CaptureGodModeOriginal()
    {
        if (godModeOriginalCaptured)
            return;

        godModeOriginalUseNoFail = GCS.useNoFail;
        godModeOriginalCaptured = true;
    }

    private static void RestoreGodMode()
    {
        if (godModeOriginalCaptured)
        {
            GCS.useNoFail = godModeOriginalUseNoFail;
            godModeOriginalCaptured = false;
        }

        scrController controller = ADOBase.controller;
        if (controller != null)
        {
            controller.noFail = GCS.useNoFail;

            // The game's own pair of sources for it: its No Fail, and the player's setting.
            controller.freeroamInvulnerability = controller.noFail || Persistence.freeroamInvulnerability;
        }

        // Leftover i-frames run themselves out within a second.
    }

    /// <summary>
    /// Drives the game's Speed Trial multiplier. The conductor bakes it into song.pitch once, when
    /// the level is set up, and every tile's entry time is precomputed from that pitch - so this
    /// takes effect on the next level start or restart rather than mid-run.
    /// </summary>
    private static void ApplyGameSpeedMultiplier()
    {
        GCS.currentSpeedTrial = gameSpeed;
        GCS.nextSpeedRun = gameSpeed;
    }

    private static void CaptureGameSpeedOriginal()
    {
        if (gameSpeedOriginalCaptured)
            return;

        gameSpeedOriginalCurrent = GCS.currentSpeedTrial;
        gameSpeedOriginalNext = GCS.nextSpeedRun;
        gameSpeedOriginalCaptured = true;
    }

    private static void RestoreGameSpeedMultiplier()
    {
        if (!gameSpeedOriginalCaptured)
            return;

        GCS.currentSpeedTrial = gameSpeedOriginalCurrent;
        GCS.nextSpeedRun = gameSpeedOriginalNext;
        gameSpeedOriginalCaptured = false;
    }

    /// <summary>
    /// Ends the level on the end portal. Shared by both finish actions; purePerfect additionally
    /// rewrites the run as a flawless clear and asserts the stats that go with it. Null when the
    /// level was finished, otherwise the reason it was not.
    /// </summary>
    private static string CompleteCurrentLevel(bool purePerfect)
    {
        scrController controller = ADOBase.controller;
        if (controller == null || !controller.gameworld)
            return "Please start a level first.";

        if (controller.currentState == States.Won || controller.currentState == States.Fail ||
            controller.currentState == States.Fail2)
            return "The level has already ended.";

        CancelPressToStartWait(controller);
        TeleportToEndPortal(controller);

        if (purePerfect)
            MarkRunAsPurePerfect(controller);
        else
            MarkRunAsComplete(controller);

        // Deliberately not scrController.BeatLevel(): that calls OnLandOnPortal and then
        // PortalTravelAction back to back, which skips straight past the results screen into the
        // level transition. Landing on the end portal normally only calls OnLandOnPortal, and
        // Won_Update fires the transition once the player presses a key.
        controller.OnLandOnPortal(controller.planetRed, Portal.EndOfLevel, null);

        if (purePerfect)
        {
            GrantTaroMedals(controller);
            SavePurePerfectResult(controller);
        }
        else
        {
            SaveLevelCompletion(controller);
        }

        Log(purePerfect ? "Finished the current level as a pure perfect run." : "Finished the current level.");
        return null;
    }

    /// <summary>
    /// Makes the run read as having reached the last tile, which is what puts completion at 100%:
    /// percentComplete is derived from currentSeqID inside CalculatePercentAcc, and
    /// EndscreenLanterns only lights the completion lantern at percentComplete >= 1. The level is
    /// over right after this, and scrController.Awake resets currentSeqID on the next load.
    ///
    /// The skipped tiles cost nothing: OnLandOnPortal calls RegisterDeadTiles(currentSeqID) only for
    /// a player who is not alive, and that counts the tiles from currentSeqID to the end, which on
    /// the final tile is that tile at most.
    /// </summary>
    private static void MarkRunAsComplete(scrController controller)
    {
        if (ADOBase.lm != null && ADOBase.lm.listFloors != null && ADOBase.lm.listFloors.Count > 0)
            controller.currentSeqID = ADOBase.lm.listFloors.Count - 1;

        foreach (scrMarginTracker tracker in scrMistakesManager.marginTrackers)
        {
            if (tracker != null)
                tracker.CalculatePercentAcc();
        }
    }

    /// <summary>
    /// Records the clear for a plain finish, mirroring the completion write Save and SaveCustom make
    /// on a win. Accuracy is deliberately left alone: it is whatever the player actually earned, and
    /// Save already stores it when it beats the record. Writing completion here covers the runs where
    /// Save bails out first - an autoplayed one, or God Mode with logged deaths.
    /// </summary>
    private static void SaveLevelCompletion(scrController controller)
    {
        if (ADOBase.isCLSLevel)
        {
            if (ADOBase.customLevel == null || ADOBase.customLevel.levelData == null)
                return;

            Persistence.SetCustomWorldCompletion(ADOBase.customLevel.levelData.Hash, 1f);
        }
        else
        {
            if (!ADOBase.isOfficialLevel || !controller.isbosslevel || controller.isPuzzleRoom ||
                GCS.practiceMode || GCS.d_booth)
                return;

            Persistence.SetPercentCompletion(scrController.currentWorld, 1f, scrController.coopMode);
        }

        Persistence.Save(instant: true);
    }

    /// <summary>
    /// Rewrites the accuracy trackers so the run reads as a full pure perfect clear.
    ///
    /// The game scores a run hit by hit: one entry per tile the player hits (lm.PlayerHitFloors),
    /// XPerfect being the best; Auto, Midspin and Multipress entries for tiles the game judges
    /// itself; misses (TooEarly, FailMiss) as extra entries; skipped or dead tiles as FailedFloor.
    /// So the entries are rebuilt as one XPerfect per player tile, keeping the game's own Auto,
    /// Midspin and Multipress entries (perfect already), and the counters CalculatePercentAcc and
    /// the X-score read are set to match. scrMarginTracker.IsAllPurePerfect then passes (no
    /// FailedFloor, every entry perfect, not started from a checkpoint), and percentXAcc and xScore
    /// come out at their maximum.
    /// </summary>
    private static void MarkRunAsPurePerfect(scrController controller)
    {
        int playerTiles = CountPlayerHitTiles();

        MarkRunAsComplete(controller);

        foreach (scrMarginTracker tracker in scrMistakesManager.marginTrackers)
        {
            if (tracker == null || tracker.hitMargins == null)
                continue;

            List<HitMargin> hits = new List<HitMargin>();
            foreach (HitMargin hit in tracker.hitMargins)
            {
                if (hit.IsPerfect() && !hit.IsPlayerHitMargin())
                    hits.Add(hit);
            }

            for (int i = 0; i < playerTiles; i++)
                hits.Add(HitMargin.XPerfect);

            tracker.hitMargins = hits;
            Array.Clear(tracker.hitMarginsCount, 0, tracker.hitMarginsCount.Length);
            foreach (HitMargin hit in hits)
                tracker.hitMarginsCount[(int)hit]++;

            tracker.playerHitMarginCount = playerTiles;
            tracker.xScore = playerTiles * HitMargin.XPerfect.ToXScore();
            tracker.lastAddedHitMargin = HitMargin.XPerfect;
            tracker.lastCheckpointHitMargin = null;
            tracker.lastHitMarginsSize = 0;
            tracker.lastXScore = 0;
            tracker.lastPlayerHitMarginCount = 0;
            tracker.startSeqID = 0;
            tracker.deaths = 0;

            tracker.CalculatePercentAcc();
        }

        // IsAllPurePerfect rejects runs started from a checkpoint, and percentXAcc is scaled down by
        // every checkpoint used.
        controller.startedFromCheckpoint = false;
        scrController.checkpointsUsed = 0;

        if (ADOBase.customLevel != null)
            ADOBase.customLevel.checkpointsUsed = 0;
    }

    /// <summary>
    /// Counts the tiles a real playthrough registers a player hit on: lm.PlayerHitFloors (every
    /// tile after the first that the game does not play itself and that is not a midspin), the
    /// list scrMarginTracker scores against - maxXScore and maxPossibleXAcc both read its Count.
    /// It is rebuilt first, as the game does when it sets a level up, so it matches the level.
    /// </summary>
    private static int CountPlayerHitTiles()
    {
        scrLevelMaker lm = ADOBase.lm;
        if (lm == null || lm.listFloors == null)
            return 0;

        lm.UpdatePlayerHitFloors();
        return lm.PlayerHitFloors.Count;
    }

    /// <summary>
    /// Disarms the "press a key to begin" wait. scrController.WaitForStartCo parks on that prompt
    /// and, once it finally sees an input, runs the whole level start sequence - ShowGetReady,
    /// conductor.Rewind and Start, Start_Rewind. Finishing the level while it is still parked leaves
    /// it armed, so the next click starts the level underneath the results screen with the planet
    /// stranded on the end tile and no way out but quitting.
    ///
    /// The coroutine cancels itself when waitForStartCoCallCount moves under it - it yield breaks and
    /// hides the prompt on its way out - which is how a second WaitForStartCo call retires the first.
    /// Bumping that counter is the game's own cancel signal, so use it rather than reimplementing the
    /// teardown.
    /// </summary>
    private static void CancelPressToStartWait(scrController controller)
    {
        // scrController.Start parks in States.Start until the level actually begins.
        if (controller.currentState != States.Start)
            return;

        FieldInfo callCount = typeof(scrController).GetField("waitForStartCoCallCount",
            BindingFlags.NonPublic | BindingFlags.Instance);

        if (callCount == null)
        {
            // Renamed by a game update - fall back to killing the coroutine outright. scrController
            // only ever runs WaitForStartCo and ResetCustomLevel, so nothing else is lost.
            Log("[!] scrController.waitForStartCoCallCount not found; stopping coroutines instead.");
            controller.StopAllCoroutines();
            return;
        }

        callCount.SetValue(controller, (int)callCount.GetValue(controller) + 1);
    }

    /// <summary>
    /// Parks every player on the level's final tile so the results screen is not sitting on top of a
    /// level that is still running. scrController.Scrub is the game's own jump-to-tile, used by
    /// practice mode and the editor; it walks the planetary system to the tile and scrubs the music
    /// with it.
    /// </summary>
    private static void TeleportToEndPortal(scrController controller)
    {
        scrLevelMaker lm = ADOBase.lm;
        if (lm == null || lm.listFloors == null || lm.listFloors.Count == 0)
            return;

        int lastFloor = lm.listFloors.Count - 1;

        // Scrub walks floorNum backwards while the tile is freeroam, but never re-reads the tile, so
        // a freeroam final tile would send it all the way down to tile 1. Skip the teleport there.
        if (lm.listFloors[lastFloor] != null && lm.listFloors[lastFloor].freeroam)
        {
            Log("Level ends on a freeroam tile - skipping the teleport to the end portal.");
            return;
        }

        try
        {
            controller.Scrub(lastFloor, forceDontStartMusicFourTilesBefore: true);
            PlacePlayersOnFloor(controller, lm.listFloors[lastFloor]);
        }
        catch (Exception ex)
        {
            LogException("Teleport to the end portal failed", ex);
        }
        finally
        {
            // Scrub pauses the AudioListener before scrubbing the music and only unpauses it inside
            // its "Vfx" object branch, so it can leave the game muted. Undo that unconditionally.
            AudioListener.pause = false;
        }
    }

    /// <summary>
    /// Scrub hands scrPlanet.ScrubToFloorNumber a movePos of "(bool)ADOBase.customLevel ||
    /// RDC.debug", so on an official level it updates the planet's tile without ever moving its
    /// transform - the running game only looks right because the next frames drag the planet along.
    /// Nothing drags it before the level has started, leaving the player sitting on tile 0, so do
    /// the move (and the camera snap Scrub also skips outside debug) ourselves.
    /// </summary>
    private static void PlacePlayersOnFloor(scrController controller, scrFloor floor)
    {
        if (floor == null)
            return;

        Vector3 position = floor.stickToFloor ? floor.transform.position : floor.startPos;

        foreach (scrPlayer player in ADOBase.playerManager)
        {
            if (player == null || player.planetarySystem == null)
                continue;

            scrPlanet chosen = player.planetarySystem.chosenPlanet;
            if (chosen == null)
                continue;

            chosen.transform.position = position;
            chosen.Update_RefreshAngles();
        }

        scrPlanet cameraTarget = controller.playerOne != null && controller.playerOne.planetarySystem != null
            ? controller.playerOne.planetarySystem.chosenPlanet
            : null;

        if (controller.camy != null && cameraTarget != null)
            controller.camy.ViewObjectInstant(cameraTarget.transform);
    }

    /// <summary>
    /// Writes the run through the same Persistence setters scrMistakesManager.Save and SaveCustom
    /// use, but without their "only if it beats the stored value" guards. Those guards mean a stored
    /// accuracy that is higher than the level's true maximum - Persistence.CompleteWorld parks a flat
    /// 1.1f there, and RecoverSaveDataFromAchievements a flat 1f - can never be corrected downwards,
    /// so the hub would keep showing a placeholder next to a gold label. A pure perfect clear is by
    /// definition the level's ceiling, so we assert the values instead of comparing them.
    /// </summary>
    private static void SavePurePerfectResult(scrController controller)
    {
        scrMistakesManager mistakesManager = ADOBase.playerManager.mistakesManager;
        if (mistakesManager == null)
            return;

        if (ADOBase.isCLSLevel)
        {
            if (ADOBase.customLevel == null || ADOBase.customLevel.levelData == null)
                return;

            string hash = ADOBase.customLevel.levelData.Hash;
            Persistence.SetCustomWorldCompletion(hash, 1f);
            Persistence.SetCustomWorldAccuracy(hash, mistakesManager.percentAcc);
            Persistence.SetCustomWorldXAccuracy(hash, mistakesManager.percentXAcc);
            Persistence.SetCustomWorldIsHighestPossibleAcc(hash, isHighest: true);
            Persistence.SetCustomWorldBestXScore(hash, FirstTrackerXScore());
        }
        else
        {
            // Only boss levels reach Save at all; the numbered levels of a world just bump tutorial
            // progress, and there is no per-level accuracy to write.
            if (!ADOBase.isOfficialLevel || !controller.isbosslevel || controller.isPuzzleRoom ||
                GCS.practiceMode || GCS.d_booth)
                return;

            bool coop = scrController.coopMode;
            int world = scrController.currentWorld;
            Persistence.SetPercentCompletion(world, 1f, coop);
            Persistence.SetBestPercentAccuracy(world, mistakesManager.percentAcc, coop);
            Persistence.SetBestPercentXAccuracy(world, mistakesManager.percentXAcc, coop);
            Persistence.SetIsHighestPossibleAcc(world, isHighest: true, coop);
            Persistence.SetBestXScore(world, FirstTrackerXScore(), coop);
        }

        // Persistence.Save() normally defers behind a 0.5s coroutine that the level transition can
        // outlive; flush it here so the result is on disk before the scene changes.
        Persistence.Save(instant: true);

        Log("Saved pure perfect: accuracy " + mistakesManager.percentAcc.ToString("0.0000") +
            ", xAccuracy " + mistakesManager.percentXAcc.ToString("0.0000") + ".");
    }

    /// <summary>
    /// The one piece of scrController.BeatLevel worth keeping now that we call OnLandOnPortal
    /// directly: clearing a Taro DLC boss level awards its medals.
    /// </summary>
    private static void GrantTaroMedals(scrController controller)
    {
        if (!scrController.currentWorldString.IsTaro() || !controller.isbosslevel || controller.isPuzzleRoom)
            return;

        int medalCount = WorldData.dict[scrController.currentWorldString].medalCount;
        int[] medals = new int[medalCount];
        for (int i = 0; i < medalCount; i++)
            medals[i] = 3;

        Persistence.SetMedalsForDLCLevel(scrController.currentWorldString, medals);
    }

    // ============================================================
    // Helpers
    // ============================================================

    /// <summary>The X-score Save and SaveCustom record: the first player's.</summary>
    private static int FirstTrackerXScore()
    {
        scrMarginTracker[] trackers = scrMistakesManager.marginTrackers;
        return trackers != null && trackers.Length > 0 && trackers[0] != null ? trackers[0].xScore : 0;
    }

    private static float NormalizeMultiplier(float value)
    {
        if (float.IsNaN(value) || float.IsInfinity(value))
            return 1f;

        return Math.Max(0.01f, value);
    }
}
