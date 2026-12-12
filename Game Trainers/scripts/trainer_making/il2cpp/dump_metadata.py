"""Copy an IL2CPP game's decrypted global-metadata out of the running game (see docs/create_trainer.md).

For a game whose global-metadata.dat is encrypted on disk: its header does not start with the
sanity value AF 1B B1 FA. The game has to decrypt it to run, so the running game holds it in the
clear. This reads the game's memory only, and writes a standard global-metadata.dat that
Il2CppDumper and Cpp2IL accept.

    python -I scripts/trainer_making/il2cpp/dump_metadata.py <process name or pid> <out file>

How it finds the metadata. IL2CPP keeps two globals in GameAssembly.dll: s_GlobalMetadata, the
start of the blob every section offset counts from, and s_GlobalMetadataHeader, its header. In a
plain game they are the same address. A protected game may decrypt the header on its own, and
leave a header of its own, shorter and shuffled, at the start of the blob, with the first section
inside the space a standard header takes. So the script:

1. finds the decrypted header in memory: the sanity value, then a version from 16 to 64;
2. finds the global in GameAssembly.dll's data that points at it, and takes its neighbour that
   points at readable memory as the blob; a neighbour that points at the header itself, or none,
   means the header is the start of the blob;
3. reads the header's (offset, size) pairs up to the first that does not fit in the blob;
4. writes the header, with every offset moved so that the sections start right after it, then the
   sections, from the lowest offset to the highest end.

It checks the result before writing: image 0's name must be a .dll name in the string section.
Tried on Rizline (Unity 2022.3, metadata v31), whose blob carries a 124-byte header of its own.
"""

import ctypes
import ctypes.wintypes as wt
import struct
import subprocess
import sys

PROCESS_QUERY_INFORMATION = 0x0400
PROCESS_VM_READ = 0x0010
MEM_COMMIT = 0x1000
PAGE_NOACCESS = 0x01
PAGE_GUARD = 0x100
SANITY = struct.pack("<I", 0xFAB11BAF)
CHUNK = 0x4000000

# Pair indices in the header (v24.2 to v31), used only to check the result.
PAIR_STRING = 2
PAIR_IMAGES = 20
# Pairs in the header by metadata version, where known. Other versions read pairs up to the first
# that does not fit, or that would run into the sections when the header sits with them.
PAIR_COUNT = {29: 31, 31: 31}


class MBI(ctypes.Structure):
    _fields_ = [("BaseAddress", ctypes.c_void_p), ("AllocationBase", ctypes.c_void_p),
                ("AllocationProtect", wt.DWORD), ("PartitionId", wt.WORD),
                ("RegionSize", ctypes.c_size_t), ("State", wt.DWORD),
                ("Protect", wt.DWORD), ("Type", wt.DWORD)]


k32 = ctypes.WinDLL("kernel32", use_last_error=True)
k32.OpenProcess.restype = wt.HANDLE
k32.VirtualQueryEx.argtypes = [wt.HANDLE, ctypes.c_void_p, ctypes.POINTER(MBI), ctypes.c_size_t]
k32.VirtualQueryEx.restype = ctypes.c_size_t
k32.ReadProcessMemory.argtypes = [wt.HANDLE, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t,
                                  ctypes.POINTER(ctypes.c_size_t)]
psapi = ctypes.WinDLL("psapi")
psapi.EnumProcessModulesEx.argtypes = [wt.HANDLE, ctypes.c_void_p, wt.DWORD, ctypes.POINTER(wt.DWORD), wt.DWORD]
psapi.GetModuleBaseNameW.argtypes = [wt.HANDLE, ctypes.c_void_p, wt.LPWSTR, wt.DWORD]


def pid_of(name):
    if name.isdigit():
        return int(name)
    name = name[:-4] if name.lower().endswith(".exe") else name
    out = subprocess.check_output(["tasklist", "/FI", f"IMAGENAME eq {name}.exe", "/FO", "CSV", "/NH"], text=True)
    for line in out.splitlines():
        parts = [p.strip('"') for p in line.split('","')]
        if len(parts) > 1 and parts[1].isdigit():
            return int(parts[1])
    sys.exit(f"No process named {name}.exe is running.")


def read(h, addr, size):
    buf = ctypes.create_string_buffer(size)
    got = ctypes.c_size_t()
    if not k32.ReadProcessMemory(h, ctypes.c_void_p(addr), buf, size, ctypes.byref(got)):
        return None
    return buf.raw[:got.value]


def region_of(h, addr):
    mbi = MBI()
    if not k32.VirtualQueryEx(h, ctypes.c_void_p(addr), ctypes.byref(mbi), ctypes.sizeof(mbi)):
        return None
    if mbi.State != MEM_COMMIT or mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD):
        return None
    return mbi.BaseAddress or 0, mbi.RegionSize


def regions(h):
    addr = 0
    mbi = MBI()
    while k32.VirtualQueryEx(h, ctypes.c_void_p(addr), ctypes.byref(mbi), ctypes.sizeof(mbi)):
        base = mbi.BaseAddress or 0
        if mbi.State == MEM_COMMIT and not (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)):
            yield base, mbi.RegionSize
        addr = base + mbi.RegionSize
        if addr >= 0x7FFFFFFFFFFF:
            break


