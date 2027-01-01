"""Disassemble IL2CPP methods with their calls and globals named (see docs/create_trainer.md).

    python -I scripts/trainer_making/il2cpp/disasm.py <GameAssembly.dll> <names> <method or rva> ...
    python -I scripts/trainer_making/il2cpp/disasm.py <GameAssembly.dll> <names> --xref <name or rva> ...

<names> is what the game was dumped with:
- the script.json of Il2CppDumper or live_names.py; or
- Cpp2IL's DiffableCs folder, for metadata Il2CppDumper refuses (v39, Unity 6000.3 and later). The
  method addresses come from it; type infos, string literals, MethodInfos and field references are
  read from global-metadata.dat beside the DLL and from the DLL itself. The first run reads
  thousands of files and keeps what it found in names_cache.json next to the folder.

A method is given as Class$$Method, such as "NormalModeInLevelController$$GetJudge", with its
namespace and outer classes before the name (Outer.Nested$$Method), or as a hex RVA (0x36B0E0). A
name matching several methods prints each. A method runs to the next method the dump knows: the
DLL's exception table (.pdata) splits large functions over several entries, and has none for a leaf
function. The listing comes from llvm-objdump (LLVM on PATH, or in its default install folder).

Each line that calls or references a named address gets the name: methods, their
MethodInfo, type info (Class_TypeInfo), string literals, and field references. Identical methods
share one address: such a name ends in "(+N more)" and may not be the method the source called.
Float constants an instruction reads from the DLL are shown as their value, except in a movss, where
objdump prints no address.

--xref lists the methods whose code calls or references each target: a method, a TypeInfo or
MethodInfo name, a string literal given as 'string "text"' (as the listing shows it), or a hex
RVA. It finds direct calls and RIP-relative operands, not calls through a vtable or a delegate.
"""

import bisect
import json
import os
import re
import shutil
import struct
import subprocess
import sys

IMAGE_BASE_RE = re.compile(r"0x([0-9a-fA-F]+)")


def objdump():
    found = shutil.which("llvm-objdump")
    if found:
        return found
    default = r"C:\Program Files\LLVM\bin\llvm-objdump.exe"
    if os.path.exists(default):
        return default
    sys.exit("llvm-objdump not found: install LLVM, or put it on PATH.")


