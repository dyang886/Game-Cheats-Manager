"""Runs Lua inside a game, through a runner cave in Cheat Engine (see
docs/native_trainer_discovery.md, "Lua").

For a game written in Lua, this is the live loop: every question about the game's state, and every
cheat, is a chunk of Lua the game runs on its own thread, with its own functions. Cheat Engine must
be running (native/ce_start.ps1) and attached to the game (process_attach).

    python -I scripts/trainer_making/lua/lua_run.py install <runner.json>
    python -I scripts/trainer_making/lua/lua_run.py run -e "return tostring(levelName)"
    python -I scripts/trainer_making/lua/lua_run.py run <chunk.lua> [--timeout 3000]
    python -I scripts/trainer_making/lua/lua_run.py run --trainer "<Game> Trainer" --method completeLevel
                                                        [--prelude "local explode = true"]
    python -I scripts/trainer_making/lua/lua_run.py remove <runner.json>

runner.json describes the game's runner, for runner_x86.aa; keep it beside the game's dump
(<game dir>/gcm_dump/runner.json):

    {"site": "Game.exe+3BF06", "length": 6, "lua": "5.1",
     "state": ["mov ecx,[esi+0C]", "mov ebx,[ecx+0C]"],
     "gettop": "Game.exe+98330", "settop": "Game.exe+98350", "tolstring": "Game.exe+98740",
     "pcall": "Game.exe+990A0", "loadbuffer": "Game.exe+9FC20"}

site and length: the instructions the jump replaces, 5 bytes or more, none of them relative (a
call, jmp or jcc cannot be replayed). state: instructions that leave the lua_State* in ebx. "lua":
"5.2" or later calls lua_pcallk and luaL_loadbufferx instead - written, not yet proven in a game.
install records the patch id in runner.json; remove releases it.

run prints what the chunk returned (its first value, as a string), or the error. --trainer runs a
cheat's script exactly as the trainer's trainer.h holds it: the raw string literal (R"LUA(...)LUA")
in the named method, after --prelude, which stands in for the lines the method builds from its
arguments. A chunk that does not return within the timeout is still waiting for a frame: a game
that stops while it is not the focused window runs it once woken
(screen\\window.ps1 wake -ProcessName <game>).
"""

import argparse
import json
import re
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent / "native"))
from ce_mcp import Gateway  # noqa: E402

ROOT = HERE.parents[2]
TEMPLATE = HERE / "runner_x86.aa"
SCRIPT_LIMIT = 12288 - 1   # gcm_script, less the terminating zero
RELATIVE = re.compile(r"^(call|jmp|j[a-z]{1,3}|loop[a-z]*|jecxz)\b", re.I)


def read_site(gateway, site, length):
    """The bytes and instructions at the hook site, read from the running game."""
    source = f"""
local at = getAddress({json.dumps(site)})
local bytes = readBytes(at, {length}, true)
if not bytes then return 'unreadable' end
local hex = {{}}
for i, b in ipairs(bytes) do hex[i] = string.format('%02X', b) end
local lines, cursor = {{}}, at
while cursor < at + {length} do
  lines[#lines + 1] = disassemble(cursor)
  cursor = cursor + getInstructionSize(cursor)
end
return table.concat(hex, ' ') .. '\\n' .. table.concat(lines, '\\n') .. '\\n' .. (cursor - at)
"""
    reply = gateway.lua(source)
    if reply == "unreadable":
        sys.exit(f"Cannot read {site} in the game - is Cheat Engine attached to it?")
    lines = reply.splitlines()
    return lines[0], lines[1:-1], int(lines[-1])


def install(args):
    config_path = Path(args.config)
    config = json.loads(config_path.read_text(encoding="utf-8"))
    if config.get("patchId"):
        sys.exit(f"runner.json records a runner already installed (patch {config['patchId']}): remove it first.")
    length = int(config["length"])
    if length < 5:
        sys.exit("length must cover the 5-byte jump.")
    modern = str(config.get("lua", "5.1")) != "5.1"

    gateway = Gateway()
    try:
        original, instructions, covered = read_site(gateway, config["site"], length)
        print(f"site {config['site']}:")
        for line in instructions:
            print(f"  {line}")
        if covered != length:
            sys.exit(f"length {length} ends inside an instruction: the instructions cover {covered} bytes.")
        for line in instructions:
            text = line.split(" - ")[-1].strip()
            if RELATIVE.match(text):
                sys.exit(f"'{text}' addresses relative to itself and cannot be replayed from the cave: pick another site.")

        # The placeholders are filled in the script, not in the comments above it that explain them.
        template = TEMPLATE.read_text(encoding="utf-8")
        script = template[template.index("[ENABLE]"):]
        fills = {
            "<SITE>": config["site"],
            "<ORIGINAL>": original,
            "<NOPS>": "\n".join("  nop" for _ in range(length - 5)),
            "<STATE>": "\n".join(f"  {line}" for line in config["state"]),
            "<GETTOP>": config["gettop"], "<SETTOP>": config["settop"], "<TOLSTRING>": config["tolstring"],
            "<PCALL>": config["pcall"], "<LOADBUFFER>": config["loadbuffer"],
            "<PCALL_EXTRA>": "  push 0\n  push 0" if modern else "",
            "<LOADBUFFER_EXTRA>": "  push 0" if modern else "",
            "<PCALL_POP>": "18" if modern else "10",
            "<LOADBUFFER_POP>": "14" if modern else "10",
        }
        for key, value in fills.items():
            script = script.replace(key, value)
        leftover = re.findall(r"<[A-Z_]+>", script)
        if leftover:
            sys.exit(f"runner.json leaves {', '.join(sorted(set(leftover)))} unfilled.")

        result = gateway.call("asm_apply", {"script": script})
        patch = result.get("patchId") if isinstance(result, dict) else None
        if not patch:
            sys.exit(f"Cheat Engine did not apply the runner: {json.dumps(result, ensure_ascii=False)}")
        config["patchId"] = patch
        config_path.write_text(json.dumps(config, indent=2) + "\n", encoding="utf-8")
        print(f"runner installed (patch {patch}); try: lua_run.py run -e \"return _VERSION\"")
    finally:
        gateway.close()


