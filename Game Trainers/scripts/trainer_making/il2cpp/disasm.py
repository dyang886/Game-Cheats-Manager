"""Disassemble IL2CPP methods with their calls and globals named (see docs/create_trainer.md).

    python -I scripts/trainer_making/il2cpp/disasm.py <GameAssembly.dll> <script.json> <method or rva> ...
    python -I scripts/trainer_making/il2cpp/disasm.py <GameAssembly.dll> <script.json> --xref <name or rva> ...

A method is given as Il2CppDumper names it in script.json, such as
"NormalModeInLevelController$$GetJudge", or as a hex RVA (0x36B0E0). A name matching several
methods prints each. A method runs to the next method script.json knows: the DLL's exception table
(.pdata) splits large functions over several entries, and has none for a leaf function. The listing comes from
llvm-objdump (LLVM on PATH, or in its default install folder).

Each line that calls or references an address Il2CppDumper named gets the name: methods, their
MethodInfo, type info (Class_TypeInfo), string literals, and field references.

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
    return image_base, funcs, code


def load_names(script_json):
    with open(script_json, encoding="utf-8") as f:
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


def show(dll, image_base, funcs, starts, names, rva, title):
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
        print(f"  {addr:08X}  {text}" + (f"    ; {', '.join(notes)}" if notes else ""))


def main():
    if len(sys.argv) < 4:
        sys.exit(__doc__)
    dll, script_json, wanted = sys.argv[1], sys.argv[2], sys.argv[3:]
    image_base, funcs, code = pe_info(dll)
    names, methods = load_names(script_json)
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
            show(dll, image_base, funcs, starts, names, rva, names.get(rva, w))
            continue
        hits = methods.get(w) or [a for n, al in methods.items() if n.endswith(w) for a in al]
        if not hits:
            print(f"== {w}: no such method")
        for rva in hits:
            show(dll, image_base, funcs, starts, names, rva, names.get(rva, w))


if __name__ == "__main__":
    main()
