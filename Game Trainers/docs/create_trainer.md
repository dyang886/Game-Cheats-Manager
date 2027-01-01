## Creating a Trainer

This is the process for building a new trainer in this repo. It is written for an agent picking up a request like *"make a trainer for &lt;game&gt;"*.

A trainer is a manifest in `CMakeLists.txt` and an option list in `main.cpp`. Everything else is shared, the window included: [common/include/TrainerApp.h](../common/include/TrainerApp.h) draws it with Dear ImGui and lays it out from the option list, so a trainer has no window code and no layout settings.

**Every trainer in `trainers/` is an example.** All of them are built the way this doc describes, and their `trainer.h` and payload files are the best reference you have for how to reach into a given runtime, so read them freely. Start with the ones on your game's runtime: the `RUNTIME` line in each `CMakeLists.txt` says which that is. For each option-list call, [`main.cpp`](#maincpp) names a trainer that uses it.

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

The tools a game is researched with (decompilers, dumpers, the native toolchain) are not needed to build, only to make a new trainer. `.\scripts\setup_tools.ps1` puts them in `tools/` (gitignored). Each is pinned to a version and checked against a hash, and [Step 2](#step-2--diagnose-the-game) lists which runtime needs which.

**The repo is public, and a few things this doc mentions exist only on the maintainer's machine**, gitignored:

- `scripts/maintainer/` — publishing: keeping `data/gcm_trainers.json`, the list GCM offers trainers from. A clone builds without it and never touches that file; see `DATE` in [Step 4](#cmakeliststxt).
- The games themselves. A `mono` payload compiles against the game's own assemblies, at the path in its `Mono.csproj` — for the existing trainers, the maintainer's install. To build one of those on another machine, point its `HintPath`s at your copy of the game first. Without the game there, the payload check in [Step 7](#step-7--build-and-verify) is skipped.

Wherever a step depends on one of these, it says what a clone does instead.

### Maintainer or cloner

Find out at the start which one you are working for: `scripts/maintainer/` exists only on the maintainer's machine.

- **On the maintainer's machine, the tools are part of the work.** The helpers in `scripts/trainer_making/` and `scripts/setup_tools.ps1`, the framework in `common/`, and these docs get better with every trainer. When a session shows one falling short, fix it in place, in the same session, and say so in your report. Falling short means things like a case a tool does not handle, an error, a step you had to work around, or a runtime with no section.
- **Unusual games get notes of their own** in `docs/game_specifics/<game>_internals.md` (maintainer only; the folder is not in the public repo). That means protection, a scripting layer, encrypted files, saves with side effects, or anything else the next update of the trainer will need again. Record what was found, where, how, and what did not work. An ordinary Unity or Unreal game, whose `trainer.h` already says everything, does not get one.
- **In a clone, the trainer is the goal.** Make it with the shared helpers, framework and docs as they are, and leave them unchanged. If a tool falls short and you change it to get on, the change stays in your own copy, which is fine. Mention it in your report, so the user can pass it on upstream if they want.

---

### Step 1 — Get the game path and the feature list from the user

**Two things must come from the user before you do anything else:**

1. **Where the game is installed.** Either an exact path (`D:\Program Files\Steam\steamapps\common\Rubinite`) or a description specific enough to resolve in one or two directory listings ("it's in my SteamLibrary on E:").
2. **What the cheats should do.** A list of options. For each, whether it is a toggle or an apply, if the user has a preference, and any behaviour they already know about the game that constrains it.

> ### ⚠ If the game path is missing, stop and ask
>
> Do not scan the filesystem for it. Do not guess the install root from the game's name, and do not walk every drive looking for a matching folder. Ask the user, and wait.
>
> The path is not a convenience — it is load-bearing. It determines the architecture, the runtime, which tool you dump with, the game version in the manifest, and for Mono trainers it is written **literally into `Mono.csproj`** as the `HintPath` of every assembly reference. A wrong path produces a trainer that compiles against the wrong game.

The feature list matters just as much. "Make a trainer for X" without one leaves you guessing at both the option list and how much of the game you need to understand. Ask for it in the same breath as the path.

**Help the user with the list.** They know what they want in the game, but not always the best way to put it as a cheat. For any option, you can suggest:

- **A better name.** Keep it short and in the game's own words. When the user's name for something is wrong, or is only a description ("the blue currency"), use what the game calls it.
- **Toggle or apply**, when they did not say, or when the other one suits the cheat better. A toggle is for something that holds while it is on, an apply for a one-off action.
- **A better way for the cheat to work.** For example, hold a currency at the chosen value instead of adding to it once, offer a table to pick an item from instead of an ID to type, or block the damage itself, so that enemies still attack.

Put your suggestions in the plan in [Step 3](#step-3--show-the-user-the-plan-and-wait), marked as suggestions. A missing detail is something to suggest there, not a reason to stop and ask now. If the game's code later shows a better name or a better way, suggest it then. The user has the last word: never change a cheat's name, type or behaviour without telling them.

---

### Step 2 — Diagnose the game

With the path in hand, inspect the install directory. You are answering two questions: **x64 or x86**, and **which runtime** this game is. For a native game you are also answering which kind of native it is.

**Keep it a quick look.** The plan in Step 3 needs the architecture, the runtime and the saves, and nothing deeper. Do not work out how the cheats will be made yet: the game's code is dumped and read after the user has agreed.

Architecture comes from the PE header of the game executable — the `Machine` field, `0x8664` for x64 and `0x14c` for x86. For Unity games a `<Game>_Data/Mono/x86` or `.../x86_64` folder says the same thing.

Runtime is decided by what is on disk:

| Evidence in the install directory | `RUNTIME` | Base class |
|---|---|---|
| `<Game>_Data/Managed/Assembly-CSharp.dll`, `mono-2.0-bdwgc.dll` | `mono` | `MonoBase` |
| `GameAssembly.dll` + `<Game>_Data/il2cpp_data/Metadata/global-metadata.dat` | `il2cpp` | `Il2CppBase` |
| `Engine/`, `<Game>/Binaries/Win64/`, `.pak` files | `ue` | `UEBase` |
| A `.pck` file beside the exe, or a `pck` section in the exe itself, whose data starts with `GDPC` | `godot` | `GodotBase` |
| Electron / NW.js / Chromium layout, `resources/app.asar` | `cdp` | `CDPBase` |
| A native executable with none of the above | `none`, or `native` when its cheats need a payload | `TrainerBase`, or `NativeBase` |

For `mono`, the same listing answers one more question: **which .NET level the game was built at.** Look in `<Game>_Data/Managed/` for `netstandard.dll`. With it, the game is at Unity's .NET Standard level; with only `mscorlib.dll`, it is at the .NET Framework level. This decides the payload's target framework — see [The payload](#the-payload) — and getting it wrong produces a payload that builds cleanly and fails on every cheat in-game.

For `godot`, the five numbers after `GDPC` in the pack's header are its format, the engine's major, minor and patch version, and its flags. `GodotBase` works in 64-bit games on Godot 4.2 or later. An older or 32-bit one is a native game. Bit 0 of the flags means the pack's file list is encrypted.

For a native game, run recon on the executable as well. It only reads the game's files. `--out` keeps its report in this repo's `build/` for now, rather than in the game's folder:

```
python -I scripts/trainer_making/native/recon.py "<game dir>/<Game>.exe" --out build/recon
```

Besides packers and the class map, it says whether the game carries its logic in a script language: Lua and UnigineScript so far. That decides the case in [native_trainer_discovery.md](native_trainer_discovery.md), and the size of the job:
- A game written in Lua is read, and cheated, through its own scripts.
- A game written in UnigineScript is read through its scripts, and cheated by a payload that changes their variables.
- A truly native game goes through the Cheat Engine loop, which takes the longest and needs the user at the game throughout.

**`none` or `native`?** Both are for native games, and how the cheats are found is the same. They differ in how the trainer reaches the game:
- **`none`** changes instructions and values from outside, with patches, code caves and pointer chains. This is the usual one.
- **`native`** carries a C++ payload, `Native.cpp`. Use it when a cheat has to follow the game's own data structures: look a variable up by name, walk a map, or put a value in before a function runs and take it out again afterwards. That is short in C++, and long and fragile in a hand-written cave.

You often only know which one after reading the game's code. The plan can say "native game" and leave it there.

> ### ⚠ A native game's cheats are found live, never invented
>
> A native game has no managed metadata. A `none` trainer reaches the game through AOB-located code caves and byte patches, through pointer chains from static roots, or through a hook that runs the game's own scripts. None of that can be derived from the files on disk alone. It comes from a live session: the game running, Cheat Engine attached, and each cheat tried in the game.
>
> **Follow [native_trainer_discovery.md](native_trainer_discovery.md) for `none` and `native`.**
> - Do not invent offsets.
> - Do not copy a pointer chain or signature from another game or another build.
> - Do not ship a cheat that was not proven in the running game: for `none` before it goes into `trainer.h`, for `native` in Step 8.
>
> A cheat that cannot be found that way is reported to the user as not done, with what was tried.

#### The tools, for after the user has agreed

For the plan, you only need to know which tool the runtime takes. Installing and running it comes after Step 3. The tools live in `tools/`, which is gitignored. `.\scripts\setup_tools.ps1` fills it; `-Only <name>` sets up just one tool:

| Runtime | Tool (`-Only` name) | Produces |
|---|---|---|
| `mono` | `tools/ILSpy/ilspycmd.exe` (`ilspy`) | C# source from `Assembly-CSharp.dll` |
| `il2cpp` | `tools/Il2CppDumper/Il2CppDumper.exe` (`il2cppdumper`), or `tools/Cpp2IL/Cpp2IL.exe` (`cpp2il`); the scripts in `scripts/trainer_making/il2cpp/` | `dump.cs`, method addresses, metadata; encrypted metadata, or the classes themselves, copied out of the running game; a method's code with its calls named, and its callers |
| `ue` | `tools/Dumper-7/x64/Release/Dumper-7.dll` (`dumper7`), injected into the running game with `scripts/trainer_making/ue/inject.py` | a C++ SDK of the game's reflected classes |
| `godot` | `tools/GDRE/gdre_tools.exe` (`gdre`); `scripts/trainer_making/godot/run_gd.py` | the game's GDScript and scenes; GDScript run in the running game |
| `cdp` | the game's own DevTools endpoint | live JS objects, read at runtime |
| `cdp`, a Flash game played through Ruffle | `tools/FFDec/ffdec.jar` (`ffdec`), on the user's own Java; `scripts/trainer_making/flash/avm1.py` | the SWF's ActionScript; its action blocks, disassembled and assembled |
| `none`, `native` | your own Cheat Engine 7.7 and `tools/native/` (`native`); the scripts in `scripts/trainer_making/native/`, and in `lua/` or `unigine/` beside it for a game written in one of those | RTTI class map, then live scans, watches and verified patches; or the game's scripts, and Lua run inside it |

Put the tool's output in a folder **inside the game's install directory**, not in this repo — dumps are large, game-specific and disposable.

For `mono`, dump with `tools\ILSpy\ilspycmd.exe -p -o "<game dir>\GCM_Dump" "<Game>_Data\Managed\Assembly-CSharp.dll"`.

For `il2cpp`, Il2CppDumper refuses metadata newer than it knows ("not a supported version[39]" for Unity 6000.3). Use Cpp2IL for those games. Run it from inside `GCM_Dump`, since it loads plugins from the current folder: `tools\Cpp2IL\Cpp2IL.exe --game-path "<game dir>" --exe-name "<Game>" --use-processor attributeinjector,callanalyzer --output-as diffable-cs --output-to "<game dir>\GCM_Dump\cpp2il"`. Each method then carries its address and the methods that call it directly. A method with no direct callers is either reached indirectly or inlined. Indirect means Unity calls it (such as `Update`), or it's called through a virtual method or a delegate. Inlined means its code was copied into its caller, so hooking it does nothing. Check which one in the disassembly before you rely on a hook.

Some `il2cpp` games ship `global-metadata.dat` **encrypted**: its first four bytes are not `AF 1B B1 FA`, and both dumpers reject it. The game has to decrypt it to run, so copy it out of the running game: launch the game (it is part of the plan the user agrees to in Step 3), wait for its main menu, and run `python -I scripts\trainer_making\il2cpp\dump_metadata.py <exe name> "<game dir>\GCM_Dump\global-metadata.dat"`. It only reads the game's memory. Then give that copy to the dumper in place of the game's own: `tools\Il2CppDumper\Il2CppDumper.exe "<game dir>\GameAssembly.dll" "<game dir>\GCM_Dump\global-metadata.dat" "<game dir>\GCM_Dump\il2cppdumper"`. The script handles the metadata only. If `GameAssembly.dll` is packed or its `il2cpp_*` exports are renamed, that is a separate protection, and this script won't get past it. Its header explains how it finds the metadata.

When that finds no metadata either, **dump the classes from the running game**: `python -I scripts\trainer_making\il2cpp\live_names.py <exe name> "<game dir>\GCM_Dump\live"`, with the game at its main menu. The runtime's own structures still hold every name, and it only reads them. It writes `script.json`, which `disasm.py` takes as `<names>`, and `dump.txt`, every class with its fields, methods and addresses. It needs no il2cpp exports, and knows metadata v29 (Unity 2021.3) so far. The payload of such a game finds its classes the same way: see `mem_resolver.h` in [Dancing Line](../trainers/Dancing%20Line%20Trainer/mem_resolver.h).

To **read a method's code**, use `python -I scripts\trainer_making\il2cpp\disasm.py "<game dir>\GameAssembly.dll" <names> <Class$$Method or 0xRVA> ...`. `<names>` is what the game was dumped with: the `script.json` of Il2CppDumper or `live_names.py`, or the `DiffableCs` folder Cpp2IL wrote. Use it to see what a hook would catch, whether a method was inlined, or what a method writes. It disassembles with `llvm-objdump` (install LLVM) and names each call, type, MethodInfo and string literal, and shows the value of most float constants. `--xref <name>` lists the methods that call or reference a target, which finds a method's callers whichever dumper you used. It sees direct calls and RIP-relative references only, not calls through a vtable or a delegate.

For `ue`, Dumper-7 writes its SDK to `C:\Dumper-7` unless a `Dumper-7.ini` beside the game's exe says otherwise. This one sends it to a `GCM_Dump` folder there:

```ini
[Settings]
SDKGenerationPath=GCM_Dump
```

With that file in place and the game at its main menu, `python -I scripts\trainer_making\ue\inject.py <exe name> tools\Dumper-7\x64\Release\Dumper-7.dll --wait "<exe folder>\GCM_Dump"` loads the dumper and returns once the SDK is written. Copy its `CppSDK` folder into the trainer's folder; the Release build prunes what the payload does not use. `SDK_SOURCES` always needs `Basic.cpp`, `CoreUObject_functions.cpp` and `Engine_functions.cpp`, plus the `_functions.cpp` of each package whose functions the payload calls. Dumper-7 only sees what is loaded, so a class that belongs to a level is missing from a dump made at the main menu.

For `godot`, GDRE Tools turns the pack back into a project. This takes its scripts, scenes and settings and leaves the art:

```
tools\GDRE\gdre_tools.exe --headless "--recover=<game dir>\<Game>.exe" "--output=<game dir>\GCM_Dump\project" --include=*.gdc --include=*.scn --include=res://project.binary
```

Give `--recover` the `.pck` instead when the pack is a file of its own. A pack whose file list or scripts are encrypted also needs `--key`, the game's own key, which is in its exe. In the project, `project.godot` lists the autoloads, the objects a cheat usually starts from. The `[connection]` lines at the end of a `.tscn` say which script hears of what.

`scripts\trainer_making\godot\run_gd.py` runs GDScript in the running game and prints the result, once a Godot trainer has been built. Use it to read the game's state (`-e "GameManager.health"`), to press the game's buttons through their own functions, or to try a cheat before it goes into `Godot.gd`.

For `cdp`, the question is how the trainer gets into the game's page. The `CDPBase` constructor takes a `CDPLaunchMethod`, documented in [CDPBase.h](../common/include/CDPBase.h):
- **`WebView2EnvVar`** (WebView2, Tauri) and **`CommandLineArg`** (Electron, CEF, NW.js) start the game with a DevTools port.
- **`SteamLaunchUrl`** passes that port through Steam, for a launcher that rejects unknown flags.
- **`NodeInspector`** is for an Electron game that refuses every DevTools flag. Read the wrapper's own scripts in `resources/app.asar` for a check like that before relying on a flag. With this method, the game starts as usual. The trainer then opens Node's inspector in the game's main process, as `process._debugProcess(pid)` does, and runs page scripts through Electron's own `webFrameMain`. Name the game's exe with `setNodeProcessName()`. Some game state lives in the main process itself, such as saves the wrapper keeps. `executeMainCheat()` evaluates a script there, with the same answer rules as `executeCheat()`; Node's `process.mainModule.constructor._cache` lists the loaded modules. See [Gold Miner: Classic Edition](../trainers/Gold%20Miner_Classic%20Edition%20Trainer/trainer.h).

Some page state has no name a script can reach, such as a WebAssembly instance made inside a closure. For that, `collectObjects(prototype, global)` gathers every live object with that prototype into a page global, through DevTools' `queryObjects`.

**A Flash game played through Ruffle**, the WebAssembly Flash player, keeps its logic in ActionScript bytecode:
- **Get the SWF.** A SWF kept encrypted on disk is plain where the page loads it: `fetch()` its URL from the game's frame and save the bytes into `GCM_Dump`.
- **Read it.** FFDec decompiles it: `java -jar tools\FFDec\ffdec.jar -export script "<game dir>\GCM_Dump\scripts" "<game dir>\GCM_Dump\<movie>.swf"`. Add `-format script:pcode` for the bytecode as text.
- **Find blocks and functions.** For ActionScript 1 and 2 (AVM1), [scripts/trainer_making/flash/avm1.py](../scripts/trainer_making/flash/avm1.py) finds a byte pattern, lists a frame's actions or a function's body with their offsets, and assembles new blocks.
- **Patch the code.** Ruffle reads a block's actions from its in-memory copy of the SWF each time the block runs. So a block rewritten there, at the same length, changes the game's code.
- **Variables.** They live in Ruffle's memory, not in JavaScript, and a HUD text bound to a variable changes only when ActionScript sets it.

#### Find the saves, and back them up

Before anything touches the game, find where it keeps its saves and back them up. A test can change a save, and a crash or a cheat gone wrong can damage one; the backup is what makes either recoverable.

1. **Look on the PC.**

   ```powershell
   .\scripts\trainer_making\saves.ps1 find "<game dir>"
   ```

   It lists the likely places, most specific first, each with its file count, size and newest change:
   - where the engine keeps saves: Unity's `AppData\LocalLow\<company>\<product>` and its PlayerPrefs registry key, an Unreal project's `%LOCALAPPDATA%\<Project>\Saved`, or a Godot project's `%APPDATA%\Godot\app_userdata\<Project>`, which also holds the game's log;
   - Steam's `userdata\<account>\<app id>`, where Steam Cloud games keep them;
   - the files Steam Cloud syncs for the game, read from that folder's `remotecache.vdf`, and the folder where each one is. A game on Steam's Auto-Cloud keeps its saves outside `userdata`. The `userdata` folder then holds only that sync record, and `find` says so: back up the folders the synced files are in, not the record;
   - folders named like the game, its exe or its company under Documents, My Games, Saved Games and AppData.
2. **Look online.** PCGamingWiki's page for the game has a "Save game data location" table, and the game's own forums often say too. Pass a name found there back to `find` with `-Name`.
3. **Confirm.** A save is what changes when the game saves, and the newest change time usually shows which one it is. Settings and progress can live in different places. Back up every place that might hold either.
4. **Back up** each one:

   ```powershell
   .\scripts\trainer_making\saves.ps1 backup "<save folder, file or HKCU\Software\... key>" -Game "<Game>"
   ```

   The copy goes to `backups\<Game>\<date_time>\` in this repo, which git ignores, with a note of where it came from.

`saves.ps1 restore "<backup folder>"` puts a backup back exactly as it was, after backing up the current state, so a restore can be undone too. Close the game first. **With Steam Cloud on**, the tests' saves were already uploaded when the game closed. A restored save is a local change, which Steam uploads at the next launch through Steam. `restore` leaves Steam's `remotecache.vdf` as it is for that reason. Put back old, it would make the cloud's copy look newer, and Steam would download the test state over the restore. So after a restore, launch the game once through Steam and quit it. Then check that `remotecache.vdf` lists each restored file with the same `sha` as the file itself (`Get-FileHash -Algorithm SHA1`).

**If you cannot find the saves, do not guess.** Say so in the plan: where you looked, on the PC and online. Ask whether the user knows where the game keeps them, or would rather back them up themselves before you go on.

Installing a tool and running it come after the user has agreed to the plan in Step 3. So does writing anything into the game's folder. Until then, only look at the files, which recon does too. The one copy made before that is the save backup, and it only goes into this repo's `backups\`.

---

### Step 3 — Show the user the plan, and wait

What comes next happens on the user's PC and touches their game:
- tools are downloaded into this repo;
- files are written into the game's folder;
- the game may be started, and Cheat Engine may attach to it;
- its windows are captured and input is sent to them;
- a test can change their save.

**The user agrees to that before it starts.** After the quick look in Step 2, stop, send them the plan and wait for their answer. Install, dump, launch and attach nothing until they agree.

**Keep the plan short.** The user should see at a glance which cheats they will get, and what they need to know before saying yes. It has three parts:

1. **The full feature list.** A table of every cheat the user asked for, in their order, each marked toggle or apply. A short note goes only where a row needs one:
   - your suggestion for its name, its type or how it works, with the reason in a few words;
   - what the user will type or pick, such as a value or a table of items;
   - a doubt you already have about it.
2. **Primary notices.** One or two lines each, and only those that apply:
   - **Saves:** where they are and where your backup is, or that you could not find them (see [Find the saves, and back them up](#find-the-saves-and-back-them-up)).
   - **On your PC:** the tool that goes into this repo's `tools/`, and the dump folder in the game's folder. For `ue`, also `Dumper-7.ini` beside the game's exe, and Dumper-7 injected into the running game. For `none`, also Cheat Engine, with one file added to its `autorun` folder.
   - **Testing:** that the game will be started and by whom, that you capture only its window and the trainer's, and what a test can change: the save and its cloud copy, achievements, leaderboards.
   - **From the user:** what they must do and for how long, when it is more than nothing. For a truly native game, that is being at the game for the whole session.
3. **The question** whether to go ahead.

**Leave out how it will be done:** which code each cheat changes, how the tools work, the steps of the work, how each cheat is tested. The user can ask. Do not dump or analyse the game to write the plan either. If reading the code later shows that a cheat cannot be done, or should be done differently, tell the user then.

An example to adapt, for a Unity game:

> **Plan for the *&lt;Game&gt;* trainer** (64-bit Unity game)
>
> | # | Cheat | Type | Note |
> |---|---|---|---|
> | 1 | God Mode | Toggle | |
> | 2 | Set Coins | Toggle | You type the value |
> | 3 | Set Gems | Toggle | You didn't say which type; I suggest a toggle, like Set Coins |
> | 4 | Damage Multiplier | Toggle | You wrote "super damage"; I suggest this name, since you choose how much |
> | 5 | Spawn Item | Apply | With a table to pick the item from |
>
> - **Saves:** backed up from `<save folder>` to `backups\<Game>\<date>` in this repo.
> - **On your PC:** I'll put a decompiler in this repo's `tools/` folder, and the game's code in a new `GCM_Dump` folder inside the game's folder. The game's own files stay as they are.
> - **Testing:** I'll start the game through Steam, or you can, and try every cheat in it. I only capture the game's window and the trainer's, and your mouse and keyboard stay free. Testing changes your save, which Steam Cloud syncs, and achievements can unlock. I'll put the save back afterwards.
>
> Shall I go ahead?

Notices that other games need:

- **The saves were not found:**
  > **Saves:** I couldn't find them in the usual folders on your PC (Documents, Saved Games, AppData, Steam's userdata) or online. If you know where they are, tell me and I'll back them up first; otherwise, please back them up yourself before I start.
- **A native game written in Lua:**
  > **On your PC:** this needs Cheat Engine 7.7, your own or downloaded through Game Cheats Manager. I'll add one file to its `autorun` folder, which does nothing unless I start Cheat Engine.
  >
  > **Testing:** I'll attach Cheat Engine to the running game and try each cheat there. A mistake can crash the game.
- **A native game written in UnigineScript:** that Cheat Engine may be needed, with the same two notices if so.
- **A truly native game:** the same two, and:
  > **From you:** this is the slowest kind of trainer. I'll need you at the game for the whole session, doing small things I ask for, like "take one hit". Some cheats may turn out not to be findable; I'll tell you which.

**These hold through the whole job, whether or not the plan mentions them:**

- Keep to what was agreed. If the user wants part of it done differently, such as starting the game themselves, having no input sent at all, or doing the testing themselves, adjust the plan. Ask about anything it does not cover when it comes up.
- Capture the game's and the trainer's windows only, never the rest of the screen. Send input as window messages. Real input takes over the user's mouse and keyboard: ask at the time, each time you need it.
- Never test a game with online play or anti-cheat online. Where the game allows it, keep the tests themselves from saving and posting scores, and put back what they changed. That is for testing only and does not go into the trainer.

---

### Step 4 — Create the trainer folder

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
    Mono.cs             payload, for RUNTIME mono (or IL2CPP.cpp / UE.cpp / Native.cpp / Godot.gd; cdp and none have none)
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

`class Trainer : public MonoBase` (or `Il2CppBase` / `UEBase` / `NativeBase` / `GodotBase` / `CDPBase`, or `TrainerBase` for `none`), with one method per cheat. This is where the game knowledge lives.

When you trace the game's logic, **take the clean path**. If flipping a private field does the job — and it does, because you are writing directly into the object — flip it. There is no requirement to round-trip through a public method just because the game does, and doing so usually adds failure modes rather than removing them.

**The trainer and the game each outlive runs of the other.** The user may quit and relaunch the game while the trainer stays open, or close the trainer and reopen it while the game keeps running, and both have to work. The framework covers what it can see:
- it attaches to the next run of the game;
- it switches every option off when the game instance changes;
- a reopened trainer takes over the payload the last one left in the game.

What it cannot see is state your `Trainer` keeps about one run of the game, such as a value a hook is forcing or a cached address. Reset that in an override of `detach()`, which every base calls when its game goes away — see [Angry Birds Space](../trainers/Angry%20Birds%20Space%20Trainer/trainer.h). A payload's own state survives a trainer restart, so its setup, such as `Initialize()`, must be safe to run twice.

#### The payload

For `mono`, `Mono.cs` is compiled to `Mono.dll` together with [common/include/MonoPayload.cs](../common/include/MonoPayload.cs), which `Mono.csproj` lists beside it (`<Compile Include="..\..\common\include\MonoPayload.cs" Link="MonoPayload.cs" />`). `Mono.cs` holds only the cheats, as the rest of `public static partial class GCMInjection`. The shared file holds how they reach the trainer and the game's main thread: `Initialize()`, `MainThreadDispatcher`, `RunCheat`, `ReadFromGame` and `Log`. Do not copy or redesign it per game. MonoBridge loads the payload and runs `Initialize()` on the game's main thread, since using Mono or Unity from another thread while the game is still starting can crash it. Each entry point is a `public static string` that returns `RunCheat(...)`, handing it the cheat as a function that returns `null` when it worked or the reason it refused. A held cheat's per-frame upkeep goes in `static partial void Tick()`. See [Rhythm Doctor Trainer/Mono.cs](../trainers/Rhythm%20Doctor%20Trainer/Mono.cs).

`Mono.csproj` references the game's own assemblies by absolute `HintPath`. Point them at the install directory the user gave you, and include whatever the cheats actually touch — typically `UnityEngine`, `UnityEngine.CoreModule` and `Assembly-CSharp`. MSBuild reads some characters in a path specially, so write them escaped: `'` as `%27` — `Minishoot%27 Adventures`, not `Minishoot' Adventures`, or the reference silently fails to resolve.

**Its target framework follows the game's .NET level** (found in Step 2), not a house default:

| `<Game>_Data/Managed/` has | Game built at | `Mono.csproj` | Example |
|---|---|---|---|
| `netstandard.dll` | .NET Standard | `<TargetFramework>netstandard2.1</TargetFramework>` | [Rhythm Doctor](../trainers/Rhythm%20Doctor%20Trainer/Mono.csproj) |
| `mscorlib.dll`, no `netstandard.dll` | .NET Framework | `<TargetFramework>net472</TargetFramework>` and `<GenerateTargetFrameworkAttribute>false</GenerateTargetFrameworkAttribute>` | [Punch The Walls](../trainers/Punch%20The%20Walls%20Trainer/Mono.csproj) |

A `netstandard2.1` payload in a game without `netstandard.dll` cannot resolve even `System.Object`, so none of its classes load: the build is clean, the injection succeeds, and every cheat fails with MonoBridge's `Failed to find class`. `net472` references `mscorlib` directly, which is what such a game has. The extra property drops the `TargetFrameworkAttribute` the SDK stamps on the assembly, since that type is stripped from these games too. `add_trainer()` builds with `dotnet build -o`, so the output path does not depend on the framework.

**The game's assemblies are also stripped, overload by overload.** Unity removes everything the game itself never calls, so the `mscorlib` a payload runs against is far smaller than the one it compiles against. In Punch The Walls, `Math.Min(double, double)` is gone while `Math.Max(double, double)` and `Math.Round` remain. A call like that compiles, then throws `MissingMethodException` when the cheat reaches it. Prefer plain arithmetic and comparisons to BCL helpers in a payload, and let the payload check in Step 7 confirm the rest.

For `il2cpp`, `ue` and `native`, the payload's `IL2CPP.cpp`, `UE.cpp` or `Native.cpp` includes [common/include/NativePayload.h](../common/include/NativePayload.h), the same shared part for native code, in namespace `gcm`. Every export is `extern "C" __declspec(dllexport) DWORD WINAPI Name(LPVOID call)` and returns `gcm::Serve<Args>(call, body)`. `Args` is the struct `trainer.h` passes, and whatever `body` returns is the answer. A one-off action goes through `gcm::RunCheat` and a read through `gcm::ReadFromGame`. A hook on a method the game runs on its main thread every frame calls `gcm::RunQueued()`, and `gcm::Log() << ...` writes to the trainer's console. See [Shift At Midnight](../trainers/Shift%20At%20Midnight%20Trainer/IL2CPP.cpp).

A `native` payload has no names to find the game's code by, only addresses, and those belong to one build. So it checks the module's link time and image size before it installs anything, and refuses any other build with "This version of the game is not supported." See `EnsureReady` in [Oil Rush](../trainers/Oil%20Rush%20Trainer/Native.cpp).

For `godot`, the payload is a script, `Godot.gd`, which the game compiles itself. The trainer carries it as text, together with [common/include/GodotPayload.gd](../common/include/GodotPayload.gd), the shared part, and [GodotBridge.cpp](../common/include/GodotBridge.cpp), which adds the two to the game's scene tree as one node:
- It starts with `extends Node`, is indented with tabs, and names the game's autoloads and classes directly. Each cheat is a function that returns `"OK"`, `"OK:<data>"` or the reason it refused. It runs on the game's main thread, by the same rule as every payload (below).
- A held cheat's upkeep goes in `_process()`, which also runs while the game is paused. It reports a failure with `report_frame_failure()`, and `log_line()` writes to the trainer's console.
- **Check everything for `null` before using it.** An exported game has no such check of its own, so a call on `null` in `_process()` crashes the game. In a cheat's function the bridge catches it and answers "The cheat crashed inside the game. Please restart the game."
- A class or autoload the game does not have, such as one an update removed, fails the whole script on the first click, and the line is in the game's log. A function or variable that one of them lacks is not noticed: the script gets `null` and goes on. So check the few a cheat stands on (`"damage" in lives`), and test every cheat again when the game updates.

See [Beat Banger](../trainers/Beat%20Banger%20Trainer/Godot.gd).

**Some games stop running frames when they lose focus,** and the trainer has the focus whenever it is clicked. A Unity game with *Run In Background* turned off is one; `Application.runInBackground` cannot simply be switched on, because the game never sets it and its setter is stripped. So a cheat cannot assume the game will run it now. `RunCheat` (`gcm::RunCheat` in a native payload) handles both cases with one rule:
- **The game is running frames:** it picks the cheat up within a few frames, and the trainer waits for the outcome.
- **The game has stopped:** nothing has picked the cheat up after 300 ms. The trainer is answered OK at once and the cheat runs when the game resumes. If it refuses then, the trainer shows the refusal as soon as it arrives, in the alert the click would have had, and switches the toggle off. Its taskbar button flashes if the game is in front.

Write the cheats to suit that:
- **A cheat that holds a value or a switch** records it in a field and applies it when the game is ready, and `Tick()` (a frame hook, in a native payload) keeps applying it every frame. It does not refuse because no save is loaded yet; it takes effect once one is. This also keeps it in force across scene loads, deaths and new objects. See God Mode and Freeze Time in [DREDGE](../trainers/DREDGE%20Trainer/Mono.cs). If that upkeep throws, the trainer shows "A cheat stopped working." with the reason, once for each different reason. A native payload reports it with `gcm::ReportFrameFailure`.
- **A one-off action**, such as giving money or clearing an inventory, acts on the game as it is and may refuse, for example "Please load a save first." See Clear Vacuum in [Punch The Walls](../trainers/Punch%20The%20Walls%20Trainer/Mono.cs).
- **A cheat that answers with data** for a lookup table goes through `ReadFromGame` and its `Snapshot` in [DREDGE](../trainers/DREDGE%20Trainer/Mono.cs), or `gcm::ReadFromGame` in [Crab Champions](../trainers/Crab%20Champions%20Trainer/UE.cpp). A stopped game is answered with the last reading. Before the first reading, the answer is "The game is not responding. Switch back to the game and try again."

---

### Step 5 — Report failures properly

**Nothing gets swallowed.** The alert the user sees always opens with the generic line — *"Failed to activate."* — and then carries whatever the failure actually said underneath it. The handler's message, any exception text, and anything written to `std::cerr` all reach the box. What you must never do is return `false` with nothing, which leaves the generic line standing alone. The base classes already write the reason for each of their own failures to `std::cerr`, so the gaps are in your code: a check of your own that refuses, or a payload path that gives up without answering. A cheat that reports success when it did nothing is the same mistake.

So the job of a handler is to report the real reason and let `failure_message()` frame it. There are two kinds of reason and both are fine:

- **A refusal the trainer predicts** — "no save is loaded", "this only works in combat" — is written as a `translations.json` key and shown translated.
- **Anything else** — an exception string, a failed memory write, a runtime error from the payload — is passed through verbatim. Do not try to map it onto a key; the exact text *is* the useful part.

Payload-side exceptions should carry their type as well as their message, since `"Object reference not set to an instance of an object."` on its own says very little about where it came from.

How the reason travels back depends on the runtime, but the answer has the same shape everywhere: `"OK"`, `"OK:<data>"` when there is something to show (a reading, a list), or the reason.

- `mono`, `il2cpp`, `ue` and `native`: `invokeCheat()` calls an entry point of the payload, either a static method of `GCMInjection` or an export, and what it returns is the answer. [PayloadChannel.h](../common/include/PayloadChannel.h) carries that answer, the payload's log lines and any failure that comes after the answer. A payload never writes to the channel itself: `MonoPayload.cs` and `NativePayload.h` do.
- `godot`: `invokeCheat()` calls a function of `Godot.gd`, and the String it returns is the answer. GDScript has no exceptions, so nothing turns an error into a refusal for you: check for what the cheat needs, and return the reason.
- `cdp`: `executeCheat()` runs a script that returns `'fail: <reason>'` to refuse, and a throw is a refusal with its message. A script may leave code running in the page, such as a `setInterval` that holds a value or a handler the game calls later. That code catches its own errors and passes them to `reportFailure()`: `"} catch (e) { " + reportFailure("e") + " }"`. The trainer then shows "A cheat stopped working." as it does for a payload's held cheat. A held value is applied once in the script itself, uncaught, so an error there refuses the click; only the timer's later ticks report. Never leave such an error in an empty `catch`. Being somewhere the cheat has nothing to do, such as out of battle, is not an error: return early instead. See [Zao Meng Xi You](../trainers/Zao%20Meng%20Xi%20You_Wu%20Shuang%20Trainer/trainer.h). If the game shows more than one page, such as a launcher or cloud window beside its own, call `setGamePageTest()` in the `Trainer` constructor with a script that is true only in the game's page. Otherwise the trainer may attach to whichever page DevTools lists first. See [PvZ2 Gardendless](../trainers/PvZ2%20Gardendless%20Trainer/trainer.h).
- `none`: write `message` directly.

Every path through a payload entry point answers exactly once: `RunCheat` and `gcm::Serve` turn an exception into a refusal with its text. A failure after the answer still reaches the user, as Step 4 describes: a cheat that ran once the game resumed, or a held cheat's upkeep. The per-runtime contract is documented in the [TrainerApp.h](../common/include/TrainerApp.h) header.

---

### Step 6 — Translations

`translations.json` has an `en_US` and a `zh_CN` object, and **every user-visible string needs an entry in both**. A key that a language lacks is shown as the key itself, in English. The embedded font is a subset: the characters of this file, of the files listed in `TRANSLATION_EXTRA`, and of [common/assets/font_charset.txt](../common/assets/font_charset.txt), which holds ASCII and what the framework draws itself. Any other character draws as `?`.

Beyond your own option labels, the framework itself needs these keys:

```
"<Display Name>"  "Apply"
"Process Name:"  "Process ID:"
"Please run the game first."
"Failed to activate."  "Failed to activate / deactivate."
```

The language switch shows "English" and "简体中文" as they are, so they need no entries.

**Hover text gets a short key, `<Option> Info`**, such as `"Set Highscore Info"`. `main.cpp` passes that key, and the sentence is its value in both `en_US` and `zh_CN`. See [Angry Birds Space](../trainers/Angry%20Birds%20Space%20Trainer/translations.json). Labels and refusal messages are their own keys.

`<Display Name>` is the window title — the folder name with `_` restored to `": "`, as above. Its `zh_CN` value is the game's Chinese name in 《》 followed by 修改器, with no space: `《植物大战僵尸：重植版》修改器`. A game with no Chinese name keeps its English one inside the brackets: `《NIMRODS》修改器`. A trainer with a lookup table also needs `"Failed to load the list."`, and one whose payload reads it through `ReadFromGame` (`gcm::ReadFromGame`) also needs `"The game is not responding. Switch back to the game and try again."`, the answer before the game has been read once. A trainer with a payload (`mono`, `il2cpp`, `ue`, `native`) or a `cdp` trainer also needs `"A cheat stopped working."`, the alert for a held cheat whose upkeep failed. A `mono` trainer also needs `"Please restart the game and the trainer."`, the shared payload's refusal once it has lost the game's main thread, and `"The game is still loading. Try again in a moment."`, the refusal of a first click that comes while the game is still starting. A `godot` trainer also needs `"A cheat stopped working."`, `"The game is still loading. Try again in a moment."` and `"The cheat crashed inside the game. Please restart the game."`. A `cdp` trainer shows a Launch Game button of its own at the top of the window, so it also needs `"Launch Game"` and `"Failed to launch game."`. When it launches the game from a path rather than through Steam, it also needs `"Select Game Executable"`, the file picker's title and the prompt under the button before a path is set, and `"Please set the game path first."`. Add every predicted refusal your cheats can return alongside them. If a string lives outside this file — in a lookup table built by the payload, say — list its source in `TRANSLATION_EXTRA` so the font subset covers it.

---

### Step 7 — Build and verify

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

For `none`, the trainer is done here: every cheat was proven in the game before it went into `trainer.h`. For the other runtimes, go on to Step 8.

---

### Step 8 — Test the cheats in the game

For `mono`, `il2cpp`, `ue`, `godot` and `cdp`, the cheats are written from the game's files, without the game running. So the logic in `trainer.h` and the payload meets the running game for the first time here. The same goes for a `native` payload: its data was explored live, but its code first runs in the game now. **Test every cheat's logic in the game.** For `none`, skip this step. Each cheat was proven live before it went into `trainer.h` ([native_trainer_discovery.md](native_trainer_discovery.md)), and running it again proves nothing new.

**What is under test is the logic, not the window.** The framework's UI is tested on its own, so leave the layout, the widgets and the language switch alone. For each cheat, ask: does it do what it should to the game? Does it undo it? Does it refuse where it should, with the right reason?

**How you test is your choice.** Pick whatever reaches the logic most directly and shows the result most clearly, with the trainer or without it. Some ways:
- **Through the built trainer.** This tests `trainer.h` and the payload together, with the real refusal messages, and is usually the most direct: start it, click a cheat, look at the game.
- **Straight at the logic.** For a `cdp` cheat, run its script in the game's page over DevTools. For a `godot` one, read what it changed, and bring the game to where it applies, with `run_gd.py`. Or write a throwaway console program that includes `trainer.h` and calls the method. Or read the value the cheat changed with Cheat Engine.
- **Mixed.** Apply the cheat through the trainer and check its effect in memory, or the other way round.

Stay within what the user agreed to in Step 3. Throwaway test code goes in a scratch folder, never in the trainer's folder.

The tools in `scripts/trainer_making/` cover the trainer route and seeing the game:

| Tool | Does |
|---|---|
| `start_trainer.ps1 "<Game> Trainer"` | Starts the built trainer without administrator rights. Its console output goes to `build/test_logs/<Game> Trainer.log`. |
| `screen\capture_window.ps1 -ProcessName <name> -Out <png>` | Takes a picture of one window, even behind others. `-Scale`, `-Crop`, and `-Count` with `-IntervalMs` for a sequence plus a contact sheet. |
| `screen\input.ps1 click <x> <y> -ProcessName <name>` | Posts a click to the window; also `key`, `text`, `drag`, `scroll`, `move`. `-Real` sends device input instead. |
| `screen\window.ps1 list\|wake\|front\|behind\|close` | Finds windows, makes a background game run frames, brings a window forward, restores a minimized one behind the others, closes one. |

**Why without administrator rights.** A trainer's manifest asks for them. Windows drops input that a program without them sends to an elevated window, and refuses to capture that window; `capture_window.ps1` then fails with "it runs elevated?". A plain `Start-Process` of the trainer asks the user for rights through UAC; don't use it. Started through `start_trainer.ps1`, the trainer runs with your rights, which is enough for a game the user started normally. Only the user can test a game that itself runs as administrator.

**Coordinates.** All three screen tools use the window's client coordinates: the pixels of a capture at `-Scale 1`, whatever the monitor's scaling. Posted input leaves the user's cursor and keyboard alone, and the window can stay behind others. `-Real` moves the user's cursor and brings the window to the front, so use it only with the user's agreement.

**A game that ignores posted clicks**, as Unreal games can, may still be driven without the user's mouse: load a throwaway DLL with `ue\inject.py` that calls the game's own functions on its main thread, such as a menu button's handler or the click on an object. Build it from the SDK in `GCM_Dump`, in a scratch folder. `docs/game_specifics/artisan_of_glimmith_internals.md` has one to start from (maintainer only). When a test crashes the game, repeat the same steps with the cheat off before blaming either side: the probe calls functions at moments the game never would.

The trainer route, step by step; take from it what your way of testing needs:

1. **Build Debug**: `.\build_trainers.ps1 -Trainer "<Game> Trainer"`. A Debug build writes its console to the log: the patches and hooks it applied, and the payload's log lines. A refusal and its reason appear in the trainer's alert, which a capture shows.
2. **Get the game to where the cheats apply.** It is started by you or by the user, as agreed: through Steam with `steam://rungameid/<appid>`, or from its exe. Then a save is loaded. The Step 2 backup is your restore point; if the user has played since, make a fresh one first.
3. **Start the trainer** with `start_trainer.ps1`, and capture it once at `-Scale 1` to find each option's switch or Apply button. Once it has attached, it shows the game's process name in green.
4. **Test each cheat in turn:**
   - Apply or switch it on, and check the game: a capture, or the value itself.
   - Read the log, and the alert if one opened. Dismiss an alert with `input.ps1 key Enter`.
   - Switch a toggle off again, and check that the game is back as it was.
   - Try each refusal you predicted, such as before a save is loaded or out of combat, and check its message.
5. **A game that stops running frames in the background** runs nothing until it is woken. Use `window.ps1 wake -ProcessName <game>`. Posted clicks on the trainer leave the game in front.
6. **A payload fix** (`mono`, `il2cpp`, `ue`, `native`) needs the game restarted. The payload stays loaded for the life of the game process, and a new one with the same name is not loaded over it. So the old payload, and any state it left behind, keeps running until the game restarts. To load a fix:
   1. Close the trainer.
   2. Restart the game.
   3. Rebuild the trainer.
   4. Start it again.

   A `godot` trainer needs none of that for a change to `Godot.gd`: close the trainer, rebuild it and start it again. The new script takes the old one's place on the first click. Only a change to the bridge itself needs the game restarted.
7. **Finish.**
   - Close the trainer with `window.ps1 close -ProcessName "<Game> Trainer"`.
   - Restore the saves from the backup (`saves.ps1 restore`) if the tests changed them, unless the user wants to keep the changes.
   - Close the game only if you started it, and ask if unsure.
   - Build Release last. Debug and Release share `build/bin/`, and on the maintainer's machine the Release build records the trainer. The same goes for any other trainer you built in Debug, for example to check a change to the shared framework: build it in Release again, or its Debug build stays where the release was.
8. **Report each cheat** as tested and working, tested and fixed, or not tested and why: it needs a later level, needs real input, or the game runs elevated. Say how you tested it. A cheat that was not tested is said to be untested, plainly. If a cheat's name, type or behaviour ended up different from the list the user agreed to, say what changed and why.

When you hand back a **payload fix** without having tested it in the game, tell the user to restart the game first, for the reason in item 6.

---

### Checklist

1. Game path and feature list obtained from the user — **ask and stop if either is missing**; better names, types or ways for a cheat to work suggested where you have them
2. Architecture and runtime determined from the install directory; for `mono`, the .NET level too (`netstandard.dll` in `Managed/` or not); for `none`, the case, from recon
3. Saves found and backed up to `backups\<Game>\` before anything touched the game, or reported as not found in the plan
4. **The short plan shown to the user and agreed to** (every cheat with toggle or apply, the primary notices, no implementation) before anything was installed, dumped, launched or attached
5. A native game → [native_trainer_discovery.md](native_trainer_discovery.md). `none`: every cheat proven live (the Cheat Engine loop, or the Lua runner); CE patches and the runner removed; `verify_aobs.py` clean. `native`: the payload refuses any other build of the game
6. Dump tool run, artifacts left inside the game's install directory
7. Folder created with the seven files, named `<Game Name> Trainer`, `_` for any `": "`
8. Manifest complete — every required field explicit, `DATE` today's
9. `main.cpp` is the option list only; decisions live in `trainer.h`; columns filled in reading order, no option split from its sub-rows
10. Every failure path carries its real reason through to the alert
11. `translations.json` complete in both languages, framework keys included
12. Debug and Release both build, Release last; source folder clean; on the maintainer's machine, the Release build recorded `DATE` in `data/gcm_trainers.json`
13. `mono` → `Mono.cs` holds only the cheats, with `MonoPayload.cs` linked rather than copied; held settings applied in `Tick()`; `Mono.csproj` targets the game's .NET level; the build's payload check passed (where it was skipped: the report says the payload was not checked)
14. `mono`, `il2cpp`, `ue`, `native`, `godot`, `cdp` → every cheat's logic tested in the game (Step 8), through the trainer or directly, with the result and the way for each in the report; the save restored; anything started for the test closed. `none` → not tested again
15. On the maintainer's machine: helpers and docs fixed where the session showed them falling short; an unusual game has its `docs/game_specifics/` notes. In a clone: the shared files left as they were, and any local change to them mentioned in the report