def remove(args):
    config_path = Path(args.config)
    config = json.loads(config_path.read_text(encoding="utf-8"))
    patch = config.get("patchId")
    if not patch:
        sys.exit("runner.json records no installed runner.")
    gateway = Gateway()
    try:
        gateway.call("asm_release_patch", {"patchId": patch})
    finally:
        gateway.close()
    del config["patchId"]
    config_path.write_text(json.dumps(config, indent=2) + "\n", encoding="utf-8")
    print(f"runner removed (patch {patch})")


def trainer_script(folder, method, prelude):
    """The raw string literal a trainer.h method runs, with prelude in front."""
    path = Path(folder)
    if not path.is_absolute() and not path.exists():
        path = ROOT / "trainers" / folder
    source = (path / "trainer.h").read_text(encoding="utf-8")
    start = re.search(rf"\b{re.escape(method)}\s*\(", source)
    if not start:
        sys.exit(f"No method {method} in {path / 'trainer.h'}.")
    literal = re.compile(r'R"(\w*)\((.*?)\)\1"', re.S).search(source, start.end())
    if not literal:
        sys.exit(f"No raw string literal after {method} in trainer.h.")
    body = literal.group(2)
    return (prelude.replace("\\n", "\n") + "\n" if prelude else "") + body


def run(args):
    if args.e is not None:
        chunk = args.e
    elif args.trainer:
        if not args.method:
            sys.exit("--trainer needs --method.")
        chunk = trainer_script(args.trainer, args.method, args.prelude)
    elif args.file:
        chunk = Path(args.file).read_text(encoding="utf-8")
    else:
        sys.exit("Give the chunk: -e \"<code>\", a file, or --trainer and --method.")
    data = chunk.encode("utf-8")
    if len(data) > SCRIPT_LIMIT:
        sys.exit(f"The chunk is {len(data)} bytes; the runner holds {SCRIPT_LIMIT}. "
                 "Split it: a chunk can leave functions in a global for the next one.")

    source = f"""
local data = {{{",".join(map(str, data))}}}
local script = getAddress('gcm_script')
if script == 0 or script == nil then return 'NO_RUNNER' end
writeBytes(script, data)
writeBytes(script + #data, 0)
writeInteger('gcm_length', #data)
local id = (readInteger('gcm_done') or 0) + 1
writeInteger('gcm_pending', id)
local started = getTickCount()
while readInteger('gcm_done') ~= id do
  if getTickCount() - started > {args.timeout} then return 'TIMEOUT' end
  sleep(5)
end
return readInteger('gcm_status') .. '\\n' .. (getTickCount() - started) .. '\\n' .. (readString(getAddress('gcm_reply'), 4095) or '')
"""
    gateway = Gateway()
    try:
        reply = gateway.lua(source)
    finally:
        gateway.close()
    if reply == "NO_RUNNER":
        sys.exit("No runner in the game: lua_run.py install <runner.json> first.")
    if reply == "TIMEOUT":
        sys.exit(f"The game has not run the chunk within {args.timeout} ms; it is still queued. A game that "
                 "stops while unfocused runs it once woken: screen\\window.ps1 wake -ProcessName <game>. "
                 "A run before then replaces it.")
    status, elapsed, text = (reply.split("\n", 2) + ["", ""])[:3]
    sys.stdout.reconfigure(encoding="utf-8")
    if status == "0":
        print(text if text else "(no value)")
        print(f"-- ran in {elapsed} ms", file=sys.stderr)
    else:
        kind = {"1": "yield", "2": "runtime error", "3": "syntax error", "4": "out of memory", "5": "error in the error handler"}
        print(f"{kind.get(status, 'error ' + status)}: {text}")
        sys.exit(1)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    commands = parser.add_subparsers(dest="command", required=True)
    p = commands.add_parser("install")
    p.add_argument("config")
    p.set_defaults(handler=install)
    p = commands.add_parser("remove")
    p.add_argument("config")
    p.set_defaults(handler=remove)
    p = commands.add_parser("run")
    p.add_argument("file", nargs="?")
    p.add_argument("-e", help="the chunk itself")
    p.add_argument("--trainer", help="a trainer folder, under trainers/ or a path")
    p.add_argument("--method", help="the trainer.h method whose script to run")
    p.add_argument("--prelude", help="lines put before the script; \\n separates them")
    p.add_argument("--timeout", type=int, default=3000, help="ms to wait for the game to run it")
    p.set_defaults(handler=run)
    args = parser.parse_args()
    args.handler(args)


if __name__ == "__main__":
    main()
