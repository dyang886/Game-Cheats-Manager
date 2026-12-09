"""Lists compiled Lua 5.1 scripts (see docs/native_trainer_discovery.md, "Lua").

A game that ships its scripts compiled carries them as Lua bytecode: files that start with ESC "Lua"
(after any decryption the game does first). This prints each function of a script with its
instructions, locals, upvalues and constants resolved, which is enough to read what the game does
and which of its globals a cheat can call:

    python -I scripts/trainer_making/lua/luadis.py <script.lua>              to the console
    python -I scripts/trainer_making/lua/luadis.py <script.lua> -o out.txt
    python -I scripts/trainer_making/lua/luadis.py -r <scripts dir> <out dir> every .lua/.luac under it

Any Lua 5.1 build is read: the header says how wide its sizes and numbers are (a float lua_Number,
as Angry Birds Space uses, or an integer one). Lua 5.2 and later, and LuaJIT, use other formats and
are refused by name.
"""

import argparse
import os
import struct
import sys
from pathlib import Path

OPS = ("MOVE LOADK LOADBOOL LOADNIL GETUPVAL GETGLOBAL GETTABLE SETGLOBAL SETUPVAL SETTABLE NEWTABLE "
       "SELF ADD SUB MUL DIV MOD POW UNM NOT LEN CONCAT JMP EQ LT LE TEST TESTSET CALL TAILCALL RETURN "
       "FORLOOP FORPREP TFORLOOP SETLIST CLOSE CLOSURE VARARG").split()
ARITH = {"ADD": "+", "SUB": "-", "MUL": "*", "DIV": "/", "MOD": "%", "POW": "^"}
COMPARE = {"EQ": "==", "LT": "<", "LE": "<="}


class Chunk:
    """A Lua 5.1 binary chunk, read with the sizes its header gives."""

    def __init__(self, data):
        if data[:4] == b"\x1bLJ":
            raise ValueError("LuaJIT bytecode: list it with LuaJIT's own -bl, not this tool")
        if data[:4] != b"\x1bLua":
            raise ValueError("not Lua bytecode (no ESC 'Lua' at the start) - is it still encrypted?")
        if data[4] != 0x51:
            raise ValueError(f"Lua {data[4] >> 4}.{data[4] & 15} bytecode: this tool reads 5.1 only")
        self.data = data
        self.little = data[6] == 1
        self.int_size, self.size_t, self.ins_size, self.num_size, self.integral = data[7], data[8], data[9], data[10], data[11]
        self.order = "<" if self.little else ">"
        self.pos = 12

    def header(self):
        number = f"{'integer' if self.integral else 'float' if self.num_size == 4 else 'double'} ({self.num_size} bytes)"
        return f"Lua 5.1, {'little' if self.little else 'big'}-endian, int {self.int_size}, size_t {self.size_t}, number {number}"

    def _unpack(self, code, size):
        value = struct.unpack_from(self.order + code, self.data, self.pos)[0]
        self.pos += size
        return value

    def byte(self):
        return self._unpack("B", 1)

    def int(self):
        return self._unpack({4: "i", 8: "q"}[self.int_size], self.int_size)

    def size(self):
        return self._unpack({4: "I", 8: "Q"}[self.size_t], self.size_t)

    def number(self):
        if self.integral:
            return self._unpack({4: "i", 8: "q"}[self.num_size], self.num_size)
        return self._unpack({4: "f", 8: "d"}[self.num_size], self.num_size)

    def string(self):
        n = self.size()
        if n == 0:
            return None
        value = self.data[self.pos:self.pos + n - 1].decode("utf-8", "replace")
        self.pos += n
        return value

    def function(self):
        f = {"source": self.string(), "line": self.int(), "last": self.int()}
        f["nups"], f["params"], f["vararg"], f["stack"] = self.byte(), self.byte(), self.byte(), self.byte()
        f["code"] = [self._unpack("I", 4) for _ in range(self.int())]
        constants = []
        for _ in range(self.int()):
            kind = self.byte()
            if kind == 0:
                constants.append(None)
            elif kind == 1:
                constants.append(bool(self.byte()))
            elif kind == 3:
                constants.append(self.number())
            elif kind == 4:
                constants.append(self.string())
            else:
                raise ValueError(f"unknown constant type {kind} at byte {self.pos - 1}")
        f["k"] = constants
        f["protos"] = [self.function() for _ in range(self.int())]
        f["lines"] = [self.int() for _ in range(self.int())]
        f["locals"] = [(self.string(), self.int(), self.int()) for _ in range(self.int())]
        f["upvalues"] = [self.string() for _ in range(self.int())]
        return f


