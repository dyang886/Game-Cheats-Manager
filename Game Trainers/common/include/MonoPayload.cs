// MonoPayload.cs
// The part of a Mono payload that is the same in every game, compiled into each trainer's Mono.dll
// beside its own Mono.cs (Mono.csproj names both). Mono.cs holds the cheats, as the rest of the
// partial class GCMInjection; this holds how they reach the trainer and the game's main thread.
//
//   Initialize()     the trainer's first call: puts MainThreadDispatcher in the game.
//   RunCheat()       every cheat goes through it; see there for the one rule it follows.
//   ReadFromGame()   what a call that answers with data goes through instead.
//   Tick()           optional, in Mono.cs: once per frame on the main thread, after the queued
//                    cheats - where a held cheat re-applies what the game keeps undoing. LateTick()
//                    is the same in LateUpdate. Mono.cs writes them as "static partial void Tick()".
//   Log()            a line for the trainer's console.
//
// What travels where is PayloadChannel.h: a method's return value is its call's answer, and
// MonoBridge carries the log and later failures to the trainer.
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Threading;
using UnityEngine;

/// <summary>
/// Gives the payload a frame of its own: once per frame, on the game's main thread, it runs the cheats
/// the trainer has queued (see GCMInjection.RunCheat), then GCMInjection.Tick().
/// </summary>
public class MainThreadDispatcher : MonoBehaviour
{
    private static MainThreadDispatcher instance;
    private static readonly Queue<Action> queue = new Queue<Action>();

    /// <summary>Plain flag rather than a Unity null check, so the trainer's thread can read it.</summary>
    public static bool Alive { get; private set; }

    /// <summary>From any thread: has the next frame run work.</summary>
    public static void Enqueue(Action work)
    {
        lock (queue)
            queue.Enqueue(work);
    }

    private void Awake()
    {
        if (instance != null)
        {
            Destroy(this);
            return;
        }

        instance = this;
        Alive = true;
        DontDestroyOnLoad(gameObject);
    }

    private void OnDestroy()
    {
        if (instance == this)
        {
            instance = null;
            Alive = false;
        }
    }

    private void Update()
    {
        while (true)
        {
            Action work;
            lock (queue)
            {
                if (queue.Count == 0)
                    break;

                work = queue.Dequeue();
            }

            work.Invoke(); // a queued cheat catches its own exceptions
        }

        GCMInjection.RunFrame();
    }

    private void LateUpdate()
    {
        GCMInjection.RunLateFrame();
    }
}

public static partial class GCMInjection
{
    [DllImport("MonoBridge.dll", CharSet = CharSet.Unicode)]
    private static extern void WriteLog(string text);

    [DllImport("MonoBridge.dll", CharSet = CharSet.Unicode)]
    private static extern void WriteFailure(ulong origin, string text);

    [DllImport("MonoBridge.dll")]
    private static extern ulong CallOrigin();

    /// <summary>Success. Anything else is shown to the user under the trainer's generic line.</summary>
    private const string ResponseOk = "OK";

    /// <summary>Success with data to show, which follows it.</summary>
    private const string ResponseData = "OK:";

    /// <summary>A read the game cannot serve yet. A translations.json key.</summary>
    private const string GameNotResponding = "The game is not responding. Switch back to the game and try again.";

    /// <summary>
    /// The longest a game that is running frames takes to pick a cheat up: several frames, even at a
    /// low frame rate. A cheat still waiting after that is in a game that has stopped running them.
    /// </summary>
    private const int PickUpMs = 300;

    /// <summary>The game has not run a frame yet. A translations.json key, which MonoBridge.cpp answers with too.</summary>
    private const string GameStillLoading = "The game is still loading. Try again in a moment.";

    private const string DispatcherName = "GCM MainThreadDispatcher";

    static partial void Tick();

    static partial void LateTick();

    /// <summary>
    /// The trainer's first call, and the only one MonoBridge makes on the game's main thread: adding an
    /// object from another thread while Unity is still starting crashes the game. A dispatcher already
    /// there is from an earlier run of the trainer, which this payload outlived.
    /// </summary>
    public static string Initialize()
    {
        if (Time.frameCount == 0)
            return GameStillLoading;

        if (GameObject.Find(DispatcherName) != null)
            return ResponseOk;

        GameObject go = new GameObject(DispatcherName);
        go.AddComponent<MainThreadDispatcher>();
        Log("Initialized.");
        return ResponseOk;
    }

    private static void Log(string message)
    {
        WriteLog("[GCMInjection] " + message);
    }

    private static void LogException(string context, Exception ex)
    {
        Log(context + ": " + ex.GetType().Name + ": " + ex.Message + "\n" + ex.StackTrace);
    }

    // ============================================================
    // Running cheats
    // ============================================================

