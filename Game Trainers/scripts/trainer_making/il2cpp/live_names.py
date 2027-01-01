"""Dump an IL2CPP game's classes from its running process (see docs/create_trainer.md).

For a game no dumper can read from its files, because its metadata is encrypted and never whole in
memory, or its il2cpp exports are renamed. The runtime's own structures still carry every name, and
this reads them. It only reads the game's memory.

    python -I scripts/trainer_making/il2cpp/live_names.py <process name or pid> <out folder>
        [--layout 29]   the struct layout: 29 is metadata v29 (Unity 2021.3), the only one known

It writes two files into <out folder>:
- script.json, in Il2CppDumper's format, so disasm.py takes it as <names>: method addresses, and the
  type infos, MethodInfos and string literals that GameAssembly.dll's globals hold;
- dump.txt, to search: every class by assembly, with its parent, its fields (offset and type) and
  its methods (address, parameters and return type).

Run it at the game's main menu. IL2CPP builds a class, and then its methods, when the game first
uses them, so a class nothing has touched yet is missing, or is listed without its methods. The same
goes for the globals: one still unused holds no name yet. Run it again later in the game for those.

How it works. Every image (assembly) sits in one array, each with its name in plain text; mscorlib
leads to it. An Il2CppClass starts with a pointer to its image, so one pass over memory for those
pointers finds the classes, and their methods and fields hang off them.
"""

import argparse
import ctypes
import ctypes.wintypes as wt
import json
import os
import struct
import subprocess
import sys

MEM_COMMIT = 0x1000
MEM_IMAGE = 0x1000000
PAGE_GUARD = 0x100
READABLE = (0x02, 0x04, 0x08, 0x20, 0x40, 0x80)
CHUNK = 0x1000000
PAGE = 0x1000

# Struct offsets by metadata version. Il2CppImage: name, nameNoExt, then its size in the array.
# Il2CppClass: name, namespace, byval type, declaring class, parent, fields, methods, their counts.
LAYOUTS = {
    29: dict(image=0x48, name=0x10, space=0x18, type=0x20, outer=0x50, parent=0x58, fields=0x80, methods=0x98,
             method_count=0x11C, field_count=0x120, size=0x138,
             mi_name=0x18, mi_return=0x28, mi_params=0x30, mi_flags=0x4C, mi_count=0x52, mi_size=0x58,
             field_size=0x20, field_offset=0x18),
}

PRIMITIVES = {0x01: "void", 0x02: "bool", 0x03: "char", 0x04: "sbyte", 0x05: "byte", 0x06: "short", 0x07: "ushort",
              0x08: "int", 0x09: "uint", 0x0A: "long", 0x0B: "ulong", 0x0C: "float", 0x0D: "double", 0x0E: "string",
              0x18: "IntPtr", 0x19: "UIntPtr", 0x1C: "object"}


class MBI(ctypes.Structure):
    _fields_ = [("BaseAddress", ctypes.c_uint64), ("AllocationBase", ctypes.c_uint64),
                ("AllocationProtect", wt.DWORD), ("PartitionId", wt.DWORD), ("RegionSize", ctypes.c_uint64),
                ("State", wt.DWORD), ("Protect", wt.DWORD), ("Type", wt.DWORD), ("Padding", wt.DWORD)]


class ModuleInfo(ctypes.Structure):
    _fields_ = [("base", ctypes.c_uint64), ("size", wt.DWORD), ("entry", ctypes.c_uint64)]


k32 = ctypes.WinDLL("kernel32", use_last_error=True)
k32.OpenProcess.restype = wt.HANDLE
k32.ReadProcessMemory.argtypes = [wt.HANDLE, ctypes.c_uint64, ctypes.c_void_p, ctypes.c_size_t,
                                  ctypes.POINTER(ctypes.c_size_t)]
k32.VirtualQueryEx.argtypes = [wt.HANDLE, ctypes.c_uint64, ctypes.POINTER(MBI), ctypes.c_size_t]
k32.VirtualQueryEx.restype = ctypes.c_size_t
psapi = ctypes.WinDLL("psapi", use_last_error=True)
psapi.EnumProcessModulesEx.argtypes = [wt.HANDLE, ctypes.c_void_p, wt.DWORD, ctypes.POINTER(wt.DWORD), wt.DWORD]
psapi.GetModuleBaseNameW.argtypes = [wt.HANDLE, ctypes.c_uint64, ctypes.c_wchar_p, wt.DWORD]
psapi.GetModuleInformation.argtypes = [wt.HANDLE, ctypes.c_uint64, ctypes.POINTER(ModuleInfo), wt.DWORD]