def readable_from(h, addr):
    """How many bytes from addr can be read, across adjacent committed regions."""
    total = 0
    while True:
        r = region_of(h, addr + total)
        if not r:
            return total
        total = r[0] + r[1] - addr


def module(h, wanted):
    mods = (ctypes.c_void_p * 2048)()
    need = wt.DWORD()
    psapi.EnumProcessModulesEx(h, mods, ctypes.sizeof(mods), ctypes.byref(need), 3)
    name = ctypes.create_unicode_buffer(260)
    for m in mods[:need.value // ctypes.sizeof(ctypes.c_void_p)]:
        psapi.GetModuleBaseNameW(h, m, name, 260)
        if name.value.lower() == wanted:
            return m
    return None


def sections(h, image):
    """(name, rva, virtual size) of each section of a loaded module."""
    head = read(h, image, 0x1000)
    pe = struct.unpack_from("<I", head, 0x3C)[0]
    count = struct.unpack_from("<H", head, pe + 6)[0]
    first = pe + 24 + struct.unpack_from("<H", head, pe + 20)[0]
    for i in range(count):
        s = first + i * 40
        vsize, rva = struct.unpack_from("<II", head, s + 8)
        yield head[s:s + 8].rstrip(b"\0").decode(errors="replace"), rva, vsize


def find_headers(h):
    found = []
    for base, size in regions(h):
        for at in range(0, size, CHUNK):
            data = read(h, base + at, min(CHUNK, size - at))
            if not data:
                continue
            i = data.find(SANITY)
            while i >= 0:
                if i + 8 <= len(data) and 16 <= struct.unpack_from("<i", data, i + 4)[0] <= 64:
                    found.append(base + at + i)
                i = data.find(SANITY, i + 1)
    return found


def find_blob(h, header):
    """The address IL2CPP counts section offsets from, beside its pointer to header."""
    ga = module(h, "gameassembly.dll")
    if not ga:
        return None
    for name, rva, vsize in sections(h, ga):
        if name != ".data":
            continue
        data = read(h, ga + rva, vsize) or b""
        for i in range(0, len(data) - 7, 8):
            if struct.unpack_from("<Q", data, i)[0] != header:
                continue
            for j in (i - 8, i + 8):
                if 0 <= j <= len(data) - 8:
                    other = struct.unpack_from("<Q", data, j)[0]
                    if other != header and region_of(h, other):
                        return other
            return header
    return None


def pairs_of(header, available, version, with_blob):
    pairs = []
    count = PAIR_COUNT.get(version, (len(header) - 8) // 8)
    for i in range(8, 8 + 8 * count, 8):
        if with_blob and pairs and i >= min(o for o, s in pairs if s):
            break
        off, size = struct.unpack_from("<ii", header, i)
        if off < 0 or size < 0 or off + size > available:
            if version in PAIR_COUNT:
                return []
            break
        pairs.append((off, size))
    return pairs


def check(blob, pairs):
    if len(pairs) <= PAIR_IMAGES:
        return "the header has too few sections"
    s_off = pairs[PAIR_STRING][0]
    i_off = pairs[PAIR_IMAGES][0]
    name_index = struct.unpack_from("<i", blob, i_off)[0]
    start = s_off + name_index
    name = blob[start:blob.find(b"\0", start)]
    if not name.endswith(b".dll"):
        return f"image 0's name is {name[:40]!r}, not a .dll name"
    return None


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    pid = pid_of(sys.argv[1])
    out = sys.argv[2]
    h = k32.OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, False, pid)
    if not h:
        sys.exit(f"Could not open the process: error {ctypes.get_last_error()}")

    headers = find_headers(h)
    if not headers:
        sys.exit("No decrypted header in memory. The game may decrypt its metadata piece by piece; "
                 "list its classes through the IL2CPP API from a payload instead.")
    for header_at in headers:
        version = struct.unpack_from("<i", read(h, header_at, 8), 4)[0]
        blob_at = find_blob(h, header_at)
        if blob_at is None:
            print(f"0x{header_at:X}: version {version}, no GameAssembly global points at it; skipped")
            continue
        available = readable_from(h, blob_at)
        header = read(h, header_at, 0x200) or b""
        pairs = pairs_of(header, available, version, blob_at == header_at)
        if not pairs:
            print(f"0x{header_at:X}: no sections fit; skipped")
            continue
        header_size = 8 + 8 * len(pairs)
        low = min(o for o, s in pairs if s)
        high = max(o + s for o, s in pairs)
        blob = read(h, blob_at, high)
        if not blob or len(blob) != high:
            print(f"0x{header_at:X}: could not read {high} bytes at 0x{blob_at:X}; skipped")
            continue
        problem = check(blob, pairs)
        if problem:
            print(f"0x{header_at:X}: {problem}; skipped")
            continue
        shift = header_size - low
        new_header = header[:8] + b"".join(struct.pack("<ii", o + shift, s) for o, s in pairs)
        with open(out, "wb") as f:
            f.write(new_header + blob[low:high])
        where = "with its blob" if blob_at == header_at else f"apart from its blob at 0x{blob_at:X}"
        print(f"Header at 0x{header_at:X}, {where}: version {version}, {len(pairs)} sections, "
              f"sections from offset {low}.")
        print(f"Wrote {out}: {header_size + high - low} bytes.")
        return
    sys.exit("No usable metadata found.")


if __name__ == "__main__":
    main()