def constant(value):
    if isinstance(value, str):
        return repr(value)
    if isinstance(value, float) and value.is_integer():
        return str(int(value))
    return str(value)


def lister(f):
    """The register and constant names at one instruction: a local's name while it is live."""
    def reg(pc, r):
        live = [name for name, start, end in f["locals"] if start <= pc < end]
        return live[r] if r < len(live) else f"r{r}"

    def rk(pc, x):
        return constant(f["k"][x - 256]) if x >= 256 else reg(pc, x)

    def upvalue(b):
        return f["upvalues"][b] if b < len(f["upvalues"]) else str(b)

    return reg, rk, upvalue


def describe(f, pc, ins):
    reg, rk, upvalue = lister(f)
    op = ins & 0x3F
    a, c, b, bx = (ins >> 6) & 0xFF, (ins >> 14) & 0x1FF, (ins >> 23) & 0x1FF, ins >> 14
    sbx = bx - 131071
    name = OPS[op] if op < len(OPS) else f"OP{op}"
    R = lambda r: reg(pc, r)
    K = lambda x: rk(pc, x)
    if name == "MOVE": text = f"{R(a)} = {R(b)}"
    elif name == "LOADK": text = f"{R(a)} = {constant(f['k'][bx])}"
    elif name == "LOADBOOL": text = f"{R(a)} = {bool(b)}" + ("; skip" if c else "")
    elif name == "LOADNIL": text = ", ".join(R(r) for r in range(a, b + 1)) + " = nil"
    elif name == "GETUPVAL": text = f"{R(a)} = up:{upvalue(b)}"
    elif name == "SETUPVAL": text = f"up:{upvalue(b)} = {R(a)}"
    elif name == "GETGLOBAL": text = f"{R(a)} = _G.{f['k'][bx]}"
    elif name == "SETGLOBAL": text = f"_G.{f['k'][bx]} = {R(a)}"
    elif name == "GETTABLE": text = f"{R(a)} = {R(b)}[{K(c)}]"
    elif name == "SETTABLE": text = f"{R(a)}[{K(b)}] = {K(c)}"
    elif name == "NEWTABLE": text = f"{R(a)} = {{}}"
    elif name == "SELF": text = f"{R(a + 1)} = {R(b)}; {R(a)} = {R(b)}[{K(c)}]"
    elif name in ARITH: text = f"{R(a)} = {K(b)} {ARITH[name]} {K(c)}"
    elif name == "UNM": text = f"{R(a)} = -{R(b)}"
    elif name == "NOT": text = f"{R(a)} = not {R(b)}"
    elif name == "LEN": text = f"{R(a)} = #{R(b)}"
    elif name == "CONCAT": text = f"{R(a)} = " + " .. ".join(R(r) for r in range(b, c + 1))
    elif name == "JMP": text = f"goto {pc + 1 + sbx}"
    elif name in COMPARE: text = f"if ({K(b)} {COMPARE[name]} {K(c)}) ~= {bool(a)} then skip"
    elif name == "TEST": text = f"if {'not ' if c else ''}{R(a)} then skip"
    elif name == "TESTSET": text = f"if {'' if c else 'not '}{R(b)} then {R(a)} = {R(b)} else skip"
    elif name in ("CALL", "TAILCALL"):
        args = ", ".join(R(r) for r in range(a + 1, a + b)) if b else f"{R(a + 1)}..."
        results = "" if c == 1 else (", ".join(R(r) for r in range(a, a + c - 1)) + " = " if c else "... = ")
        text = f"{results}{R(a)}({args})" + (" [tail]" if name == "TAILCALL" else "")
    elif name == "RETURN": text = "return " + (", ".join(R(r) for r in range(a, a + b - 1)) if b else f"{R(a)}...")
    elif name == "FORLOOP": text = f"forloop {R(a)} goto {pc + 1 + sbx}"
    elif name == "FORPREP": text = f"forprep {R(a)} goto {pc + 1 + sbx}"
    elif name == "TFORLOOP": text = f"tforloop {R(a)} -> " + ", ".join(R(r) for r in range(a + 3, a + 3 + c))
    elif name == "SETLIST": text = f"{R(a)}[...] = r{a + 1}..r{a + b}"
    elif name == "CLOSE": text = f"close {a}"
    elif name == "CLOSURE": text = f"{R(a)} = function #{bx} (line {f['protos'][bx]['line']})"
    elif name == "VARARG": text = f"{R(a)}... = ..."
    else: text = f"{a} {b} {c}"
    return name, text


