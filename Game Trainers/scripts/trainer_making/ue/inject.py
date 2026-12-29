"""Load a DLL into a running game: Dumper-7, or a throwaway probe (see docs/create_trainer.md, Step 2).

    python -I scripts/trainer_making/ue/inject.py <process name or pid> <dll> [--wait <folder>]

The DLL is loaded the ordinary way, by LoadLibraryW on a thread of the game's own, so its DllMain
runs in the game. --wait then watches a folder the DLL writes to, such as Dumper-7's GCM_Dump, and
returns once nothing in it has changed for a few seconds.

A 64-bit Python loads a 64-bit DLL into a 64-bit game only; it refuses anything else. The game's
own rights must be no higher than yours: a game running as administrator needs an elevated shell.
"""

import argparse
import ctypes
import ctypes.wintypes as wt
import os
import struct
import subprocess
import sys
import time

PROCESS_ACCESS = 0x0002 | 0x0008 | 0x0010 | 0x0020 | 0x0400  # create thread, VM operation/read/write, query
MEM_COMMIT_RESERVE = 0x3000
MEM_RELEASE = 0x8000
PAGE_READWRITE = 0x04
WAIT_OBJECT_0 = 0
QUIET_SECONDS = 4

k32 = ctypes.WinDLL("kernel32", use_last_error=True)
k32.OpenProcess.restype = wt.HANDLE
k32.OpenProcess.argtypes = [wt.DWORD, wt.BOOL, wt.DWORD]
k32.VirtualAllocEx.restype = ctypes.c_void_p
k32.VirtualAllocEx.argtypes = [wt.HANDLE, ctypes.c_void_p, ctypes.c_size_t, wt.DWORD, wt.DWORD]
k32.VirtualFreeEx.argtypes = [wt.HANDLE, ctypes.c_void_p, ctypes.c_size_t, wt.DWORD]
k32.WriteProcessMemory.argtypes = [wt.HANDLE, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t, ctypes.c_void_p]
k32.CreateRemoteThread.restype = wt.HANDLE
k32.CreateRemoteThread.argtypes = [wt.HANDLE, ctypes.c_void_p, ctypes.c_size_t, ctypes.c_void_p,
                                   ctypes.c_void_p, wt.DWORD, ctypes.c_void_p]
k32.WaitForSingleObject.argtypes = [wt.HANDLE, wt.DWORD]
k32.GetExitCodeThread.argtypes = [wt.HANDLE, ctypes.POINTER(wt.DWORD)]
k32.IsWow64Process.argtypes = [wt.HANDLE, ctypes.POINTER(wt.BOOL)]
k32.GetModuleHandleW.restype = ctypes.c_void_p
k32.GetModuleHandleW.argtypes = [wt.LPCWSTR]
k32.GetProcAddress.restype = ctypes.c_void_p
k32.GetProcAddress.argtypes = [ctypes.c_void_p, ctypes.c_char_p]
k32.CloseHandle.argtypes = [wt.HANDLE]


def fail(what):
    error = ctypes.get_last_error()
    sys.exit(f"{what}: {ctypes.FormatError(error).strip()} ({error})")


def find_pid(name):
    if name.isdigit():
        return int(name)
    exe = name if name.lower().endswith(".exe") else name + ".exe"
    listing = subprocess.run(["tasklist", "/FI", f"IMAGENAME eq {exe}", "/FO", "CSV", "/NH"],
                             capture_output=True, text=True).stdout
    pids = [int(line.split('","')[1]) for line in listing.splitlines() if line.startswith('"')]
    if len(pids) != 1:
        sys.exit(f"{exe}: {'not running' if not pids else f'runs more than once {pids}; pass the pid'}")
    return pids[0]


def check_dll(path):
    with open(path, "rb") as f:
        head = f.read(0x1000)
    pe = struct.unpack_from("<I", head, 0x3C)[0]
    if head[:2] != b"MZ" or struct.unpack_from("<H", head, pe + 4)[0] != 0x8664:
        sys.exit(f"{path} is not a 64-bit DLL")


def load(pid, dll):
    process = k32.OpenProcess(PROCESS_ACCESS, False, pid)
    if not process:
        fail(f"cannot open process {pid}")
    try:
        wow64 = wt.BOOL()
        if k32.IsWow64Process(process, ctypes.byref(wow64)) and wow64.value:
            sys.exit(f"process {pid} is 32-bit")

        path = ctypes.create_unicode_buffer(dll)
        size = ctypes.sizeof(path)
        remote = k32.VirtualAllocEx(process, None, size, MEM_COMMIT_RESERVE, PAGE_READWRITE)
        if not remote:
            fail("cannot allocate in the game")
        if not k32.WriteProcessMemory(process, remote, path, size, None):
            fail("cannot write into the game")

        # kernel32 sits at the same address in every process of a session.
        load_library = k32.GetProcAddress(k32.GetModuleHandleW("kernel32.dll"), b"LoadLibraryW")
        thread = k32.CreateRemoteThread(process, None, 0, load_library, remote, 0, None)
        if not thread:
            fail("cannot start a thread in the game")
        if k32.WaitForSingleObject(thread, 30000) != WAIT_OBJECT_0:
            sys.exit("LoadLibrary did not return within 30 seconds")  # the path must stay allocated
        module = wt.DWORD()
        k32.GetExitCodeThread(thread, ctypes.byref(module))
        k32.CloseHandle(thread)
        k32.VirtualFreeEx(process, remote, 0, MEM_RELEASE)
        if not module.value:
            sys.exit("the game refused the DLL (LoadLibrary returned 0): a missing dependency, or DllMain failed")
        print(f"loaded {os.path.basename(dll)} into process {pid}")
    finally:
        k32.CloseHandle(process)


def wait_quiet(folder, timeout):
    def state():
        files = [os.path.join(d, f) for d, _, names in os.walk(folder) for f in names]
        return len(files), max((os.path.getmtime(f) for f in files), default=0)

    start = time.time()
    last, since = state(), time.time()
    first = last
    while time.time() - start < timeout:
        time.sleep(0.5)
        now = state()
        if now != last:
            last, since = now, time.time()
        elif now != first and time.time() - since >= QUIET_SECONDS:
            print(f"{folder}: {now[0]} files, done after {since - start:.0f} s")
            return
    sys.exit(f"{folder}: {'still changing' if last != first else 'nothing was written'} after {timeout} s")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("process")
    parser.add_argument("dll")
    parser.add_argument("--wait", metavar="FOLDER")
    parser.add_argument("--timeout", type=int, default=110, help="for --wait, in seconds (default 110)")
    args = parser.parse_args()

    if struct.calcsize("P") != 8:
        sys.exit("run this with a 64-bit Python")
    dll = os.path.abspath(args.dll)
    if not os.path.isfile(dll):
        sys.exit(f"{dll} does not exist")
    check_dll(dll)
    load(find_pid(args.process), dll)
    if args.wait:
        wait_quiet(args.wait, args.timeout)


if __name__ == "__main__":
    main()