def find_pid(target):
    if target.isdigit():
        return int(target)
    name = target if target.lower().endswith(".exe") else target + ".exe"
    out = subprocess.run(["tasklist", "/FI", f"IMAGENAME eq {name}", "/FO", "CSV", "/NH"],
                         capture_output=True, text=True).stdout
    for line in out.splitlines():
        parts = [p.strip('"') for p in line.split('","')]
        if len(parts) > 1 and parts[0].lower() == name.lower():
            return int(parts[1])
    sys.exit(f"{name} is not running.")


class Process:
    def __init__(self, pid):
        self.handle = k32.OpenProcess(0x0410, False, pid)   # query, read
        if not self.handle:
            sys.exit(f"Cannot open process {pid} (error {ctypes.get_last_error()}). Does it run elevated?")
        self.pages = {}
        self.strings = {}

    def raw(self, address, size):
        buffer = ctypes.create_string_buffer(size)
        got = ctypes.c_size_t()
        if k32.ReadProcessMemory(self.handle, address, buffer, size, ctypes.byref(got)) and got.value == size:
            return buffer.raw
        return None

    def page(self, number):
        """One page, out of a cache filled 16 pages at a time where it can be."""
        if number not in self.pages:
            block = number & ~15
            data = self.raw(block * PAGE, 16 * PAGE)
            if data:
                for i in range(16):
                    self.pages[block + i] = data[i * PAGE:(i + 1) * PAGE]
            else:
                self.pages[number] = self.raw(number * PAGE, PAGE)
        return self.pages[number]

    def read(self, address, size):
        if not 0x10000 <= address < 0x7FFFFFFF0000:
            return None
        first, at = divmod(address, PAGE)
        data = self.page(first)
        if data is None:
            return None
        if at + size <= PAGE:
            return data[at:at + size]
        parts = [data[at:]]
        for number in range(first + 1, (address + size - 1) // PAGE + 1):
            data = self.page(number)
            if data is None:
                return None
            parts.append(data)
        return b"".join(parts)[:size]

    def u64(self, address):
        data = self.read(address, 8)
        return struct.unpack("<Q", data)[0] if data else 0

    def u32(self, address):
        data = self.read(address, 4)
        return struct.unpack("<I", data)[0] if data else 0

    def text(self, address):
        """The C string there, or None when it is not a name."""
        if address not in self.strings:
            found = None
            data = self.read(address, 256) or self.read(address, PAGE - address % PAGE)
            end = data.find(b"\0") if data else -1
            if end >= 0:
                try:
                    found = data[:end].decode("utf-8")
                    if not found.isprintable():
                        found = None
                except UnicodeDecodeError:
                    pass
            self.strings[address] = found
        return self.strings[address]

    def regions(self):
        address, info = 0x10000, MBI()
        while address < 0x7FFFFFFF0000 and k32.VirtualQueryEx(self.handle, address, ctypes.byref(info),
                                                              ctypes.sizeof(info)):
            if info.State == MEM_COMMIT and info.Type != MEM_IMAGE and not info.Protect & PAGE_GUARD \
                    and info.Protect & 0xFF in READABLE:
                yield info.BaseAddress, info.RegionSize
            address = info.BaseAddress + info.RegionSize

    def chunks(self):
        for base, size in self.regions():
            for at in range(0, size, CHUNK):
                data = self.raw(base + at, min(CHUNK, size - at))
                if data:
                    yield base + at, data

    def find(self, needles, align):
        """Addresses holding any of the needles, in one pass."""
        found = []
        for base, data in self.chunks():
            for needle in needles:
                i = data.find(needle)
                while i >= 0:
                    if (base + i) % align == 0:
                        found.append(base + i)
                    i = data.find(needle, i + 1)
        return found

    def module(self, wanted):
        modules, needed = (ctypes.c_uint64 * 1024)(), wt.DWORD()
        psapi.EnumProcessModulesEx(self.handle, modules, ctypes.sizeof(modules), ctypes.byref(needed), 3)
        for handle in modules[:needed.value // 8]:
            name = ctypes.create_unicode_buffer(260)
            psapi.GetModuleBaseNameW(self.handle, handle, name, 260)
            if name.value.lower() == wanted.lower():
                info = ModuleInfo()
                psapi.GetModuleInformation(self.handle, handle, ctypes.byref(info), ctypes.sizeof(info))
                return info.base, info.size
        sys.exit(f"{wanted} is not loaded: not an IL2CPP game, or still starting.")


def find_images(game, layout):
    """{Il2CppImage address: assembly name}, from the array mscorlib's image is in."""
    def name_at(address):
        name, short = game.text(game.u64(address)), game.text(game.u64(address + 8))
        return name if name and short and name in (short, short + ".dll") else None

    names = game.find([b"mscorlib.dll\0"], 1)
    for anchor in game.find([struct.pack("<Q", a) for a in names], 8):
        if name_at(anchor) != "mscorlib.dll":
            continue
        images = {}
        for step in (1, -1):
            at = anchor if step == 1 else anchor - layout["image"]
            while name_at(at):
                images[at] = name_at(at)
                at += step * layout["image"]
        if len(images) > 1:
            return images
    sys.exit("No image array found: a different struct layout, or the names are not in plain text.")


def find_classes(game, images, layout):
    """[(class address, assembly)]: every pointer to an image that a class's name follows."""
    # The images lie together, so their addresses share the high bytes: one search finds them all.
    low, high = struct.pack("<Q", min(images)), struct.pack("<Q", max(images))
    keep = next(i for i in range(8) if low[i:] == high[i:])
    classes = []
    for base, data in game.chunks():
        i = data.find(low[keep:])
        while i >= 0:
            at = i - keep
            if at >= 0 and (base + at) % 8 == 0:
                image = struct.unpack_from("<Q", data, at)[0]
                if image in images:
                    name = game.text(game.u64(base + at + layout["name"]))
                    if name and game.text(game.u64(base + at + layout["space"])) is not None:
                        classes.append((base + at, images[image]))
            i = data.find(low[keep:], i + 1)
    return classes


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("process")
    parser.add_argument("out")
    parser.add_argument("--layout", type=int, default=29, choices=sorted(LAYOUTS))
    args = parser.parse_args()
    layout = LAYOUTS[args.layout]

    game = Process(find_pid(args.process))
    base, size = game.module("GameAssembly.dll")
    images = find_images(game, layout)
    found = find_classes(game, images, layout)

    names, by_type = {}, {}
    for klass, _ in found:
        space, name = game.text(game.u64(klass + layout["space"])), game.text(game.u64(klass + layout["name"]))
        outer = game.u64(klass + layout["outer"])
        depth = 0
        while not space and game.read(outer, 0x20) and depth < 8 and game.text(game.u64(outer + layout["name"])):
            name = game.text(game.u64(outer + layout["name"])) + "." + name
            space = game.text(game.u64(outer + layout["space"]))
            outer = game.u64(outer + layout["outer"])
            depth += 1
        names[klass] = (space + "." if space else "") + name
        data, bits = game.u64(klass + layout["type"]), game.u32(klass + layout["type"] + 8)
        if bits >> 16 & 0xFF in (0x11, 0x12):
            by_type.setdefault(data, names[klass])

    def type_name(address, depth=0):
        data, bits = game.u64(address), game.u32(address + 8)
        kind = bits >> 16 & 0xFF
        if kind in PRIMITIVES:
            return PRIMITIVES[kind]
        if kind in (0x11, 0x12):
            return by_type.get(data, "?")
        if kind in (0x0F, 0x1D) and depth < 4:
            return type_name(data, depth + 1) + ("*" if kind == 0x0F else "[]")
        if kind == 0x15 and depth < 4:   # a generic instance: the open type, then its arguments
            args_at = game.u64(data + 8)
            count = game.u32(args_at) if args_at else 0
            inner = [type_name(game.u64(game.u64(args_at + 8) + 8 * i), depth + 1) for i in range(min(count, 8))]
            return type_name(game.u64(data), depth + 1).split("`")[0] + "<" + ", ".join(inner) + ">"
        return {0x13: "T", 0x1E: "T"}.get(kind, f"type 0x{kind:X}")

    methods, infos, listing = {}, {}, {}
    for klass, assembly in found:
        header = game.read(klass, layout["size"])
        if not header:
            continue
        parent, fields, table = (struct.unpack_from("<Q", header, layout[k])[0] for k in ("parent", "fields", "methods"))
        method_count, field_count = (struct.unpack_from("<H", header, layout[k])[0] for k in ("method_count", "field_count"))
        lines = [f"{names[klass]}" + (f" : {names[parent]}" if parent in names else "")
                 + ("" if table or not method_count else f"   ({method_count} methods, not built yet)")]
        for i in range(field_count if fields else 0):
            at = fields + i * layout["field_size"]
            kind = game.u64(at + 8)
            name = game.text(game.u64(at))
            if name is None or not kind:
                break
            static = "static " if game.u32(kind + 8) & 0x10 else ""
            lines.append(f"    0x{game.u32(at + layout['field_offset']):X} {static}{type_name(kind)} {name}")
        for i in range(method_count if table else 0):
            info = game.u64(table + 8 * i)
            raw = game.read(info, layout["mi_size"])
            name = raw and game.text(struct.unpack_from("<Q", raw, layout["mi_name"])[0])
            if not name:
                continue
            code = struct.unpack_from("<Q", raw)[0]
            rva = code - base if base <= code < base + size else 0
            params = struct.unpack_from("<Q", raw, layout["mi_params"])[0]
            taken = ", ".join(type_name(game.u64(params + 8 * j)) for j in range(raw[layout["mi_count"]]))
            static = "static " if struct.unpack_from("<H", raw, layout["mi_flags"])[0] & 0x10 else ""
            returned = type_name(struct.unpack_from("<Q", raw, layout["mi_return"])[0])
            lines.append(f"    [0x{rva:X}] {static}{returned} {name}({taken})")
            infos[info] = f"{names[klass]}$${name}"
            if rva and f"{names[klass]}$${name}" not in methods.setdefault(rva, []):
                methods[rva].append(f"{names[klass]}$${name}")
        listing.setdefault(assembly, []).append("\n".join(lines))

    # GameAssembly.dll's writable globals: each holds a class, a MethodInfo or a string once used.
    string_class = next((k for k, n in names.items() if n == "System.String"), None)
    header = game.read(base, 0x1000)
    pe = struct.unpack_from("<I", header, 0x3C)[0]
    first = pe + 24 + struct.unpack_from("<H", header, pe + 20)[0]
    types, method_infos, strings = [], [], []
    for i in range(struct.unpack_from("<H", header, pe + 6)[0]):
        vsize, rva = struct.unpack_from("<II", header, first + 40 * i + 8)
        if not struct.unpack_from("<I", header, first + 40 * i + 36)[0] & 0x80000000:
            continue
        for at in range(rva, rva + vsize, PAGE):
            data = game.read(base + at, PAGE) or b""
            for j, (value,) in enumerate(struct.iter_unpack("<Q", data)):
                slot = at + 8 * j
                if value in names:
                    types.append({"Address": slot, "Name": names[value] + "_TypeInfo"})
                elif value in infos:
                    method_infos.append({"Address": slot, "Name": infos[value]})
                elif string_class and value > 0x10000 and value % 8 == 0 and game.u64(value) == string_class:
                    length = game.u32(value + 0x10)
                    text = game.read(value + 0x14, 2 * length) if length < 4096 else None
                    if text is not None:
                        strings.append({"Address": slot, "Value": text.decode("utf-16-le", "replace")})

    os.makedirs(args.out, exist_ok=True)
    script = {
        # Identical methods share one address; every name is kept, so each can be asked for.
        "ScriptMethod": [{"Address": rva, "Name": name} for rva, all_names in sorted(methods.items())
                         for name in reversed(all_names)],
        "ScriptMetadata": types, "ScriptMetadataMethod": method_infos, "ScriptString": strings,
    }
    with open(os.path.join(args.out, "script.json"), "w", encoding="utf-8") as f:
        json.dump(script, f, ensure_ascii=False, indent=1)
    with open(os.path.join(args.out, "dump.txt"), "w", encoding="utf-8") as f:
        for assembly in sorted(listing):
            f.write(f"===== {assembly}\n" + "\n\n".join(sorted(listing[assembly])) + "\n\n")
    print(f"{len(images)} assemblies, {len(found)} classes, {len(methods)} method addresses, {len(types)} type infos, "
          f"{len(method_infos)} MethodInfos, {len(strings)} strings -> {args.out}")


if __name__ == "__main__":
    main()
