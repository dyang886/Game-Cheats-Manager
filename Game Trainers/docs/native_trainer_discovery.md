## Native trainer discovery

How to build a trainer for a native game, one with no managed metadata: `RUNTIME none`, or `native` when its cheats need a C++ payload. It picks up where [create_trainer.md](create_trainer.md) leaves off once Step 2 has found a native game and the user has agreed to the plan in Step 3. The trainer folder, the manifest, translations and the build are still covered by that document.

A native game comes in one of two cases. Settle which one first, because they differ by days of work:

1. **The game carries readable code.** Its logic is written in a script language that it runs through an interpreter built into the exe. The scripts can be read, and code of your own can run inside the game through that interpreter, calling the game's own functions. Two have been met so far: see [Lua](#lua) and [UnigineScript](#uniginescript).
2. **It is truly native.** Then every cheat is found live with Cheat Engine, value by value and instruction by instruction: see [The Cheat Engine loop](#truly-native-the-cheat-engine-loop). This is the slow case, and it needs the user at the game throughout.

Most end in a `TrainerBase` trainer: see [Writing the trainer](#writing-the-trainer). One whose cheats follow the game's own data structures ends in a `NativeBase` trainer with a payload: see create_trainer.md, Step 2, "`none` or `native`?".

> **Testing.** What is tested is each cheat's logic, in the running game; the trainer's window is tested on its own and is not part of it. In both cases every cheat is proven live before it goes into `trainer.h`, and that proof is its test: the cheats are **not** tested again once the trainer is built. The test step in create_trainer.md, Step 8, is for the runtimes whose cheats are written from the files, without the game, and for a `native` payload, whose code first runs in the game once it is built. You may launch the game whenever the work needs it, within what the user agreed to.

---

### Which case: recon

```
python -I scripts/trainer_making/native/recon.py "<game dir>/<Game>.exe" [--grep health,ammo]
```

Among its findings, recon looks for a script runtime: the runtime's version string in the exe or in a DLL beside it (`lua51.dll`, `Unigine_x86.dll`), and the game's script files, classified by their first bytes as source, bytecode, an archive or unreadable (encrypted or packed). It then prints either `script runtime: Lua ...` with what it found, ending in `-> the game may be written in Lua`, or `script runtime: none found`.

A runtime in the binary does not mean the game is written in it: some games only use Lua for configuration or menus. Read a few of the scripts first (see below). If the things the cheats are about live in them, such as health, score, inventory or level state, it is the script case. A game can also be both: most cheats through its scripts, and one through Cheat Engine.

**A runtime not covered here** (Python, an embedded JavaScript engine, Squirrel, AngelScript and others) gets its own section after [UnigineScript](#uniginescript), written the first time a game brings it, in the same shape: how to read the code, how to run code inside the game, and how a trainer carries it. It is added to `SCRIPT_RUNTIMES` in `recon.py`, and its tools go under `scripts/trainer_making/<runtime>/`. Who writes it depends on the role (see create_trainer.md, [Maintainer or cloner](create_trainer.md#maintainer-or-cloner)).

---

### The tools

The scripts are in `scripts/trainer_making/`, and the tools they drive in `tools/native/`. None of them is tied to a game: they take the module from their arguments, handle x86 and x64 unless they say otherwise, and name addresses `module+offset` in whichever module holds them.

| Folder | Tool | For |
|---|---|---|
| `native/` | `recon.py` | Which case; packer hints; the RTTI class → vtable map |
| | Cheat Engine 7.7 + CheatEngine.Mcp, via `ce_mcp.py` | Scans, memory, disassembly, signatures, Auto Assembler patches |
| | `ce_mcp.py watch` (`ce_watch.lua`) | What writes, reads or calls this, across a round trip with the user |
| | `ce_mcp.py record` (`ce_record.lua`) | Which field moves when the user does X |
| | `ce_inspect.py` | Objects by class, fields by name, vtable diffs |
| | `verify_aobs.py` | Do the trainer's signatures still match this build? |
| `lua/` | `luadis.py` | Listings of compiled Lua 5.1 scripts |
| | `lua_api.py` | The C functions a game registers into Lua, from their `luaL_Reg` tables |
| | `lua_run.py`, `runner_x86.aa` | Run Lua inside the game, through a runner cave |
| `unigine/` | `ung.py` | List and extract a Unigine 1 game's `.ung` archives, its scripts among them |
| `screen/` | `capture_window.ps1` | A picture of one window, even when it is behind others; never the rest of the screen |
| | `window.ps1` | List windows; bring one to the front; `wake` a game that stops in the background; close one |
| | `input.ps1` | Clicks, drags, keys and text to one window |

The screen tools share one coordinate system: the window's client area, in the pixels of a `capture_window.ps1` image at `-Scale 1`, whatever the monitor's DPI scaling. By default, `input.ps1` **posts** its input to the window as messages. The user's cursor and keyboard stay where they are, and the game does not need to be in front. A game that reads raw input or DirectInput ignores posted messages. For those, `-Real` sends device-level input: the window comes to the front and the user's cursor moves. **Ask the user before using it**, each time you need it.

---

### Setup

Both cases need Cheat Engine, except a UnigineScript game, which may do without it. Use your own **Cheat Engine 7.7**. The simplest way to get it is in Game Cheats Manager: search for Cheat Engine and download it. An install from [cheatengine.org](https://www.cheatengine.org/downloads.php) works too.

```powershell
.\scripts\setup_tools.ps1 -Only native                 # tools/native: dotnet (10.x), CheatEngine.Mcp; hooks the plugin into your Cheat Engine
.\scripts\trainer_making\native\ce_start.ps1           # start Cheat Engine with the plugin; it shows "MCP: Enabled"
```

Setup takes the first Cheat Engine 7.7 it finds in three places:
1. the one GCM is set to use;
2. the one an installer registered;
3. the default folder.

For a copy anywhere else, pass `-CheatEngineDir <folder>` once; it is used from then on, until `tools/native/cheat_engine.json` is deleted. With no Cheat Engine 7.7, setup says how to get one and stops.

Setup changes one file in that Cheat Engine: it adds `autorun\gcm_mcp.lua`, which loads the plugin only when `ce_start.ps1` started Cheat Engine. Every other launch is untouched. If the folder is not writable, Windows asks for administrator rights for that one copy. A GCM update of Cheat Engine replaces its folder, file included; `ce_start.ps1` then says to run setup again.

`ce_start.ps1` sets the plugin's environment for that one Cheat Engine. `DOTNET_ROOT` points it at `tools/native/dotnet`, and `DOTNET_ROLL_FORWARD=Major` moves Cheat Engine's own .NET host to .NET 10, which the plugin needs. Its `ce.runtimeconfig.json` asks for .NET 9, and the file itself is not edited. The variables only reach Cheat Engine because it runs `asInvoker`; launched elevated, it would lose them.

`ce_mcp.py` drives the gateway over stdio, so a session without the MCP server registered can still use it, and scripts can batch calls:

```
python -I scripts/trainer_making/native/ce_mcp.py tools [substring]
python -I scripts/trainer_making/native/ce_mcp.py schema <tool>
python -I scripts/trainer_making/native/ce_mcp.py call <tool> '{"json": "args"}'
python -I scripts/trainer_making/native/ce_mcp.py call <tool> @args.json
```

`instanceId` is filled in when one CE is running. Attach with `call process_attach '{"process": "<pid>"}'`. The client raises the gateway's call timeout to 900 s, because a first scan over a large game takes about 45 s, which is exactly the default timeout.

---

### Lua

A game written in Lua is cheated through its own scripts. Each cheat is a chunk of Lua that the game runs on its main thread, calling the same functions its own scripts call. That keeps the game consistent: its HUD, its saves and its rules all go through their usual code. The hard part is done once: a hook that lets the game run a chunk of yours every frame. After that, finding a cheat is reading scripts and trying code live.

[Angry Birds Space](../trainers/Angry%20Birds%20Space%20Trainer/trainer.h) is the first trainer built this way, so it is the example for now. Later Lua trainers join it as examples.

**1. Know which Lua.** recon names the version found in the binary. `luadis.py` prints a compiled script's header: the version, and how wide its numbers are. Lua 5.1 is the common case. Some games build it with a **float** `lua_Number` (4 bytes) instead of a double. Integers above 16,777,216 then lose precision, and a game that saves numbers as text may round them further: Angry Birds Space writes 7 significant digits. A cheat that sets a number must stay inside what survives. LuaJIT and Lua 5.2+ use other bytecode formats: `luadis.py` refuses them by name, so list them with a tool made for that format.

**2. Make the scripts readable.** Source can be read as it is. Bytecode is listed with:

```
python -I scripts/trainer_making/lua/luadis.py -r "<scripts dir>" "<game dir>/gcm_dump/luadis"
```

Then grep the listings for a global to see where it is set and called. When recon calls the scripts unreadable, the game decrypts them before it loads them, so the key is in the running game. There are two ways to recover the scripts:
- Watch the loader. Once you have `luaL_loadbuffer` (step 3), the buffer it is handed is the decrypted chunk. Scripts loaded after you attach can be dumped from there.
- Find the cipher and its key in memory, then decrypt the files on disk. In Angry Birds Space, each script is AES-encrypted and holds a 7z archive. The key was read from the live cipher object, found by scanning memory for its vtable pointer.

Either way, the decrypted copies go in `<game dir>/gcm_dump/`, never into the game's own folders.

**3. Find the C API.** The runner calls five functions: `luaL_loadbuffer`, `lua_pcall`, `lua_gettop`, `lua_settop` and `lua_tolstring`. None of them is registered in Lua, but the base library's functions call them, and `lua_api.py` finds those:

```
python -I scripts/trainer_making/lua/lua_api.py "<game dir>/<Game>.exe" --grep loadstring,pcall,tostring
```

It lists every `luaL_Reg` table in the module, which covers Lua's libraries and often the game's own bindings. Disassemble `loadstring`, `pcall` and `tostring` in Cheat Engine (`code_disassemble`) and read the calls off:
- `luaB_loadstring` calls `luaL_loadbuffer`.
- `luaB_pcall` calls `lua_gettop`, then `lua_pcall`.
- `luaB_tostring` ends in `lua_tolstring`.
- `lua_settop` is called by most of the others.

A module packed on disk may need a live dump in place of the exe (see the dump recipe in [Writing the trainer](#writing-the-trainer)). Steam's DRM wrapper encrypts only the code, so its tables still read from the file on disk.

**4. Find a hook that runs every frame and can reach the `lua_State`.** The engine calls into its scripts every frame, usually an update or tick function. Find that call:
1. Put a `callers` watch on `lua_pcall` (or on `lua_call`).
2. Among its return addresses, take the one that is hit at the frame rate from the engine's own loop.
3. Pick a site just before that call. It must be at least 5 bytes long, with no instruction that is relative to its own address: not a `call`, `jmp` or `jcc`. A register chain at that site must lead to the `lua_State`; check it against the first argument `lua_pcall` receives.

Code run there is on the main thread, between the game's own Lua calls, and the runner restores the stack top afterwards. In Angry Birds Space the site is the argument pushes before the call to the scripts' `update`, and the state is `[[esi+0C]+0C]`.

**5. Install the runner.** Describe it in `<game dir>/gcm_dump/runner.json`: the site and its length, the instructions that leave the `lua_State*` in `ebx`, and the five functions, all as `module+offset`. The format is at the top of `lua_run.py`. Then:

```
python -I scripts/trainer_making/lua/lua_run.py install "<game dir>/gcm_dump/runner.json"
python -I scripts/trainer_making/lua/lua_run.py run -e "return _VERSION"
```

`install` reads the site's bytes from the game, refuses a relative instruction, and applies [runner_x86.aa](../scripts/trainer_making/lua/runner_x86.aa) through Cheat Engine. The runner is x86 only so far. A 64-bit game needs an x64 runner (arguments in `rcx`, `rdx`, `r8`, `r9`, 32 bytes of shadow space, the stack aligned to 16), written the first time a game needs it. Lua 5.2+ (`"lua": "5.2"`) is written but not yet proven in a game.

**6. Explore and build each cheat live.** `run -e "<code>"` or `run <file.lua>` prints what the chunk returned, or its error. Find what a cheat needs in the listings, then try it in the game and iterate. What has held so far:
- **Call the game's functions rather than writing its tables by hand.** For example, to end a level, mark its goals destroyed and let the game run its own ending.
- **For something that plays out over time, use the game's own timers or event queue.** Calling the runner once per step is the wrong way. Angry Birds Space's blasts are queued with its `addEventCall`.
- **Wrapping a game function** (replacing it with one that calls the original) is installed once per game run, guarded by a global of your own, so a second run does not wrap the wrapper. Games usually ship without Lua's `debug` library, so a wrapper cannot be taken off again. `setfenv` can still make an old one inert: give it an environment in which its flag reads false.
- **Keep scripts small.** The trainer's cave holds a fixed number of bytes, and `luaL_loadbuffer` reads as many as it is told, past the buffer's end: a script larger than the buffer crashed Angry Birds Space. `lua_run.py` refuses anything over its 12 KB.
- **A game that stops running frames in the background** leaves `run` waiting: it times out and says so. `screen\window.ps1 wake -ProcessName <game>` makes it run frames without taking the foreground.

**7. Contain the side effects before you test anything that touches progress.** A live test changes the real game:
- the save, often written at once and synced to the cloud;
- leaderboards and achievements;
- unlock state.

For the session:
- **Stub the writers and the online calls in Lua.** Keep the originals in a global so you can put them back.
- **Snapshot the save tables** with a deep copy. The save folder on disk was backed up before the session (create_trainer.md, Step 2).
- **Afterwards, diff the live tables** against the snapshot, put back what changed, and restore the stubs.

Ask the user before anything that cannot be undone. Tell them what changed and what you put back.

**8. Prove each cheat as the trainer will run it.** Once `trainer.h` holds a cheat's script, run that exact text:

```
python -I scripts/trainer_making/lua/lua_run.py run --trainer "<Game> Trainer" --method completeLevel --prelude "local explode = true"
```

`--prelude` stands in for the lines the method builds from its arguments. Try the cheat in the state it is for, and in the states it should refuse, such as not in a level or a level already over. That is the cheat's test; the built trainer only carries the same text to the game.

**9. The trainer** is a `TrainerBase` with one hook: the runner, written as a `CaveBuilder` cave. A `runScript` method hands it a script and waits for the reply. Copy the structure from [Angry Birds Space](../trainers/Angry%20Birds%20Space%20Trainer/trainer.h):
- `installRunner` finds the five functions and the site by signature.
- `runScript` waits up to `PICKUP_WAIT` for the game to run the script. If it does not, it answers OK and the script runs when the game resumes.
- `pump` and `takePayloadEvents` deliver a refusal that comes after the answer to the click it belongs to.
- `stopRunner` runs in the destructor and in `detach()`.

Check the signatures with `verify_aobs.py`.

**10. Remove the runner** with `lua_run.py remove "<game dir>/gcm_dump/runner.json"` before the user runs the trainer. The trainer's signature for the site cannot match code that Cheat Engine has already replaced with a jump.

---

### UnigineScript

A game on the Unigine 1 engine keeps its rules in UnigineScript, a C++-like language that an interpreter in `Unigine_x86.dll` runs. The scripts ship as **source**, comments included, and the interpreter keeps every name at run time. So the cheats are variables you can read about, and then look up by name in the running game.

[Oil Rush](../trainers/Oil%20Rush%20Trainer/Native.cpp) is the first trainer built this way, so it is the example for now. The first half of its `Native.cpp` is the interpreter's data structures and the lookup by name.

**1. Extract the scripts.**

```
python -I scripts/trainer_making/unigine/ung.py list "<game dir>/data/<name>.ung"
python -I scripts/trainer_making/unigine/ung.py extract "<game dir>/data/<name>.ung" "<game dir>/gcm_dump/scripts" "\.(h|cpp)$"
```

Do this for every archive. The engine's own scripts (`core`) are worth having too: they hold the container classes the game uses.

**2. Read how the game keeps the value.** Grep for the word on screen, and follow it to the variable and to everything that writes it. Look for what is derived from it: a limit it is clamped to, a statistic that counts its changes, a save function. Oil written over the storage limit is counted as lost on every tick, and that alone ruined a mission's statistics.

**3. Find the engine's functions.** `Unigine_x86.dll` is not packed, and its error messages name the function they are in (`Interpreter::...`, `NameSpace::...`). From those strings, find:
- `EngineInterpreter::runFunction(name)`: the engine calls it for the script's `update`, `flush` and the rest;
- `NameSpace::isVariable`, `getVariableID`, `isArray`, `getArrayID`: these take a full name, such as `Game::PlayerOptions::oil`. **Ask `is...` first.** The `get...` functions raise a script error when the name does not exist.
- `Console::run`: it queues a console command.

**4. Look at the variables live**, from outside, before you write the payload. A short Python script with `ReadProcessMemory` is enough: it follows the structures in Oil Rush's `Native.cpp`, prints a variable by name, and watches it change. On the maintainer's machine, `docs/game_specifics/oil_rush_internals.md` has one, with scripts to queue a console command and to keep the game running in the background. The offsets belong to that engine build; in another Unigine 1 game, check them, don't assume them.

**5. The trainer is `RUNTIME native`.** Hook `runFunction`. Around the calls that matter, put the cheat's value in before the script runs, and take it out again after:
- **Look every variable up by name, on every call.** Scripts rebuild their arrays, and loading a map replaces everything, so a pointer kept over a call may be stale.
- **Take out what the game keeps books on**, such as a limit or a storage size. The game writes all its script variables into a save, so a value left in place ends up there. Nothing left in place also means that switching the cheat off needs no clean-up.
- **Change only the entry of the player at this computer.** Most arrays have one per player.
- **Never hook the interpreter's own instructions** and pick your target by its value. Every number in every script passes through them, so sooner or later another variable has the same value and gets overwritten. The first Oil Rush trainer did that, and it caused script errors.
- **Stay out of multiplayer.** Every player's computer runs the same simulation, and one that differs falls out of step.

**6. Test it.** Such a game may read the mouse and keyboard through DirectInput and the real cursor, and then posted clicks do nothing in it. The console does most of what you need instead: `state_restore <save>` loads a save, `state_save <file>` writes one to a place of your own, `world_load` changes the map, `show_fps 1` shows the frame rate, and `quit` ends the game.
- **Read the log after every test.** The game writes `log.html` in its profile folder. A script error there ("bad operands", "update function return 0") ends the level for the player, even when nothing looks wrong at first.
- **It stops running frames when it is not in front**, and `window.ps1 wake` alone may not start it again. The engine has a flag for this, `engine.app.setUpdate`; set it from outside for the session.
- **Compare a save made with the cheats on** with the game's own values.

---

### Truly native: the Cheat Engine loop

A native cheat ends as one of three things in `trainer.h`:
- an AOB-located **code cave** at the instruction that touches the value;
- an AOB-located **byte patch**;
- a **value write** through a pointer chain from a static root.

Getting there needs a way to make the game change state and to see it change. The tools cover the seeing. The changing is the user, who is in the loop for anything that needs gameplay; the screen tools let you do the simple parts yourself, like menus, a key press or standing still.

Most `RUNTIME none` trainers in `trainers/` are examples of where this loop ends up. [Ratchet & Clank_Rift Apart Trainer](../trainers/Ratchet%20&%20Clank_Rift%20Apart%20Trainer/) was the first built with it, and is the one to read for the loop itself: every hook in its `trainer.h` says where the value lives and why that site was chosen.

**1. Static recon.** `recon.py <exe>` — or the DLL, when the game's code lives in one. A packed `.text` means signatures cannot be checked on disk and the live dump is the only source; dump the module once attached, so `verify_aobs.py` has something to check them against (see [Writing the trainer](#writing-the-trainer)). The RTTI map (written to `<game dir>/gcm_dump/recon.json`) is what makes the rest fast: class names for every vtable pointer, and every instance of a class findable by scanning for its vtable. The game version usually sits in the window title (`window.ps1 list`); the Steam build id is not it.

**2. Attach** with `process_attach`; attach the debugger (`debugger_attach`, `windows`) only when a watch needs it.

**3. Find the value.** Ask the user for the number on screen, or read it yourself with `capture_window.ps1`. `scan_first` in a **named** scanner (synchronous; `main` is asynchronous), have the value change, `scan_next`. Expect most survivors to be **HUD copies** — UI data models that mirror the real value. Separate them by **write-and-observe**: write a new value into one candidate and read the others; the authoritative one is the one the copies follow. A value no int scan finds may be a float — trace the HUD instead: a write watch on the HUD copy gives the code that fetches the real value (ammo in Rift Apart came back as a float through a virtual getter).

**4. Find the object, not just the address.** Read the pointer-sized slots before the value and name the vtable pointers (`ce_inspect.py dump`). From a class name, `instances` finds every live object of it; `vtables` shows which methods a class overrides. Components often carry a pointer cache that lists their siblings, and one static pointer to the player object (search the module for the object's address) is usually all the root a trainer needs.

**5. Find the code.** `ce_mcp.py watch <name> <addr> <size> write|access|execute|callers`, then `report <name>`. Each distinct instruction is logged once with its first registers and the return addresses on its stack; `callers` keys an execute watch on a function's entry by return address instead. Write and access watches trap after the instruction, so disassemble one back (`code_disassemble` with `before`). The debug registers allow four watches; `unwatch` the ones you are done with — every hit is a Lua callback, and a watch on a hot address slows the game.

**6. Timing-dependent behaviour** (a jump counter, an animation state): `record <name> <addr> <size>` samples a region on a timer while the user plays a described sequence, then `record-report` filters fields by how they changed. When the question is *which of these knobs changes X*, write a **probe**: a CE Lua timer that steps through candidates in phases while the recorder measures the outcome (speed from position samples), with a safety cut-off and a teleport filter. This is how Rift Apart's run-speed tunable was found after four failed hooks.

**7. Pick the hook site and check it is not shared.** Compare the function across classes with `vtables`; a slot two classes share is code that also runs for enemies, and the cave must check the object's vtable (`CaveBuilder::vtableCheck`). `aob_generate_signature` with `verify` gives a unique signature; check it offline too with `verify_aobs.py` once it is in `trainer.h`.

**8. Prove it live.** Write the cave as a CE Auto Assembler script and `asm_apply` it; exercise it, or have the user do so; `asm_release_patch` it. Only then translate it into `trainer.h` with `CaveBuilder`. **Release every patch before the user runs the trainer** — a trainer's AOB scan cannot find code CE has already replaced with a jump.

#### Talking to the user

The user is the game-state oracle, and every round trip costs them. Batch the actions one message asks for ("fire twice, take one hit, run for five seconds"), say exactly what to do and for how long, and set every watch and recorder up *before* sending the message. MCP capture jobs (`debugger_start_capture`) expire after at most 300 s — too short for a round trip; use `ce_mcp.py watch`, which does not expire. Read the HUD yourself with `capture_window.ps1` when the user only needs to stand still. Stay inside the plan the user agreed to: real input, restarting the game, or anything that reaches beyond the game's memory is asked for first.

#### Pitfalls this pipeline has already paid for

- **A Lua breakpoint callback must continue the thread.** Returning 1 only keeps CE's debugger window away; without `debug_continueFromBreakpoint(co_run)` the game freezes on the first hit. `ce_watch.lua` does this.
- **Scaling a position step can compound.** If locomotion measures the speed the character actually moved and feeds it into the next step, any extra distance grows exponentially — even ×1.1. Look for the speed tunable instead, with a probe.
- **Hooking a shared setter is dangerous** even with a vtable check when other callers pass unrelated values (placement, respawn). Hook the path the feature uses.
- **Making the player immune is not god mode** if enemies read the same flag to decide whether to attack. Rejecting the damage where it arrives keeps their behaviour.
- **A game crash wedges the plugin's leases** on the dead process; restart CE (`ce_start.ps1`) rather than fighting `runtime_release_resources`.
- **Objects move on a checkpoint reload.** Re-resolve from the static root; never carry heap addresses across one.
- **With Hyper-V on**, CE's DBVM is unavailable. User-mode hardware breakpoints have been enough for single-player games.

---

### Writing the trainer

Each cheat is a named modification on [TrainerBase.h](../common/include/TrainerBase.h), and `disable(name)` undoes any of them — the header's opening comment is the reference:

| What the cheat does | Call |
|---|---|
| Overwrite instructions in place | `patchCode(name, CodeSite::aob(module, "0F 85 ?? ..", offset), {0x90, 0xE9})` |
| Jump to a code cave | `hookCode(name, site, overwriteLen, [](CaveBuilder &cave) { ... })` |
| Keep a value at a pointer chain's end | `holdValue(name, {module, {rva, off, ...}}, value)` / `freezeValue<T>(name, chain)` |
| Keep tunables at original × factor | `scaleValues(name, chain, {fieldOffsets}, factor)` — originals restored on disable |
| One-off read or write | `readValue(chain, out)` / `writeValue(chain, value)` |
| Change a live cave's data | `writeCaveData(name, label, value)` |
| Let a second cave reach the first's data | `caveLabelAddress(name, label)` — name the second so it sorts first; `disableAll()` goes in name order |

A `CodeSite` is an AOB as Cheat Engine prints it — the only signature format, and the one `verify_aobs.py` reads — or `CodeSite::rva(module, rva)` for code no signature pins down. A null module searches all executable memory, which is where JIT-compiled code lives.

The cave body gets a [CaveBuilder](../common/include/CaveBuilder.h) that already knows the cave's address, the hooked address and the bytes the jump replaced: `original()` replays them, `jmpBack()` returns after them, `label` / `jumpTo` branch inside the cave, `ripRelative` (x64) or `address` (x86) reach data placed after the code, `originalBranchTarget` re-encodes a `call`/`jmp rel32` that was overwritten, and `vtableCheck` guards a function shared with other classes. `build()` throws on a label that is never bound, and the throw reaches the alert. An overwritten instruction that addresses relative to itself cannot be replayed with `original()` — re-encode it, or pick another site.

RVAs (a vtable, a static root, a tunable) are pinned to the build; name them in one place in `trainer.h` with the build they come from. Signatures locate code and survive more updates; check them after every game update:

```
python -I scripts/trainer_making/native/verify_aobs.py "trainers/<Game> Trainer" "<game dir>/<Game>.exe" [<game dir>/<code>.dll ...]
```

Pass every module the trainer's signatures are in; each has to match exactly once across them.

A module whose code is packed on disk, such as an exe in the Steam DRM wrapper, matches nothing there. Pass a dump of it from the running game in its place, made while CE is attached. `module_get` gives the module's `base` and `size`, and CE's `writeRegionToFile` writes those bytes into `gcm_dump/`. Put the call in a JSON file, which avoids shell quoting, and run it with `ce_mcp.py call lua_execute @dump.json`:

```
{"source": "return writeRegionToFile([[<game dir>/gcm_dump/<Game>_<base>.bin]], 0x<base>, <size>)"}
```

`verify_aobs.py` reads a file exactly `size` bytes long as such a dump, and `lua_api.py` reads the base from its name. The dump only covers the build that was running, so after a game update, make a new one.
