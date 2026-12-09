"""Finds the C functions a game registers into Lua (see docs/native_trainer_discovery.md, "Lua").

Lua's libraries, and usually the game's own bindings, register their C functions from luaL_Reg
tables: pairs of (name, function) pointers ending in a null pair. Those tables survive in the
binary whatever the compiler inlined or renamed, so they name code no signature would:

    python -I scripts/trainer_making/lua/lua_api.py "<game dir>/<Game>.exe" [--grep pcall,load]
    python -I scripts/trainer_making/lua/lua_api.py "<game dir>/gcm_dump/<Game>_<base>.bin"

A module packed on disk (recon.py says so) may hide them. Steam's DRM wrapper encrypts only the
code, so its tables still read; a packer that compresses the whole module leaves nothing to find.
Then pass a dump of it from the running game, named <anything>_<hex base>.bin as the doc's dump
recipe writes it. Each function prints as module+offset, the form Cheat Engine and CodeSite take.

The C API a runner cave calls is not registered itself, but the base library's functions call it
first thing, in Lua 5.1:
    loadstring -> luaB_loadstring: luaL_checklstring, then luaL_loadbuffer
    pcall      -> luaB_pcall: luaL_checkany, lua_gettop, then lua_pcall
    tostring   -> luaB_tostring: ... lua_tolstring (through luaL_tolstring in 5.2+)
    select, unpack and most others end in lua_settop or lua_gettop
Disassemble those few in Cheat Engine (code_disassemble) to read the calls off.
"""

import argparse
import re
import struct
import sys
from pathlib import Path

IDENTIFIER = re.compile(rb"[A-Za-z_][A-Za-z0-9_.]{0,63}\x00")
BASE_HINTS = ("loadstring", "load", "pcall", "xpcall", "tostring", "setfenv", "getfenv", "dofile", "loadfile")


class Image:
    """A PE module as it sits in memory: from a file on disk (sections mapped by their raw
    offsets, pointers at the preferred base) or from a dump of the running module (a flat image,
    pointers at the base it was loaded at)."""

    def __init__(self, path, base=None):
        data = Path(path).read_bytes()
        if data[:2] != b"MZ":
            raise ValueError("not a PE file")
        pe = struct.unpack_from("<I", data, 0x3C)[0]
        if data[pe:pe + 4] != b"PE\0\0":
            raise ValueError("no PE header")
        machine, sections, _, _, _, optional_size = struct.unpack_from("<HHIIIH", data, pe + 4)
        self.x64 = machine == 0x8664
        self.ptr = 8 if self.x64 else 4
        optional = pe + 24
        preferred = struct.unpack_from("<Q", data, optional + 24)[0] if self.x64 else struct.unpack_from("<I", data, optional + 28)[0]
        size_of_image = struct.unpack_from("<I", data, optional + 56)[0]
        self.flat = len(data) == size_of_image
        self.name = Path(path).stem
        if self.flat:
            match = re.search(r"_([0-9A-Fa-f]+)$", self.name)
            if base is None and not match:
                raise ValueError("a dump needs its load base: name it <Game>_<hex base>.bin or pass --base")
            self.base = base if base is not None else int(match.group(1), 16)
            self.name = self.name[:match.start()] if match else self.name
            self.memory = data
        else:
            self.base = base if base is not None else preferred
            self.memory = bytearray(size_of_image)
        self.sections = []
        table = optional + optional_size
        for i in range(sections):
            raw = data[table + 40 * i:table + 40 * (i + 1)]
            name = raw[:8].rstrip(b"\0").decode("ascii", "replace")
            vsize, rva, rawsize, rawptr = struct.unpack_from("<IIII", raw, 8)
            flags = struct.unpack_from("<I", raw, 36)[0]
            if not self.flat:
                chunk = data[rawptr:rawptr + min(rawsize, vsize or rawsize)]
                self.memory[rva:rva + len(chunk)] = chunk
            self.sections.append((name, rva, max(vsize, rawsize), bool(flags & 0x20000000)))
        self.module = Path(path).name if not self.flat else f"{self.name}.exe"

    def rva(self, va):
        offset = va - self.base
        return offset if 0 <= offset < len(self.memory) else None

    def executable(self, rva):
        return any(start <= rva < start + size and execute for _, start, size, execute in self.sections)

    def identifier(self, rva):
        match = IDENTIFIER.match(self.memory, rva)
        return match.group()[:-1].decode("ascii") if match else None


def find_tables(image):
    """Every run of two or more (name, C function) pairs in the module's data, ended by a null
    pair - the shape of a luaL_Reg table. A lone pair is kept only when its name is one the base
    library registers."""
    p = image.ptr
    code = "<Q" if image.x64 else "<I"
    entries = {}
    for name, start, size, execute in image.sections:
        if execute:
            continue
        end = min(start + size, len(image.memory)) - 2 * p
        for at in range(start - start % p, end, p):
            name_va, func_va = struct.unpack_from(code, image.memory, at)[0], struct.unpack_from(code, image.memory, at + p)[0]
            name_rva, func_rva = image.rva(name_va), image.rva(func_va)
            if name_rva is None or func_rva is None or not image.executable(func_rva):
                continue
            label = image.identifier(name_rva)
            if label:
                entries[at] = (label, func_rva)
    tables, seen = [], set()
    for at in sorted(entries):
        if at in seen:
            continue
        run = []
        cursor = at
        while cursor in entries:
            run.append(entries[cursor])
            seen.add(cursor)
            cursor += 2 * p
        terminated = struct.unpack_from(code, image.memory, cursor)[0] == 0
        if len(run) >= 2 or (len(run) == 1 and run[0][0] in BASE_HINTS):
            tables.append((at, run, terminated))
    return tables


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("module", help="the exe or DLL Lua lives in, or a dump of it")
    parser.add_argument("--base", type=lambda v: int(v, 16), help="a dump's load base, in hex")
    parser.add_argument("--grep", help="only functions whose name contains one of these words, comma-separated")
    args = parser.parse_args()
    sys.stdout.reconfigure(encoding="utf-8")

    image = Image(args.module, args.base)
    words = [w.strip().lower() for w in args.grep.split(",")] if args.grep else None
    tables = find_tables(image)
    shown = 0
    print(f"{image.module}: {'x64' if image.x64 else 'x86'}, {'dump at base 0x%X' % image.base if image.flat else 'file on disk'}")
    for at, run, terminated in tables:
        rows = [(label, rva) for label, rva in run if not words or any(w in label.lower() for w in words)]
        if not rows:
            continue
        names = {label for label, _ in run}
        kind = "base library" if {"pcall", "tostring"} <= names else "string library" if {"gsub", "format"} <= names \
            else "table library" if {"insert", "concat"} <= names else ""
        print(f"\ntable at {image.module}+{at:X}, {len(run)} functions{', ' + kind if kind else ''}{'' if terminated else ' (no null pair after it)'}")
        for label, rva in rows:
            print(f"  {label:<32} {image.module}+{rva:X}")
            shown += 1
    if not tables:
        print("No luaL_Reg tables found. A module packed on disk hides them: pass a dump of the running module.")
    elif shown == 0:
        print("Tables found, but no function matches --grep.")


if __name__ == "__main__":
    main()
