## Creating a Trainer

This is the process for building a new trainer in this repo. It is written for an agent picking up a request like *"make a trainer for &lt;game&gt;"*.

A trainer is a manifest in `CMakeLists.txt` and an option list in `main.cpp`. Everything else is shared, the window included: [common/include/TrainerApp.h](../common/include/TrainerApp.h) draws it with Dear ImGui and lays it out from the option list, so a trainer has no window code and no layout settings. [Rhythm Doctor Trainer](../trainers/Rhythm%20Doctor%20Trainer/) is the reference implementation of the folder. For each UI pattern it does not use, [`main.cpp`](#maincpp) names a trainer that does.

Every folder in `trainers/` is built this way, and their `trainer.h` and payload files are the best reference you have for how to reach into a given runtime — read them freely.

---

### What the build needs

- Visual Studio 2022 with the C++ desktop workload (`build_trainers.ps1` generates for it), and CMake 3.15 or later on `PATH`
- the .NET SDK, for `mono` payloads
- a Python environment at `.venv` with the build's packages — the build runs it to subset fonts and prune UE SDKs:

```powershell
python -m venv .venv
.venv\Scripts\python -m pip install -r scripts\requirements.txt
```

The UI needs nothing installed: Dear ImGui is vendored in `common/imgui` and draws with Direct3D 11, which Windows 10 and later have.

The tools a game is researched with (decompilers, dumpers, the native toolchain) are not needed to build, only to make a new trainer. `.\scripts\setup_tools.ps1` puts them in `tools/` (gitignored). Each is pinned to a version and checked against a hash, and [Step 2](#step-2--determine-the-architecture-and-runtime-then-decide-whether-it-is-possible) lists which runtime needs which.

**The repo is public, and a few things this doc mentions exist only on the maintainer's machine**, gitignored:

- `scripts/maintainer/` — publishing: keeping `data/gcm_trainers.json`, the list GCM offers trainers from. A clone builds without it and never touches that file; see `DATE` in [Step 3](#cmakeliststxt).
- The games themselves. A `mono` payload compiles against the game's own assemblies, at the path in its `Mono.csproj` — for the existing trainers, the maintainer's install. To build one of those on another machine, point its `HintPath`s at your copy of the game first. Without the game there, the payload check in [Step 6](#step-6--build-and-verify) is skipped.

Wherever a step depends on one of these, it says what a clone does instead.

---

### Step 1 — Get the game path and the feature list from the user

**Two things must come from the user before you do anything else:**

1. **Where the game is installed.** Either an exact path (`D:\Program Files\Steam\steamapps\common\Rubinite`) or a description specific enough to resolve in one or two directory listings ("it's in my SteamLibrary on E:").
2. **What the cheats should do.** A list of options, each with whether it is a toggle or an apply, and any behaviour the user already knows about the game that constrains it.

> ### ⚠ If the game path is missing, stop and ask
>
> Do not scan the filesystem for it. Do not guess the install root from the game's name, and do not walk every drive looking for a matching folder. Ask the user, and wait.
>
> The path is not a convenience — it is load-bearing. It determines the architecture, the runtime, which tool you dump with, the game version in the manifest, and for Mono trainers it is written **literally into `Mono.csproj`** as the `HintPath` of every assembly reference. A wrong path produces a trainer that compiles against the wrong game.

The feature list matters just as much. "Make a trainer for X" without one leaves you guessing at both the option list and how much of the game you need to understand. Ask for it in the same breath as the path.

---

### Step 2 — Determine the architecture and runtime, then decide whether it is possible

With the path in hand, inspect the install directory. You are answering two questions: **x64 or x86**, and **which of the five runtimes** this game is.

Architecture comes from the PE header of the game executable — the `Machine` field, `0x8664` for x64 and `0x14c` for x86. For Unity games a `<Game>_Data/Mono/x86` or `.../x86_64` folder says the same thing.

Runtime is decided by what is on disk:

| Evidence in the install directory | `RUNTIME` | Base class |
|---|---|---|
| `<Game>_Data/Managed/Assembly-CSharp.dll`, `mono-2.0-bdwgc.dll` | `mono` | `MonoBase` |
| `GameAssembly.dll` + `<Game>_Data/il2cpp_data/Metadata/global-metadata.dat` | `il2cpp` | `Il2CppBase` |
| `Engine/`, `<Game>/Binaries/Win64/`, `.pak` files | `ue` | `UEBase` |
| Electron / NW.js / Chromium layout, `resources/app.asar` | `cdp` | `CDPBase` |
| A native executable with none of the above | `none` | `TrainerBase` |

For `mono`, the same listing answers one more question: **which .NET level the game was built at.** Look in `<Game>_Data/Managed/` for `netstandard.dll`. With it, the game is at Unity's .NET Standard level; with only `mscorlib.dll`, it is at the .NET Framework level. This decides the payload's target framework — see [The payload](#the-payload) — and getting it wrong produces a payload that builds cleanly and fails on every cheat in-game.

> ### ⚠ A `none` trainer is found live, never invented
>
> A `none` trainer has no managed metadata and no injected payload. It reaches the game through AOB-located code caves and byte patches and through pointer chains from static roots — and none of that is derivable from the files on disk. It comes from a live session: the game running, the user changing a value when asked, Cheat Engine scanning and watching for what changed.
>
> **Follow [native_trainer_discovery.md](native_trainer_discovery.md) for this runtime.** Do not invent offsets, do not copy a pointer chain or signature from another game or another build, and do not ship a cheat that was not proven in the running game before it went into `trainer.h`. A cheat that cannot be found that way is reported to the user as not done, with what was tried.
>
> `none` needs the user at the game for the whole session — they make the game change state, and the session cannot proceed without them. Say so up front.

For every runtime, confirm you have the tool you need before promising anything. They live in `tools/`, which is gitignored. `.\scripts\setup_tools.ps1` fills it; `-Only <name>` sets up just one tool:

| Runtime | Tool (`-Only` name) | Produces |
|---|---|---|
| `mono` | `tools/ILSpy/ilspycmd.exe` (`ilspy`) | C# source from `Assembly-CSharp.dll` |
| `il2cpp` | `tools/Il2CppDumper/Il2CppDumper.exe` (`il2cppdumper`), or `tools/Cpp2IL/Cpp2IL.exe` (`cpp2il`) | `dump.cs`, method addresses, metadata |
| `ue` | `tools/Dumper-7/x64/Release/Dumper-7.dll` (`dumper7`), injected into the running game | a C++ SDK of the game's reflected classes |
| `cdp` | the game's own DevTools endpoint | live JS objects, read at runtime |
| `none` | your own Cheat Engine 7.7 and `tools/native/` (`native`); the scripts in `scripts/native/` | RTTI class map, then live scans, watches and verified patches |

Put the tool's output in a folder **inside the game's install directory**, not in this repo — dumps are large, game-specific and disposable.

For `mono`, dump with `tools\ILSpy\ilspycmd.exe -p -o "<game dir>\GCM_Dump" "<Game>_Data\Managed\Assembly-CSharp.dll"`.

For `il2cpp`, Il2CppDumper refuses metadata newer than it knows ("not a supported version[39]" for Unity 6000.3). Use Cpp2IL for those games. Run it from inside `GCM_Dump`, since it loads plugins from the current folder: `tools\Cpp2IL\Cpp2IL.exe --game-path "<game dir>" --exe-name "<Game>" --use-processor attributeinjector,callanalyzer --output-as diffable-cs --output-to "<game dir>\GCM_Dump\cpp2il"`. Each method then carries its address and the methods that call it directly. A method with no direct callers is either reached indirectly or inlined. Indirect means Unity calls it (such as `Update`), or it's called through a virtual method or a delegate. Inlined means its code was copied into its caller, so hooking it does nothing. Check which one in the disassembly before you rely on a hook.

For `ue`, Dumper-7 writes its SDK to `C:\Dumper-7` unless a `Dumper-7.ini` beside the game's exe says otherwise. This one sends it to a `GCM_Dump` folder there:

```ini
[Settings]
SDKGenerationPath=GCM_Dump
```

Report the architecture, the runtime (and for `mono`, the .NET level) and your go/no-go before you start writing code.

---

### Step 3 — Create the trainer folder

The folder name is the trainer's identity. It becomes the product name, the executable name, the window title and that title's key in `translations.json`, so name it `<Game Name> Trainer` exactly as it should appear.

> **A colon cannot appear in a Windows path, so `_` stands in for `": "`.** A game called *MIO: Memories in Orbit* lives in `MIO_Memories in Orbit Trainer/` and ships as `MIO_Memories in Orbit Trainer.exe`, but its window title and its `translations.json` key are `MIO: Memories in Orbit Trainer`. `add_trainer()` restores the colon when it derives the display name, so the folder is the only place the underscore appears. Do not use `_` for anything else in a folder name.

The root `CMakeLists.txt` globs `trainers/*/CMakeLists.txt`, so dropping the folder in is all the registration there is.

A trainer is **seven files** (plus its payload source):

```
trainers/<Game> Trainer/
    CMakeLists.txt      the manifest - one add_trainer() call
    main.cpp            the option list, and nothing else
    trainer.h           class Trainer : public <Runtime>Base - the cheat logic
    translations.json   en_US and zh_CN, one entry per user-visible string
    logo.jpg            cover art, this exact filename
    Mono.cs             payload, for RUNTIME mono (or IL2CPP.cpp / UE.cpp; cdp and none have none)
    Mono.csproj         for RUNTIME mono only
```

Nothing else belongs in the folder. `resources.rc` is generated into the build tree, the font subset is built into the build tree, and `Mono.dll` is compiled and staged there too. If you see any of those three appear in the source folder, something is wrong.

`logo.jpg` is the cover, shown at the top left fitted into 200 × 300 with its aspect ratio kept. A portrait 2:3 image fills that space; a wide logo works too and just takes less height.

#### `CMakeLists.txt`

```cmake
add_trainer(
    ARCH            x64
    RUNTIME         mono
    DATE            "2026.12.7"
    GAME_VERSION    "1.1.1"
    TRAINER_VERSION "1.0"
)
```

> **`GAME_VERSION` is the game's own version, and nothing else.** Sometimes it is easy — a Unity game usually carries it in `<Game>_Data/globalgamemanagers`, and a Steam install has a `buildid` in its `appmanifest_*.acf`. Often it is not: plenty of games only show their version on a title screen or an options menu, with nothing in the install directory that matches it. **When you cannot find it, ask the user to supply it** — they can read it off the running game in seconds. **A game that has no version at all** — nothing on screen, in its files or in its patch notes — gets the date the build the trainer targets went live, as `YYYY.M.D` like `DATE` (for a Steam game, when that build reached the public branch), so a user can still tell whether the game has updated since. Never substitute something that merely looks like a version: the Unity or Unreal engine version, the Steam build id, or an assembly version are all the wrong number, and a trainer that claims to target "6000.3.10f1" tells the user nothing about whether it matches their copy of the game.

> **`DATE` is the trainer's release date** — today's date, `YYYY.M.D` without leading zeros, for a new trainer and for every update you hand back. It is the version `data/gcm_trainers.json` — the list GCM offers trainers from — gives the trainer, and on the maintainer's machine a **Release build writes it there**: it adds the entry for a new trainer (among the GCM trainers at the top, alphabetically, `index` renumbered) or updates the version of an existing one. Change it in the manifest, never in the registry, which the next Release build would overwrite anyway.
>
> **In a clone, the registry is not your concern.** The script that writes it is in `scripts/maintainer/`, which is not in the public repo, so the build skips that step and leaves `gcm_trainers.json` alone. `DATE` is still required: set it all the same.

Every field above is required and nothing defaults — that is deliberate, so the manifest is a complete description of the trainer. Nothing about the window is set here: there is no size, gap or alignment to choose, because the window is laid out from the option list (see [`main.cpp`](#maincpp)). The optional flags are `TRANSLATION_EXTRA`, `IL2CPP_API` and `SDK_SOURCES`. The full contract, including what each runtime links and builds, is documented in [cmake/AddTrainer.cmake](../cmake/AddTrainer.cmake).

#### `main.cpp`

The option list, and genuinely nothing else — no window, no widget geometry, no resource loading:

```cpp
#include "TrainerApp.h"

void register_cheats(TrainerUI &ui)
{
    ui.toggle(
        "God Mode",
        [](Trainer &t, bool enable, const Value &, std::string &message)
        { return t.toggleGodMode(enable, message); }
    );
    ...
}
```

The calls — toggles, applies, inputs, sub-rows, lookup tables, watches (a readout of something the trainer reads back from the game), toggles that exclude each other, columns and separators — are specified in full at the top of [common/include/TrainerApp.h](../common/include/TrainerApp.h). Read that header before writing the list; it is the spec, and this doc will not repeat it. What each call puts on screen, and a trainer that uses it:

| Call | On screen | Seen in |
|---|---|---|
| `ui.toggle` | a switch, for a cheat that holds while it is on; its input locks meanwhile | [Rhythm Doctor](../trainers/Rhythm%20Doctor%20Trainer/main.cpp) |
| `ui.apply` | an Apply button, for a one-off action | [Rhythm Doctor](../trainers/Rhythm%20Doctor%20Trainer/main.cpp) |
| `IntInput`, `FloatInput` | a fixed-width box after the label | [Rhythm Doctor](../trainers/Rhythm%20Doctor%20Trainer/main.cpp) |
| hover text | an ⓘ mark at the end of the row | [NIMRODS](../trainers/NIMRODS%20Trainer/main.cpp) |
| `InfoTable` | a list button at the end of the row; the row the user picks is written into the input | [Rhythm Doctor](../trainers/Rhythm%20Doctor%20Trainer/main.cpp) |
| `ui.subToggle` | a checkbox under the option, on a tree line: a setting the option's handler reads, not a cheat of its own | [Crab Champions](../trainers/Crab%20Champions%20Trainer/main.cpp), [Geometry Dash](../trainers/Geometry%20Dash%20Trainer/main.cpp) |
| `ui.subInput` | an input under the option, for a second value it reads | [Crab Champions](../trainers/Crab%20Champions%20Trainer/main.cpp), [PvZ Replanted](../trainers/Plants%20vs.%20Zombies_Replanted%20Trainer/main.cpp) |
| `ui.subApply` | a second Apply button under the option, for another action on the same subject | none yet |
| `ui.watch` | a switch whose readings show as coloured labels, after its label or one row each under it | [Shift At Midnight](../trainers/Shift%20At%20Midnight%20Trainer/main.cpp) |
| `ui.exclusive` | switching one of the options on switches the others off | [Inotia 4](../trainers/Inotia%204%20Trainer/main.cpp) |
| `ui.separator` | a blank gap between rows | [PvZ2 Gardendless](../trainers/PvZ2%20Gardendless%20Trainer/main.cpp) |
| `ui.column(n)` | the options after it go to column `n` | [Crab Champions](../trainers/Crab%20Champions%20Trainer/main.cpp), [NIMRODS](../trainers/NIMRODS%20Trainer/main.cpp) |

To see all of them at once, open the UI demo: `.\build_trainers.ps1 -Demo` builds and opens [demo/](../demo/main.cpp), a window with one of every call above and a pretend game behind it. Clicking it shows the states too: a refusal, a failure that arrives after the answer, readings that change, a lookup table, and a `cdp` trainer's Launch Game and game path.

**The layout is the framework's.** A row is its switch or Apply button, its label, its input or reading, then its ⓘ mark or list button, each at a fixed gap. Each column is as wide as its widest row in either language, the window is sized to fit, and switching language moves nothing. A `cdp` trainer's Launch Game button, and the game's path under it, sit at the top of the window, above the first column; the option list does not include them. What you decide is which column each option goes in, and the labels:

- **Fill the columns in reading order** — the first column until it is full, then the second, then the third — so that only the last column is left short. That is the placement to aim for. Columns differ in height (sub-rows sit closer together, a separator adds space), so "full" is a judgement, not a count of rows. Follow the order as the default; the user adjusts the balance case by case. The window does not rebalance columns for you: they all start level with the tallest, so a short column just leaves empty space below it.
- **Keep an option and its sub-rows in one column.** Sub-rows hang from the option above them, so `ui.column(n)` never goes between the two.
- **A long label widens its whole column**, and the window with it, in either language. Keep labels short and put the explanation in hover text.

Two rules that come up every time:

- **A label is the option's key everywhere** — the text shown, the `translations.json` entry and the handler's identity are one string. There is no second name-keyed list to keep in step.
- **Decisions belong in `trainer.h`, not in the option list.** If a sub-toggle means "ignore the number in the box", the handler passes both values through and `trainer.h` resolves what that combination means. `main.cpp` only reports what the widgets say.

#### `trainer.h`

`class Trainer : public MonoBase` (or `Il2CppBase` / `UEBase` / `CDPBase`), with one method per cheat. This is where the game knowledge lives.

When you trace the game's logic, **take the clean path**. If flipping a private field does the job — and it does, because you are writing directly into the object — flip it. There is no requirement to round-trip through a public method just because the game does, and doing so usually adds failure modes rather than removing them.

**The trainer and the game each outlive runs of the other.** The user may quit and relaunch the game while the trainer stays open, or close the trainer and reopen it while the game keeps running, and both have to work. The framework covers what it can see:
- it attaches to the next run of the game;
- it switches every option off when the game instance changes;
- a reopened trainer takes over the payload the last one left in the game.

What it cannot see is state your `Trainer` keeps about one run of the game, such as a value a hook is forcing or a cached address. Reset that in an override of `detach()`, which every base calls when its game goes away — see [Oil Rush](../trainers/Oil%20Rush%20Trainer/trainer.h). A payload's own state survives a trainer restart, so its setup, such as `Initialize()`, must be safe to run twice.

#### The payload

For `mono`, `Mono.cs` is compiled to `Mono.dll` together with [common/include/MonoPayload.cs](../common/include/MonoPayload.cs), which `Mono.csproj` lists beside it (`<Compile Include="..\..\common\include\MonoPayload.cs" Link="MonoPayload.cs" />`). `Mono.cs` holds only the cheats, as the rest of `public static partial class GCMInjection`. The shared file holds how they reach the trainer and the game's main thread: `Initialize()`, `MainThreadDispatcher`, `RunCheat`, `ReadFromGame` and `Log`. Do not copy or redesign it per game. Each entry point is a `public static string` that returns `RunCheat(...)`, handing it the cheat as a function that returns `null` when it worked or the reason it refused. A held cheat's per-frame upkeep goes in `static partial void Tick()`. See [Rhythm Doctor Trainer/Mono.cs](../trainers/Rhythm%20Doctor%20Trainer/Mono.cs).

`Mono.csproj` references the game's own assemblies by absolute `HintPath`. Point them at the install directory the user gave you, and include whatever the cheats actually touch — typically `UnityEngine`, `UnityEngine.CoreModule` and `Assembly-CSharp`. MSBuild reads some characters in a path specially, so write them escaped: `'` as `%27` — `Minishoot%27 Adventures`, not `Minishoot' Adventures`, or the reference silently fails to resolve.

**Its target framework follows the game's .NET level** (found in Step 2), not a house default:

| `<Game>_Data/Managed/` has | Game built at | `Mono.csproj` | Example |
|---|---|---|---|
| `netstandard.dll` | .NET Standard | `<TargetFramework>netstandard2.1</TargetFramework>` | [Rhythm Doctor](../trainers/Rhythm%20Doctor%20Trainer/Mono.csproj) |
| `mscorlib.dll`, no `netstandard.dll` | .NET Framework | `<TargetFramework>net472</TargetFramework>` and `<GenerateTargetFrameworkAttribute>false</GenerateTargetFrameworkAttribute>` | [Punch The Walls](../trainers/Punch%20The%20Walls%20Trainer/Mono.csproj) |

A `netstandard2.1` payload in a game without `netstandard.dll` cannot resolve even `System.Object`, so none of its classes load: the build is clean, the injection succeeds, and every cheat fails with MonoBridge's `Failed to find class`. `net472` references `mscorlib` directly, which is what such a game has. The extra property drops the `TargetFrameworkAttribute` the SDK stamps on the assembly, since that type is stripped from these games too. `add_trainer()` builds with `dotnet build -o`, so the output path does not depend on the framework.

**The game's assemblies are also stripped, overload by overload.** Unity removes everything the game itself never calls, so the `mscorlib` a payload runs against is far smaller than the one it compiles against. In Punch The Walls, `Math.Min(double, double)` is gone while `Math.Max(double, double)` and `Math.Round` remain. A call like that compiles, then throws `MissingMethodException` when the cheat reaches it. Prefer plain arithmetic and comparisons to BCL helpers in a payload, and let the payload check in Step 6 confirm the rest.

For `il2cpp` and `ue`, the payload's `IL2CPP.cpp` or `UE.cpp` includes [common/include/NativePayload.h](../common/include/NativePayload.h), the same shared part for native code, in namespace `gcm`. Every export is `extern "C" __declspec(dllexport) DWORD WINAPI Name(LPVOID call)` and returns `gcm::Serve<Args>(call, body)`. `Args` is the struct `trainer.h` passes, and whatever `body` returns is the answer. A one-off action goes through `gcm::RunCheat` and a read through `gcm::ReadFromGame`. A hook on a method the game runs on its main thread every frame calls `gcm::RunQueued()`, and `gcm::Log() << ...` writes to the trainer's console. See [Shift At Midnight](../trainers/Shift%20At%20Midnight%20Trainer/IL2CPP.cpp).

**Some games stop running frames when they lose focus,** and the trainer has the focus whenever it is clicked. A Unity game with *Run In Background* turned off is one; `Application.runInBackground` cannot simply be switched on, because the game never sets it and its setter is stripped. So a cheat cannot assume the game will run it now. `RunCheat` (`gcm::RunCheat` in a native payload) handles both cases with one rule:
- **The game is running frames:** it picks the cheat up within a few frames, and the trainer waits for the outcome.
- **The game has stopped:** nothing has picked the cheat up after 300 ms. The trainer is answered OK at once and the cheat runs when the game resumes. If it refuses then, the trainer shows the refusal as soon as it arrives, in the alert the click would have had, and switches the toggle off. Its taskbar button flashes if the game is in front.

Write the cheats to suit that:
- **A cheat that holds a value or a switch** records it in a field and applies it when the game is ready, and `Tick()` (a frame hook, in a native payload) keeps applying it every frame. It does not refuse because no save is loaded yet; it takes effect once one is. This also keeps it in force across scene loads, deaths and new objects. See God Mode and Freeze Time in [DREDGE](../trainers/DREDGE%20Trainer/Mono.cs). If that upkeep throws, the trainer shows "A cheat stopped working." with the reason, once for each different reason. A native payload reports it with `gcm::ReportFrameFailure`.
- **A one-off action**, such as giving money or clearing an inventory, acts on the game as it is and may refuse, for example "Please load a save first." See Clear Vacuum in [Punch The Walls](../trainers/Punch%20The%20Walls%20Trainer/Mono.cs).
- **A cheat that answers with data** for a lookup table goes through `ReadFromGame` and its `Snapshot` in [DREDGE](../trainers/DREDGE%20Trainer/Mono.cs), or `gcm::ReadFromGame` in [Crab Champions](../trainers/Crab%20Champions%20Trainer/UE.cpp). A stopped game is answered with the last reading. Before the first reading, the answer is "The game is not responding. Switch back to the game and try again."

---

### Step 4 — Report failures properly

**Nothing gets swallowed.** The alert the user sees always opens with the generic line — *"Failed to activate."* — and then carries whatever the failure actually said underneath it. The handler's message, any exception text, and anything written to `std::cerr` all reach the box. What you must never do is return `false` with nothing, which leaves the generic line standing alone. The base classes already write the reason for each of their own failures to `std::cerr`, so the gaps are in your code: a check of your own that refuses, or a payload path that gives up without answering. A cheat that reports success when it did nothing is the same mistake.

So the job of a handler is to report the real reason and let `failure_message()` frame it. There are two kinds of reason and both are fine:

- **A refusal the trainer predicts** — "no save is loaded", "this only works in combat" — is written as a `translations.json` key and shown translated.
- **Anything else** — an exception string, a failed memory write, a runtime error from the payload — is passed through verbatim. Do not try to map it onto a key; the exact text *is* the useful part.

Payload-side exceptions should carry their type as well as their message, since `"Object reference not set to an instance of an object."` on its own says very little about where it came from.

How the reason travels back depends on the runtime, but the answer has the same shape everywhere: `"OK"`, `"OK:<data>"` when there is something to show (a reading, a list), or the reason.

- `mono`, `il2cpp` and `ue`: `invokeCheat()` calls an entry point of the payload, either a static method of `GCMInjection` or an export, and what it returns is the answer. [PayloadChannel.h](../common/include/PayloadChannel.h) carries that answer, the payload's log lines and any failure that comes after the answer. A payload never writes to the channel itself: `MonoPayload.cs` and `NativePayload.h` do.
- `cdp`: `executeCheat()` runs a script that returns `'fail: <reason>'` to refuse, and a throw is a refusal with its message. A script may leave code running in the page, such as a `setInterval` that holds a value or a handler the game calls later. That code catches its own errors and passes them to `reportFailure()`: `"} catch (e) { " + reportFailure("e") + " }"`. The trainer then shows "A cheat stopped working." as it does for a payload's held cheat. A held value is applied once in the script itself, uncaught, so an error there refuses the click; only the timer's later ticks report. Never leave such an error in an empty `catch`. Being somewhere the cheat has nothing to do, such as out of battle, is not an error: return early instead. See [Zao Meng Xi You](../trainers/Zao%20Meng%20Xi%20You_Wu%20Shuang%20Trainer/trainer.h). If the game shows more than one page, such as a launcher or cloud window beside its own, call `setGamePageTest()` in the `Trainer` constructor with a script that is true only in the game's page. Otherwise the trainer may attach to whichever page DevTools lists first. See [PvZ2 Gardendless](../trainers/PvZ2%20Gardendless%20Trainer/trainer.h).
- `none`: write `message` directly.

Every path through a payload entry point answers exactly once: `RunCheat` and `gcm::Serve` turn an exception into a refusal with its text. A failure after the answer still reaches the user, as Step 3 describes: a cheat that ran once the game resumed, or a held cheat's upkeep. The per-runtime contract is documented in the [TrainerApp.h](../common/include/TrainerApp.h) header.

---

### Step 5 — Translations

`translations.json` has an `en_US` and a `zh_CN` object, and **every user-visible string needs an entry in both**. A key that a language lacks is shown as the key itself, in English. The embedded font is a subset: the characters of this file, of the files listed in `TRANSLATION_EXTRA`, and of [common/assets/font_charset.txt](../common/assets/font_charset.txt), which holds ASCII and what the framework draws itself. Any other character draws as `?`.

Beyond your own option labels, the framework itself needs these keys:

```
"<Display Name>"  "Apply"
"Process Name:"  "Process ID:"
"Please run the game first."
"Failed to activate."  "Failed to activate / deactivate."
```

The language switch shows "English" and "简体中文" as they are, so they need no entries.

`<Display Name>` is the window title — the folder name with `_` restored to `": "`, as above. Its `zh_CN` value is the game's Chinese name in 《》 followed by 修改器, with no space: `《植物大战僵尸：重植版》修改器`. A game with no Chinese name keeps its English one inside the brackets: `《NIMRODS》修改器`. A trainer with a lookup table also needs `"Failed to load the list."`, and one whose payload reads it through `ReadFromGame` (`gcm::ReadFromGame`) also needs `"The game is not responding. Switch back to the game and try again."`, the answer before the game has been read once. A trainer with a payload (`mono`, `il2cpp`, `ue`) or a `cdp` trainer also needs `"A cheat stopped working."`, the alert for a held cheat whose upkeep failed. A `mono` trainer also needs `"Please restart the game and the trainer."`, the shared payload's refusal once it has lost the game's main thread. A `cdp` trainer shows a Launch Game button of its own at the top of the window, so it also needs `"Launch Game"` and `"Failed to launch game."`. When it launches the game from a path rather than through Steam, it also needs `"Select Game Executable"`, the file picker's title and the prompt under the button before a path is set, and `"Please set the game path first."`. Add every predicted refusal your cheats can return alongside them. If a string lives outside this file — in a lookup table built by the payload, say — list its source in `TRANSLATION_EXTRA` so the font subset covers it.

---

### Step 6 — Build and verify

```powershell
.\build_trainers.ps1 -Trainer "<Game> Trainer" -Configuration Release
.\build_trainers.ps1 -List            # what the discovery glob found
.\build_trainers.ps1 -All             # everything, both architectures; a trainer that fails is
                                      # reported at the end, and the rest still build
```

Build **Debug and Release** before calling it done; they have diverged before. The executable lands in `build/bin/<Game> Trainer/`.

For `mono`, **the build checks the payload against the game** after every build, with [scripts/verify_payload.ps1](../scripts/verify_payload.ps1). It resolves every type and member `Mono.dll` references against the game's `Managed` folder — the folder `Mono.csproj`'s `HintPath`s point at — and nothing else. A wrong target framework shows up as a missing `netstandard.dll`, with the fix printed beneath; a stripped member shows up by its full signature. Neither is visible to the compiler, and both are certain failures in-game, so each one is a build error (`VP0001`) and the trainer does not reach `build/bin/`. A failed check is a payload to fix, not a check to get around.

A **game update** recompiles the payload, because `add_trainer()` lists the assemblies behind `Mono.csproj`'s `HintPath`s among its inputs, so something the new version removed from the game's own code fails the compile. The check runs on every build all the same, payload recompiled or not: the stripped framework members it looks for are invisible to the compiler however recent the build.

It is **skipped**, with a note in the build output, when the game is not installed at the path in `Mono.csproj` — a clone, or a game since uninstalled — and when its first run cannot download Mono.Cecil (pinned by version and hash, from NuGet, cached in `build/cache/`). When it was skipped for the trainer you built, say in your report that the payload was not checked against the game, so the user knows to try every cheat. To run it by hand:

```powershell
.\scripts\verify_payload.ps1 "<Game> Trainer"
.\scripts\verify_payload.ps1 -Payload <Mono.dll> -Managed "<Game>_Data\Managed"   # anything else
```

Then confirm the source folder is still clean — `git status` should show your seven files and nothing else, plus, on the maintainer's machine, `data/gcm_trainers.json` after a Release build. A stray `bin/`, `obj/` or `Mono.dll` in the trainer folder means an IDE design-time build leaked into it.

> ### ⚠ Do not run the trainer
>
> A clean build is where your verification ends. **Do not launch the trainer or screenshot it** — hand that to the user. There is no layout to tune in any case: the window lays itself out from the option list.
>
> Running it proves very little anyway: trainers embed `requireAdministrator`, so they run elevated, and synthetic input from a non-elevated shell is blocked by UIPI. You cannot click a widget, and nothing happening tells you nothing about your code.
>
> Report what you built and what you could not check, and let the user exercise it against the running game.
>
> When you hand back a **payload fix** for `mono`, tell the user to restart the game first. The injected assembly stays loaded for the life of the process and a new one with the same name is not loaded over it, so the old payload — and any state it left behind — keeps running until the game restarts.

---

### Checklist

1. Game path and feature list obtained from the user — **ask and stop if either is missing**
2. Architecture and runtime determined from the install directory; for `mono`, the .NET level too (`netstandard.dll` in `Managed/` or not)
3. `none` runtime → [native_trainer_discovery.md](native_trainer_discovery.md): every cheat proven live, CE patches released, `verify_aobs.py` clean
4. Dump tool run, artifacts left inside the game's install directory
5. Folder created with the seven files, named `<Game Name> Trainer`, `_` for any `": "`
6. Manifest complete — every required field explicit, `DATE` today's
7. `main.cpp` is the option list only; decisions live in `trainer.h`; columns filled in reading order, no option split from its sub-rows
8. Every failure path carries its real reason through to the alert
9. `translations.json` complete in both languages, framework keys included
10. Debug and Release both build; source folder clean; on the maintainer's machine, the Release build recorded `DATE` in `data/gcm_trainers.json`
11. `mono` → `Mono.cs` holds only the cheats, with `MonoPayload.cs` linked rather than copied; held settings applied in `Tick()`; `Mono.csproj` targets the game's .NET level; the build's payload check passed (where it was skipped: the report says the payload was not checked)
12. Trainer not launched; it is handed to the user to try against the game