def pe_info(path):
    with open(path, "rb") as f:
        data = f.read()
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    opt = pe + 24
    image_base = struct.unpack_from("<Q", data, opt + 24)[0]
    count = struct.unpack_from("<H", data, pe + 6)[0]
    first = opt + struct.unpack_from("<H", data, pe + 20)[0]
    sections = []
    for i in range(count):
        s = first + i * 40
        vsize, rva, rsize, raw = struct.unpack_from("<IIII", data, s + 8)
        sections.append((rva, max(vsize, rsize), raw))
    exc_rva, exc_size = struct.unpack_from("<II", data, opt + 112 + 3 * 8)

    def to_offset(rva):
        for s_rva, s_size, raw in sections:
            if s_rva <= rva < s_rva + s_size:
                return rva - s_rva + raw
        raise ValueError(hex(rva))

    funcs = []
    at = to_offset(exc_rva)
    for i in range(exc_size // 12):
        begin, end, _ = struct.unpack_from("<III", data, at + 12 * i)
        funcs.append((begin, end))
    funcs.sort()
    code = []
    for i in range(count):
        s = first + i * 40
        vsize, rva, rsize, raw = struct.unpack_from("<IIII", data, s + 8)
        if struct.unpack_from("<I", data, s + 36)[0] & 0x20000000:   # IMAGE_SCN_MEM_EXECUTE
            code.append((rva, data[raw:raw + min(vsize, rsize)]))
    def read_only(rva, size):
        """Bytes of a section the game cannot write to; None elsewhere."""
        for i in range(count):
            s = first + i * 40
            vsize, s_rva, rsize, raw = struct.unpack_from("<IIII", data, s + 8)
            if s_rva <= rva < s_rva + min(vsize, rsize) and not struct.unpack_from("<I", data, s + 36)[0] & 0xA0000000:
                return data[raw + rva - s_rva:raw + rva - s_rva + size]
        return None

    return image_base, funcs, code, read_only


CLASS_RE = re.compile(r"^(\t*)[^\t\[/].*?\b(?:class|struct|interface|enum) (.+?)(?: : .*)?$")
ADDRESS_RE = re.compile(r'^\t+\[Address\(RVA = "0x([0-9A-F]+)"')
METHOD_RE = re.compile(r"([^\s(]+)\(")


def cpp2il_methods(folder):
    """{rva: [Class$$Method, ...]} from Cpp2IL's DiffableCs output."""
    found = {}
    for root, _, files in os.walk(folder):
        for name in files:
            if not name.endswith(".cs"):
                continue
            with open(os.path.join(root, name), encoding="utf-8") as f:
                lines = f.read().split("\n")
            space = ""
            outer = []
            rva = None
            for line in lines:
                if line.startswith("namespace "):
                    space = line[10:].rstrip(";") + "."
                    continue
                m = ADDRESS_RE.match(line)
                if m:
                    rva = int(m.group(1), 16)
                    continue
                text = line.strip()
                if not text or text[0] in "[/{}":
                    continue
                if rva is None:
                    m = CLASS_RE.match(line)
                    if m and not text.endswith(";"):
                        outer = outer[:len(m.group(1))] + [m.group(2)]
                    continue
                m = METHOD_RE.search(text)
                if m and not text.startswith(("get {", "set {", "private get", "private set")):
                    depth = len(line) - len(line.lstrip("\t"))   # a nested class before it has ended
                    found.setdefault(rva, []).append(space + ".".join(outer[:depth]) + "$$" + m.group(1))
                rva = None
    return found


def metadata_names(dll):
    """{rva: name} for the DLL's metadata usage slots: each holds an encoded token until the game
    first runs the code around it - what kind of thing in the top 3 bits, its index below."""
    folder = os.path.dirname(os.path.abspath(dll))
    paths = [os.path.join(folder, d, "il2cpp_data", "Metadata", "global-metadata.dat")
             for d in os.listdir(folder) if d.endswith("_Data")]
    path = next((p for p in paths if os.path.exists(p)), None)
    if not path:
        print("no global-metadata.dat beside the DLL: only methods are named", file=sys.stderr)
        return {}
    with open(path, "rb") as f:
        meta = f.read()
    magic, version = struct.unpack_from("<II", meta, 0)
    if magic != 0xFAB11BAF or version != 39:
        print(f"global-metadata.dat is version {version}, not 39: only methods are named", file=sys.stderr)
        return {}

    # v39's header: (offset, size, count) per section, in this order.
    def section(i):
        return struct.unpack_from("<III", meta, 8 + 12 * i)

    literals, literal_data, strings, methods, types = (section(i) for i in (0, 1, 2, 5, 19))

    def text(index):
        at = strings[0] + index
        return meta[at:meta.index(b"\0", at)].decode("utf-8", "replace")

    def literal(i):
        begin, end = struct.unpack_from("<II", meta, literals[0] + 4 * i)
        return meta[literal_data[0] + begin:literal_data[0] + end].decode("utf-8", "replace")

    def type_name(i):
        name, space = struct.unpack_from("<II", meta, types[0] + i * (types[1] // types[2]))
        return (text(space) + "." if text(space) else "") + text(name)

    def method_name(i):
        at = methods[0] + i * (methods[1] // methods[2])
        name = struct.unpack_from("<I", meta, at)[0]
        owner = struct.unpack_from("<H" if types[2] < 0x10000 else "<I", meta, at + 4)[0]
        return type_name(owner) + "$$" + text(name)

    with open(dll, "rb") as f:
        data = f.read()
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    base = struct.unpack_from("<Q", data, pe + 48)[0]
    count = struct.unpack_from("<H", data, pe + 6)[0]
    first = pe + 24 + struct.unpack_from("<H", data, pe + 20)[0]
    sections = [struct.unpack_from("<IIII", data, first + 40 * i + 8) + (struct.unpack_from("<I", data, first + 40 * i + 36)[0],)
                for i in range(count)]

    def offset(va):
        for vsize, rva, rsize, raw, _ in sections:
            if rva <= va - base < rva + min(vsize, rsize):
                return va - base - rva + raw
        return None

    # Il2CppMetadataRegistration counts the type definitions twice, 16 bytes apart; the types and
    # the method specs come just before.
    registration = None
    for vsize, rva, rsize, raw, flags in sections:
        if flags & 0x20000000:
            continue
        for at in range(raw, raw + min(vsize, rsize) - 24, 8):
            if struct.unpack_from("<I", data, at)[0] == types[2] and struct.unpack_from("<I", data, at + 16)[0] == types[2]:
                registration = at
                break
        if registration:
            break
    if not registration:
        print("no metadata registration found: only methods are named", file=sys.stderr)
        return {}
    type_count, type_table, spec_count, spec_table = struct.unpack_from("<QQQQ", data, registration - 32)
    type_table, spec_table = offset(type_table), offset(spec_table)

    def type_ref(va_offset):
        value, bits = struct.unpack_from("<QI", data, va_offset)
        kind = bits >> 16 & 0xFF
        if kind in (0x11, 0x12) and value < types[2]:
            return type_name(value)
        if kind == 0x15:   # a generic instance: its first member is the open type
            inner = offset(struct.unpack_from("<Q", data, offset(value))[0])
            return type_ref(inner) + "<>"
        if kind in (0x0F, 0x1D):
            return type_ref(offset(value)) + ("*" if kind == 0x0F else "[]")
        return f"type kind 0x{kind:X}"

    def type_at(i):
        return type_ref(offset(struct.unpack_from("<Q", data, type_table + 8 * i)[0]))

    def name(kind, i):
        if kind in (1, 2) and i < type_count:
            return type_at(i) + ("_TypeInfo" if kind == 1 else "_Type")
        if kind == 3 and i < methods[2]:
            return "MethodInfo " + method_name(i)
        if kind == 5 and i < literals[2] - 1:
            return "string " + json.dumps(literal(i), ensure_ascii=False)[:80]
        if kind == 6 and i < spec_count:
            return "MethodInfo " + method_name(struct.unpack_from("<I", data, spec_table + 12 * i)[0])
        return None

    names = {}
    for vsize, rva, rsize, raw, flags in sections:
        if not flags & 0x80000000:   # IMAGE_SCN_MEM_WRITE: the slots are written to
            continue
        for at in range(raw, raw + min(vsize, rsize) - 7, 8):
            v = struct.unpack_from("<Q", data, at)[0]
            if v & 1 and v < 0x100000000 and v >> 29:
                try:
                    found = name(v >> 29, (v & 0x1FFFFFFF) >> 1)
                except (struct.error, TypeError, ValueError):
                    continue
                if found:
                    names[at - raw + rva] = found
    return names


def load_cpp2il(folder, dll):
    cache = os.path.join(os.path.dirname(os.path.abspath(folder.rstrip("/\\"))), "names_cache.json")
    if os.path.exists(cache) and os.path.getmtime(cache) > max(os.path.getmtime(dll), os.path.getmtime(folder)):
        with open(cache, encoding="utf-8") as f:
            found, slots = json.load(f)
    else:
        found, slots = cpp2il_methods(folder), metadata_names(dll)
        with open(cache, "w", encoding="utf-8") as f:
            json.dump([found, slots], f, ensure_ascii=False)
    names = {int(a): n for a, n in slots.items()}
    methods = {}
    for a, all_names in found.items():
        a = int(a)
        names[a] = all_names[0] + (f" (+{len(all_names) - 1} more)" if len(all_names) > 1 else "")
        for n in all_names:
            methods.setdefault(n, []).append(a)
    return names, methods


def load_names(source, dll):
    if os.path.isdir(source):
        return load_cpp2il(source, dll)
    with open(source, encoding="utf-8") as f:
        script = json.load(f)
    names = {}
    methods = {}
    for m in script.get("ScriptMethod", []):
        names[m["Address"]] = m["Name"]
        methods.setdefault(m["Name"], []).append(m["Address"])
    for m in script.get("ScriptMetadataMethod", []):
        names.setdefault(m["Address"], "MethodInfo " + m["Name"])
    for m in script.get("ScriptMetadata", []):
        names.setdefault(m["Address"], m["Name"])
    for s in script.get("ScriptString", []):
        names.setdefault(s["Address"], "string " + json.dumps(s["Value"])[:80])
    return names, methods


def extent(funcs, starts, rva):
    """From the start of the function holding rva to the next method script.json knows. The
    exception table alone is not enough: MSVC splits a large function over several entries, and a
    leaf function has none. Without a next method, the table's entry, or 0x200 bytes."""
    i = bisect.bisect_right(funcs, (rva, 1 << 40)) - 1
    begin, end = funcs[i] if i >= 0 and funcs[i][0] <= rva < funcs[i][1] else (rva, rva + 0x200)
    j = bisect.bisect_right(starts, begin)
    if j < len(starts):
        end = min(starts[j], begin + 0x20000)
    return begin, end


def xrefs(code, targets):
    """(site rva, target) for each direct call or RIP-relative operand that reaches a target.
    The operand is the last 4 bytes of the instruction, or is followed by an imm8 or imm32."""
    hits = []
    for sec_rva, data in code:
        for k in range(4):
            n = (len(data) - k) // 4
            for j, (v,) in enumerate(struct.iter_unpack("<i", data[k:k + 4 * n])):
                end = sec_rva + k + 4 * j + 4
                for extra in (0, 1, 4):
                    t = end + extra + v
                    if t in targets:
                        hits.append((end - 4, t))
    return sorted(hits)


def constant(data_at, text, target):
    """The float a scalar SSE instruction reads from the DLL's read-only data."""
    m = re.match(r"\w+(ss|sd)\b", text)
    raw = m and data_at(target, 8)
    if not raw or text.startswith("mov") and re.match(r"\S+\s+\w+ ptr", text):
        return None
    return f"{struct.unpack('<f', raw[:4])[0]:g}f" if m.group(1) == "ss" else f"{struct.unpack('<d', raw)[0]:g}"


def show(dll, image_base, funcs, starts, names, rva, title, data_at):
    begin, end = extent(funcs, starts, rva)
    out = subprocess.run([objdump(), "-d", "--no-show-raw-insn", "-M", "intel",
                          f"--start-address=0x{image_base + begin:x}", f"--stop-address=0x{image_base + end:x}", dll],
                         capture_output=True, text=True).stdout
    print(f"== {title}  RVA 0x{begin:X}-0x{end:X}")
    for line in out.splitlines():
        m = re.match(r"\s*([0-9a-f]+):\s+(.*)", line)
        if not m:
            continue
        addr = int(m.group(1), 16) - image_base
        text = m.group(2)
        notes = []
        for h in IMAGE_BASE_RE.findall(text):
            target = int(h, 16) - image_base
            if target in names:
                notes.append(names[target])
            elif (value := constant(data_at, text, target)) is not None:
                notes.append(value)
        print(f"  {addr:08X}  {text}" + (f"    ; {', '.join(notes)}" if notes else ""))


def main():
    if len(sys.argv) < 4:
        sys.exit(__doc__)
    dll, source, wanted = sys.argv[1], sys.argv[2], sys.argv[3:]
    image_base, funcs, code, data_at = pe_info(dll)
    names, methods = load_names(source, dll)
    starts = sorted({a for al in methods.values() for a in al})
    if wanted and wanted[0] == "--xref":
        by_name = {}
        for a, n in names.items():
            by_name.setdefault(n, []).append(a)
        targets = {}
        for w in wanted[1:]:
            found = [int(w, 16)] if re.fullmatch(r"0x[0-9a-fA-F]+", w) else (methods.get(w) or by_name.get(w, []))
            if not found:
                print(f"== {w}: no such name")
            for a in found:
                targets[a] = w
        for site, t in xrefs(code, targets):
            j = bisect.bisect_right(starts, site) - 1
            owner = names.get(starts[j], hex(starts[j])) if j >= 0 else "?"
            print(f"0x{site:08X}  {owner}  -> {targets[t]}")
        return
    for w in wanted:
        if re.fullmatch(r"0x[0-9a-fA-F]+", w):
            rva = int(w, 16)
            show(dll, image_base, funcs, starts, names, rva, names.get(rva, w), data_at)
            continue
        hits = methods.get(w) or [a for n, al in methods.items() if n.endswith(w) for a in al]
        if not hits:
            print(f"== {w}: no such method")
        for rva in hits:
            show(dll, image_base, funcs, starts, names, rva, w if '$$' in w else names.get(rva, w), data_at)


if __name__ == "__main__":
    main()