def dump(f, name, out, depth=0):
    indent = "  " * depth
    params = [local[0] for local in f["locals"][:f["params"]]]
    if f["vararg"]:
        params.append("...")
    upvalues = f"  upvalues: {', '.join(u or '?' for u in f['upvalues'])}" if f["upvalues"] else ""
    out.append(f"{indent}function {name}({', '.join(params)})  -- lines {f['line']}-{f['last']}{upvalues}")
    for pc, ins in enumerate(f["code"]):
        op, text = describe(f, pc, ins)
        line = f["lines"][pc] if pc < len(f["lines"]) else 0
        out.append(f"{indent}  [{pc:3}] L{line:<4} {op:<9} {text}")
    for i, proto in enumerate(f["protos"]):
        dump(proto, f"{name}#{i}", out, depth + 1)


def listing(path):
    chunk = Chunk(Path(path).read_bytes())
    out = [f"-- {Path(path).name}: {chunk.header()}"]
    dump(chunk.function(), "main", out)
    return "\n".join(out) + "\n"


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("-r", "--recursive", action="store_true", help="list a folder of scripts into another")
    parser.add_argument("source", help="a script, or with -r a folder")
    parser.add_argument("dest", nargs="?", help="with -r, the folder the listings go to")
    parser.add_argument("-o", "--out", help="write one script's listing here")
    args = parser.parse_args()

    if not args.recursive:
        text = listing(args.source)
        if args.out:
            Path(args.out).write_text(text, encoding="utf-8")
        else:
            sys.stdout.reconfigure(encoding="utf-8")
            sys.stdout.write(text)
        return

    if not args.dest:
        parser.error("-r needs a destination folder")
    listed, failed = 0, []
    for root, _, files in os.walk(args.source):
        for name in files:
            if not name.lower().endswith((".lua", ".luac")):
                continue
            path = Path(root) / name
            out = Path(args.dest) / path.relative_to(args.source)
            out = out.with_name(out.name + ".txt")
            try:
                text = listing(path)
            except (ValueError, struct.error, IndexError) as e:
                failed.append((path, e))
                continue
            out.parent.mkdir(parents=True, exist_ok=True)
            out.write_text(text, encoding="utf-8")
            listed += 1
    print(f"listed {listed} scripts into {args.dest}")
    for path, error in failed[:20]:
        print(f"  not listed: {path}: {error}")
    if len(failed) > 20:
        print(f"  ... and {len(failed) - 20} more")


if __name__ == "__main__":
    main()