    /// <summary>
    /// Carries a cheat out on the game's main thread - the only thread the game's objects can be used
    /// from - and returns the call's answer: OK when the cheat returns null, otherwise what it
    /// returns, the reason it refused. An exception is a refusal too, and says what it was.
    ///
    /// While the game runs frames, the call waits for the cheat and answers how it went. A game that
    /// pauses while out of focus - which it is whenever the trainer is clicked - runs nothing until it
    /// resumes: the call answers OK at once, and the cheat runs when the game resumes. If it refuses
    /// then, the trainer is told through a failure naming this call, and shows it as it would have on
    /// the click. So a cheat that holds a value records it and has Tick() apply it whenever the game
    /// allows, rather than refusing while it cannot yet; refusing is for one-off actions.
    /// </summary>
    private static string RunCheat(Func<string> cheat)
    {
        if (!MainThreadDispatcher.Alive)
            return Refuse("Please restart the game and the trainer.");

        CheatRequest request = new CheatRequest(cheat, CallOrigin(), true);
        MainThreadDispatcher.Enqueue(request.Run);

        string message;
        if (!request.Await(out message))
        {
            Log("The game is not running frames; the cheat runs once it resumes.");
            return ResponseOk;
        }
        return string.IsNullOrEmpty(message) ? ResponseOk : Refuse(message);
    }

    /// <summary>
    /// Answers with ResponseData followed by what read returns - something only the main thread can
    /// read. A game that is not running frames cannot be read now, so the answer is what the same read
    /// gave the last time it ran. The read still runs once the game resumes, so a read that has never
    /// run is there after switching to the game and back.
    /// </summary>
    private static string ReadFromGame(Snapshot snapshot, Func<string> read)
    {
        if (!MainThreadDispatcher.Alive)
            return Refuse("Please restart the game and the trainer.");

        // Nothing to take back if a late read fails: the call has already answered with what it had.
        CheatRequest request = new CheatRequest(delegate
        {
            snapshot.Value = read();
            return null;
        }, CallOrigin(), false);
        MainThreadDispatcher.Enqueue(request.Run);

        string message;
        if (request.Await(out message) && !string.IsNullOrEmpty(message))
            return Refuse(message);

        string value = snapshot.Value;
        return value == null ? Refuse(GameNotResponding) : ResponseData + value;
    }

    /// <summary>What a ReadFromGame() read gave the last time it ran.</summary>
    private sealed class Snapshot
    {
        public volatile string Value;
    }

    private static string Refuse(string message)
    {
        Log("[!] " + message);
        return message;
    }

    /// <summary>
    /// Runs a cheat, an exception becoming its refusal - with the type as well as the message, since
    /// "Object reference not set to an instance of an object." alone says little.
    /// </summary>
    private static string Attempt(Func<string> cheat)
    {
        try
        {
            return cheat.Invoke();
        }
        catch (Exception ex)
        {
            LogException("Cheat failed", ex);
            return ex.GetType().Name + ": " + ex.Message;
        }
    }

    /// <summary>A cheat on its way through the main thread, and the trainer's thread waiting on it.</summary>
    private sealed class CheatRequest
    {
        private enum State { Queued, Running, Done, Answered }

        private readonly object gate = new object();
        private readonly Func<string> cheat;
        private readonly ulong origin;
        private readonly bool reportLate;
        private State state = State.Queued;
        private string outcome;

        public CheatRequest(Func<string> cheat, ulong origin, bool reportLate)
        {
            this.cheat = cheat;
            this.origin = origin;
            this.reportLate = reportLate;
        }

        /// <summary>On the main thread.</summary>
        public void Run()
        {
            bool answered;
            lock (gate)
            {
                answered = state == State.Answered;
                if (!answered)
                {
                    state = State.Running;
                    Monitor.PulseAll(gate);
                }
            }

            string message = Attempt(cheat);
            if (answered)
            {
                if (!string.IsNullOrEmpty(message))
                {
                    Log("[!] Refused once the game resumed: " + message);
                    if (reportLate)
                        WriteFailure(origin, message);
                }
                return;
            }

            lock (gate)
            {
                outcome = message;
                state = State.Done;
                Monitor.PulseAll(gate);
            }
        }

        /// <summary>
        /// On the trainer's thread. True once the cheat has run, with what it returned in message.
        /// False, with message null, when the game has not picked it up within PickUpMs: it stays
        /// queued and runs when the game resumes, answered for.
        /// </summary>
        public bool Await(out string message)
        {
            lock (gate)
            {
                if (state == State.Queued)
                    Monitor.Wait(gate, PickUpMs);

                if (state == State.Queued)
                {
                    state = State.Answered;
                    message = null;
                    return false;
                }

                while (state != State.Done)
                    Monitor.Wait(gate);

                message = outcome;
                return true;
            }
        }
    }

    // ============================================================
    // The frame
    // ============================================================

    // A List, not a HashSet: HashSet lives in System.Core, which a game's stripped Managed folder may
    // lack. Main thread only.
    private static readonly List<string> reportedFrameFailures = new List<string>();

    internal static void RunFrame()
    {
        try
        {
            Tick();
        }
        catch (Exception ex)
        {
            ReportFrameFailure(ex);
        }
    }

    internal static void RunLateFrame()
    {
        try
        {
            LateTick();
        }
        catch (Exception ex)
        {
            ReportFrameFailure(ex);
        }
    }

    /// <summary>
    /// A held cheat's upkeep that throws has no call to answer, so the trainer is told through a
    /// failure of no call - once for each different failure, not every frame it happens again.
    /// </summary>
    private static void ReportFrameFailure(Exception ex)
    {
        string message = ex.GetType().Name + ": " + ex.Message;
        if (reportedFrameFailures.Contains(message))
            return;

        reportedFrameFailures.Add(message);
        LogException("A held cheat failed", ex);
        WriteFailure(0, message);
    }
}
