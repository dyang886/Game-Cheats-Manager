"""Lists and extracts Unigine 1 archives (see docs/native_trainer_discovery.md, "UnigineScript").

A Unigine game keeps its files, the UnigineScript source of its game logic among them, in .ung
archives in its data folder. This reads the "ar03" kind, whose names and contents are scrambled and
zlib-compressed:

    python -I scripts/trainer_making/unigine/ung.py list <archive.ung> [regex]
    python -I scripts/trainer_making/unigine/ung.py extract <archive.ung> <out dir> [regex]

regex picks the files whose path it matches anywhere. The scripts of a game are its .h and .cpp
files: '\\.(h|cpp)$'. Extracting is one-way: there is nothing here to write an archive back, and a
trainer has no use for one.

A game can set a password for its archives. The engine then has it too, as an argument of the call
that opens them; give it with --password. "wrong password?" is what a missing one looks like.
"""

import argparse
import re
import sys
import zlib
from pathlib import Path

MAGIC = b"ar03"
SEED = 2705120222
MULTIPLIER = 440706
MODULUS = 2147483563
WORD = 0xFFFFFFFF


def rol(byte, count):
    return ((byte << count) | (byte >> (8 - count))) & 255


def ror(byte, count):
    return ((byte >> count) | (byte << (8 - count))) & 255


class Archive:
    """One archive. Everything in it is scrambled with one pseudo-random sequence that runs on from
    entry to entry, so the entries have to be walked in order; reading one can start at its own."""

    def __init__(self, path, password=b""):
        self.data = path.read_bytes()
        if self.data[:4] != MAGIC:
            raise ValueError(f"not an {MAGIC.decode()} archive: it starts with {self.data[:4]!r}")
        self.password = password
        self.pos = 4
        self.state = SEED
        self.entries = []   # (name, size, the sequence's state and the position where it starts)
        while len(self.data) - self.pos > 4:
            name = self.read_name()
            size = self.read_int()
            state, start = self.state, self.pos
            packed, again = self.read_int(), self.read_int()
            if packed != again:
                raise ValueError(f"unreadable from byte {start:#x} on (wrong password?)")
            self.entries.append((name, size, state, start))
            self.state = state
            self.pos = start + 12 + packed

    def step(self):
        self.state = (self.state * MULTIPLIER & WORD) % MODULUS

    def step_password(self):
        self.step()
        if self.password:
            char = self.password[(self.state >> 13) % len(self.password)]
            char -= 256 * (char > 127)
            self.state = (self.state + 8 * (char + (len(self.password) << 8))) & WORD

    def read_int(self):
        b3, b2, b0, b1 = self.data[self.pos:self.pos + 4]
        self.pos += 4
        b1 = ror(b1, self.state & 7); self.step_password()
        b3 = rol(b3, self.state & 7); self.step_password()
        b2 = ror(b2, self.state & 7); self.step_password()
        b0 = rol(b0, self.state & 7); self.step_password()
        b3 ^= self.state & 255; self.step_password()
        b0 ^= self.state & 255; self.step_password()
        b2 ^= self.state & 255; self.step_password()
        b1 ^= self.state & 255; self.step_password()
        return b0 | b1 << 8 | b2 << 16 | b3 << 24

    def read_name(self):
        self.read_int()
        previous, name = 0, bytearray()
        for index in range(1024):
            byte = self.data[self.pos]
            self.pos += 1
            count = (previous + self.state) & 7
            byte = rol(byte, count) if (index + previous) & 1 else ror(byte, count)
            self.step()
            byte ^= (self.state + previous) & 255
            self.step()
            previous = byte
            if not byte:
                return name.decode("latin1")
            name.append(byte)
        raise ValueError(f"no file name ends near {self.pos:#x} (wrong password?)")

    def read(self, entry):
        name, size, self.state, self.pos = entry
        packed = self.read_int()
        self.read_int()
        self.read_int()
        data, start, state = self.data, self.pos, self.state
        previous, out = 0, bytearray(packed)
        for index in range(packed):
            byte = data[start + index]
            if (previous ^ index) & 1:
                byte = rol(byte, (state + previous) & 7)
            else:
                byte = ror(byte, (state - previous) & 7)
            state = (state * MULTIPLIER & WORD) % MODULUS
            byte ^= (state - previous) & 255
            state = (state * MULTIPLIER & WORD) % MODULUS
            out[index] = previous = byte
        content = zlib.decompress(bytes(out))
        if len(content) != size:
            raise ValueError(f"{name}: {len(content)} bytes, the archive says {size}")
        return content


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    commands = parser.add_subparsers(dest="command", required=True)
    for name in ("list", "extract"):
        command = commands.add_parser(name)
        command.add_argument("archive", type=Path)
        if name == "extract":
            command.add_argument("out", type=Path)
        command.add_argument("regex", nargs="?", default="")
        command.add_argument("--password", default="")
    args = parser.parse_args()

    try:
        archive = Archive(args.archive, args.password.encode())
        chosen = [e for e in archive.entries if re.search(args.regex, e[0])]
        if args.command == "list":
            for name, size, _, _ in chosen:
                print(f"{size:>10}  {name}")
            return 0

        root = args.out.resolve()
        for entry in chosen:
            path = (root / entry[0].replace(":", "_")).resolve()
            if not path.is_relative_to(root):   # a name with .. in it
                print(f"skipped, outside {root}: {entry[0]}", file=sys.stderr)
                continue
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(archive.read(entry))
        print(f"{len(chosen)} of {len(archive.entries)} files -> {root}")
    except (OSError, ValueError, IndexError, zlib.error) as error:
        print(f"{args.archive.name}: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
