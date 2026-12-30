"""Run GDScript in a running Godot 4 game and print what it returns: to read the game's state, press its
buttons, or try a cheat before it goes into Godot.gd (see docs/create_trainer.md, "The payload").

    python -I scripts/trainer_making/godot/run_gd.py <process name or pid> -e "<expression>"
    python -I scripts/trainer_making/godot/run_gd.py <process name or pid> <file.gd>

-e prints the value of one expression. A file holds functions and variables, without "extends", and
run() is called: what it returns is printed. It may have a _process(); the script stays in the game,
as a child of the scene tree's root that also runs while the game is paused, until the next run_gd.py
replaces it. The game's autoloads and classes are there by name, get_tree() is the scene tree, and
get_node_or_null("/root/GCM") is the node of a trainer that is attached. The script's own is GCMProbe.

    -e "GameManager.health"
    -e "get_tree().current_scene.scene_file_path"

A GDScript error in an exported game goes to the game's log, by default
%APPDATA%/Godot/app_userdata/<game>/logs, and not to the caller. A call on null crashes: in run() the
bridge catches that and says so, but in a _process() it takes the game down, so check for null there.
In Git Bash put a script that names a "/root/..." path in a file, or the shell rewrites the path.

It uses the bridge a Godot trainer carries, build/staged/x64/GodotBridge.dll, so build one first. The
copy it loads is its own, so a trainer can be attached at the same time.
"""

import argparse
import ctypes
import ctypes.wintypes as wt
import hashlib
import os
import shutil
import struct
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(os.path.dirname(HERE)))
sys.path.insert(0, os.path.join(os.path.dirname(HERE), "ue"))
import inject  # noqa: E402

REPLY_CAPACITY = 64 * 1024  # PayloadChannel::kReplyCapacity
TIMEOUT_MS = 10000
SNAP_MODULES = 0x8 | 0x10
DONT_RESOLVE = 0x1

k32 = inject.k32
k32.CreateToolhelp32Snapshot.restype = wt.HANDLE
k32.CreateToolhelp32Snapshot.argtypes = [wt.DWORD, wt.DWORD]
k32.LoadLibraryExW.restype = ctypes.c_void_p
k32.LoadLibraryExW.argtypes = [wt.LPCWSTR, wt.HANDLE, wt.DWORD]
k32.ReadProcessMemory.argtypes = [wt.HANDLE, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t, ctypes.c_void_p]


class ModuleEntry(ctypes.Structure):
    _fields_ = [("dwSize", wt.DWORD), ("th32ModuleID", wt.DWORD), ("th32ProcessID", wt.DWORD),
                ("GlblcntUsage", wt.DWORD), ("ProccntUsage", wt.DWORD), ("modBaseAddr", ctypes.c_void_p),
                ("modBaseSize", wt.DWORD), ("hModule", ctypes.c_void_p), ("szModule", wt.WCHAR * 256),
                ("szExePath", wt.WCHAR * 260)]


k32.Module32FirstW.argtypes = k32.Module32NextW.argtypes = [wt.HANDLE, ctypes.POINTER(ModuleEntry)]


def module_base(pid, path):
    """Where the game has the DLL loaded, matched on its folder and name; None when it does not."""
    tail = os.sep.join(path.split(os.sep)[-2:]).lower()
    snapshot = k32.CreateToolhelp32Snapshot(SNAP_MODULES, pid)
    if snapshot == wt.HANDLE(-1).value:
        inject.fail("cannot list the game's modules")
    try:
        entry = ModuleEntry(dwSize=ctypes.sizeof(ModuleEntry))
        more = k32.Module32FirstW(snapshot, ctypes.byref(entry))
        while more:
            if entry.szExePath.lower().endswith(tail):
                return entry.modBaseAddr
            more = k32.Module32NextW(snapshot, ctypes.byref(entry))
    finally:
        k32.CloseHandle(snapshot)
    return None


def probe_dll(bridge):
    """A copy of the bridge under a name of its own, one for each build of it."""
    with open(bridge, "rb") as f:
        digest = hashlib.sha256(f.read()).hexdigest()[:12]
    folder = os.path.join(tempfile.gettempdir(), f"GCMProbe-{digest}")
    path = os.path.join(folder, "GodotProbe.dll")
    if not os.path.exists(path):
        os.makedirs(folder, exist_ok=True)
        shutil.copyfile(bridge, path)
    return path


def arguments(*strings):
    """GodotCall::Write, for strings only."""
    block = struct.pack("<I", len(strings))
    for text in strings:
        data = text.encode("utf-8")
        block += struct.pack("<II", 3, len(data)) + data
    return block


class Probe:
    def __init__(self, pid, bridge):
        path = probe_dll(bridge)
        if module_base(pid, path) is None:
            inject.load(pid, path)
        self.base = module_base(pid, path)
        if self.base is None:
            sys.exit("the game did not keep the probe loaded")
        self.local = k32.LoadLibraryExW(path, None, DONT_RESOLVE)
        self.process = k32.OpenProcess(inject.PROCESS_ACCESS, False, pid)
        if not self.local or not self.process:
            inject.fail("cannot reach the probe")

    def call(self, export, *strings):
        start = self.base + k32.GetProcAddress(self.local, export.encode()) - self.local
        block = bytes(8 + REPLY_CAPACITY) + arguments(*strings)
        remote = k32.VirtualAllocEx(self.process, None, len(block), inject.MEM_COMMIT_RESERVE, inject.PAGE_READWRITE)
        if not remote or not k32.WriteProcessMemory(self.process, remote, block, len(block), None):
            inject.fail("cannot pass the call to the game")
        thread = k32.CreateRemoteThread(self.process, None, 0, start, remote, 0, None)
        if not thread:
            inject.fail("cannot start a thread in the game")
        if k32.WaitForSingleObject(thread, TIMEOUT_MS) != inject.WAIT_OBJECT_0:
            sys.exit(f"{export} did not return within {TIMEOUT_MS // 1000} seconds")
        k32.CloseHandle(thread)
        reply = ctypes.create_string_buffer(REPLY_CAPACITY)
        if not k32.ReadProcessMemory(self.process, remote + 8, reply, REPLY_CAPACITY, None):
            inject.fail("cannot read the answer")
        k32.VirtualFreeEx(self.process, remote, 0, inject.MEM_RELEASE)
        return reply.value.decode("utf-8", "replace")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("process")
    parser.add_argument("file", nargs="?", help="a .gd file with run()")
    parser.add_argument("-e", "--expression")
    parser.add_argument("--bridge", default=os.path.join(ROOT, "build", "staged", "x64", "GodotBridge.dll"))
    args = parser.parse_args()
    if bool(args.file) == bool(args.expression):
        parser.error("pass a file or -e, one of the two")
    if not os.path.isfile(args.bridge):
        sys.exit(f"{args.bridge} is not there: build a Godot trainer first")
    sys.stdout.reconfigure(encoding="utf-8")

    if args.file:
        with open(args.file, encoding="utf-8-sig") as f:
            body = f.read()
    else:
        body = f"func run():\n\treturn {args.expression}\n"
    with open(os.path.join(ROOT, "common", "include", "GodotPayload.gd"), encoding="utf-8") as f:
        shared = f.read()
    source = f"extends Node\n{body}\n\nfunc gcm_run() -> String:\n\tname = \"GCMProbe\"\n\treturn \"OK:\" + str(run())\n\n{shared}"

    probe = Probe(inject.find_pid(args.process), args.bridge)
    answer = probe.call("LoadCheats", source.replace("\r", ""))
    if answer == "OK":
        answer = probe.call("CallCheat", "gcm_run")
    if not answer.startswith("OK:"):
        sys.exit(answer if answer != "OK" else "the game is not running frames; the script runs once it does")
    print(answer[3:])


if __name__ == "__main__":
    main()
