// TrainerBase.h
// The base for trainers that change the game from outside it (RUNTIME none), and the process and
// payload layer the Mono, IL2CPP, UE, native and Godot bases build on (see "Payloads").
//
// Every cheat changes the game through a named modification, and disable(name) undoes any of them:
//
//   patchCode(name, site, bytes)                 overwrite instructions in place
//   hookCode(name, site, overwriteLen, body)     jump to a code cave the body assembles (CaveBuilder.h)
//   holdValue(name, chain, value)                keep the value at a pointer chain's end at `value`
//   freezeValue<T>(name, chain)                  keep it at what it was when the cheat was enabled
//   scaleValues(name, chain, fields, factor)     keep floats at original x factor, restored on disable
//
// Code is found by a CodeSite - an AOB as Cheat Engine prints it, or an offset into a module - and
// data through a PointerChain. readValue / writeValue are one-off reads and writes through a chain,
// writeCaveData changes a value a live cave reads. Each failure writes its reason to std::cerr,
// which TrainerApp shows under "Failed to activate."; see docs/native_trainer_discovery.md for how
// sites and chains are found.
#pragma once

#include <Windows.h>
#include <TlHelp32.h>
#include <objbase.h>
#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstring>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <regex>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <type_traits>
#include <vector>

#include "CaveBuilder.h"
#include "PayloadChannel.h"

/// Where a patch or hook goes.
///
/// A module name starting with "$re$" is a regular expression over module names, for games that
/// load their code under a generated name.
struct CodeSite
{
    /// The first match of an AOB, written as Cheat Engine prints it ("8B 40 ?? C3"); offset is how
    /// far into the match the instruction starts. A null module searches all executable memory,
    /// which is where JIT-compiled code lives.
    static CodeSite aob(const wchar_t *module, std::string signature, size_t offset = 0)
    {
        return CodeSite{module, std::move(signature), offset, 0};
    }

    /// A fixed offset into a module - for code no AOB pins down uniquely.
    static CodeSite rva(const wchar_t *module, uintptr_t rva)
    {
        return CodeSite{module, "", 0, rva};
    }

    const wchar_t *module = nullptr;
    std::string signature;
    size_t offset = 0;
    uintptr_t moduleOffset = 0; // used when signature is empty
};

/// [[module + offsets[0]] + offsets[1]] ... + offsets[n]. Each offset after the first is added to
/// the pointer read at the address before it, so a single offset is a static address in the module.
struct PointerChain
{
    const wchar_t *module = nullptr;
    std::vector<uintptr_t> offsets;
};

class TrainerBase
{
public:
    /// processIdentifier is the game's exe name, or its window title when useWindowTitle is set.
    TrainerBase(const std::wstring &processIdentifier, bool useWindowTitle = false)
        : processName(processIdentifier), useWindowTitle(useWindowTitle)
    {
        prepareConsole();
    }

    /// Undoes what the cheats changed in a game still running, so it is as it was before the trainer.
    virtual ~TrainerBase()
    {
        TrainerBase::detach();
    }

    // ------------------------------------------------------------------------------------------------
    // The game instance
    // ------------------------------------------------------------------------------------------------
    // The trainer attaches to one instance of the game and keeps it until that process exits, even if
    // its window title changes or another copy starts. Then it detaches - everything the cheats did
    // went with the instance - and looks for the game again. A trainer closed and opened again while
    // the game runs finds the game as the last one left it: every cheat switched off.

    /// Whether the trainer is attached to the game, attaching first if it is not. A game that is
    /// found but cannot be opened is false too, with the reason on stderr.
    bool isProcessRunning()
    {
        if (hProcess)
        {
            if (WaitForSingleObject(hProcess, 0) == WAIT_TIMEOUT)
                return true;
            detach();
        }

        const DWORD pid = findProcessId();
        if (pid == 0)
            return false;

        hProcess = OpenProcess(PROCESS_ALL_ACCESS, FALSE, pid);
        if (!hProcess)
        {
            std::cerr << "[!] The game is running, but the trainer could not open it (error " << GetLastError()
                      << "). Running the trainer as administrator may help.\n";
            return false;
        }
        procId = pid;
        ++instance;
        return true;
    }

    /// Which instance of the game the trainer is attached to: a number that changes whenever the
    /// game it reaches is a different one, and 0 while there is none.
    unsigned getGameInstance() const { return hProcess ? instance : 0; }

    std::wstring getProcessName() const { return processName; }
    DWORD getProcessId() const { return procId; }

    // ------------------------------------------------------------------------------------------------
    // Modifications
    // ------------------------------------------------------------------------------------------------

    /// Undoes the modification made under name: restores overwritten code and frees its cave, or
    /// stops a held value. False, with the reason on stderr, when nothing is active under that name.
    bool disable(const std::string &name)
    {
        auto it = modifications.find(name);
        if (it == modifications.end())
        {
            std::cerr << "[!] '" << name << "' is not active.\n";
            return false;
        }
        undo(it->second);
        modifications.erase(it);
        std::cout << "[-] Disabled '" << name << "'\n";
        return true;
    }

    void disableAll()
    {
        for (auto &[name, modification] : modifications)
            undo(modification);
        modifications.clear();
    }

    bool isActive(const std::string &name) const
    {
        return modifications.count(name) != 0;
    }

    // ------------------------------------------------------------------------------------------------
    // What a payload says (see "Payloads")
    // ------------------------------------------------------------------------------------------------

    /// What a payload said outside its answers: a line for the console, or a failure of something
    /// it had already answered OK.
    struct PayloadEvent
    {
        bool failure;
        uint64_t origin; // the origin the call it belongs to was made with; 0 for none
        std::string text;
    };

    /// Stamps the payload calls that follow with origin, until it is set again. A failure that comes
    /// after a call's answer names the call by it, so the caller can tell what failed.
    void setCallOrigin(uint64_t origin) { callOrigin = origin; }

    /// What the payload has said since the last call, oldest first.
    std::vector<PayloadEvent> takePayloadEvents()
    {
        std::vector<PayloadEvent> events;
        payloadEvents.read([&](PayloadChannel::EventKind kind, uint64_t origin, std::string text)
                           { events.push_back({kind == PayloadChannel::Failure, origin, std::move(text)}); });
        return events;
    }

protected:
    const std::wstring processName;
    const bool useWindowTitle;
    HANDLE hProcess = nullptr;
    DWORD procId = 0;

    /// Lets go of the game instance: undoes every modification it still can, closes the process
    /// handle, and drops whatever belonged to the instance. Runs when the game exits and as the
    /// trainer closes. A trainer or base that keeps per-instance state of its own overrides it,
    /// drops that state, and calls on to its base.
    virtual void detach()
    {
        disableAll();
        payloadEvents.close();
        if (hProcess)
            CloseHandle(hProcess);
        hProcess = nullptr;
        procId = 0;
    }

    // ------------------------------------------------------------------------------------------------
    // Modules
    // ------------------------------------------------------------------------------------------------

    /// A "$re$" prefix makes the name a regular expression over module names.
    bool getModuleInfo(const wchar_t *module, uintptr_t &base, size_t &size)
    {
        if (!module)
            return false;
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, procId);
        if (snap == INVALID_HANDLE_VALUE)
        {
            std::cerr << "[!] Failed to create module snapshot. Error: " << GetLastError() << std::endl;
            return false;
        }

        static const std::wstring regexPrefix = L"$re$";
        const std::wstring name(module);
        const bool isRegex = name.rfind(regexPrefix, 0) == 0;
        const std::wregex pattern(isRegex ? name.substr(regexPrefix.size()) : L"");

        MODULEENTRY32W me{};
        me.dwSize = sizeof(me);
        bool found = false;
        for (BOOL more = Module32FirstW(snap, &me); more && !found; more = Module32NextW(snap, &me))
        {
            found = isRegex ? std::regex_match(me.szModule, pattern) : _wcsicmp(me.szModule, module) == 0;
            if (found)
            {
                base = reinterpret_cast<uintptr_t>(me.modBaseAddr);
                size = me.modBaseSize;
            }
        }
        CloseHandle(snap);
        return found;
    }

    /// The module's base plus rva - an absolute address a cave compares against, such as a vtable.
    /// 0, with the reason on stderr, when the module is not loaded.
    uintptr_t moduleAddress(const wchar_t *module, uintptr_t rva)
    {
        uintptr_t base = 0;
        size_t size = 0;
        if (!getModuleInfo(module, base, size))
        {
            std::cerr << "[!] Module not loaded: " << (module ? toUtf8(module) : "(none)") << std::endl;
            return 0;
        }
        return base + rva;
    }

    // ------------------------------------------------------------------------------------------------
    // Memory
    // ------------------------------------------------------------------------------------------------

    bool readBytes(uintptr_t address, void *buffer, size_t size)
    {
        SIZE_T read = 0;
        return ReadProcessMemory(hProcess, reinterpret_cast<LPCVOID>(address), buffer, size, &read) && read == size;
    }

    bool writeBytes(uintptr_t address, const void *buffer, size_t size)
    {
        SIZE_T written = 0;
        return WriteProcessMemory(hProcess, reinterpret_cast<LPVOID>(address), buffer, size, &written) && written == size;
    }

    template <typename T>
    bool readMemory(uintptr_t address, T &out)
    {
        static_assert(std::is_trivially_copyable_v<T>, "readMemory needs a plain value type");
        return readBytes(address, &out, sizeof(T));
    }

    template <typename T>
    bool writeMemory(uintptr_t address, const T &value)
    {
        static_assert(std::is_trivially_copyable_v<T>, "writeMemory needs a plain value type");
        return writeBytes(address, &value, sizeof(T));
    }

    /// The address a chain ends at, or 0 with the reason on stderr when the module is not loaded or a
    /// link reads as unreadable or null.
    uintptr_t resolve(const PointerChain &chain)
    {
        uintptr_t base = moduleAddress(chain.module, 0);
        return base ? followChain(base, chain.offsets, true) : 0;
    }

    template <typename T>
    bool readValue(const PointerChain &chain, T &out)
    {
        uintptr_t address = resolve(chain);
        if (address == 0)
            return false;
        if (!readMemory(address, out))
        {
            std::cerr << "[!] Could not read 0x" << std::hex << address << std::dec << ".\n";
            return false;
        }
        return true;
    }

    template <typename T>
    bool writeValue(const PointerChain &chain, const T &value)
    {
        uintptr_t address = resolve(chain);
        if (address == 0)
            return false;
        if (!writeMemory(address, value))
        {
            std::cerr << "[!] Could not write 0x" << std::hex << address << std::dec << ".\n";
            return false;
        }
        return true;
    }

    // ------------------------------------------------------------------------------------------------
    // Code
    // ------------------------------------------------------------------------------------------------

    /// The address a site names, or 0 with the reason on stderr. An AOB is matched against executable
    /// memory only - inside its module, or anywhere for a null module - and the first match wins;
    /// scripts/trainer_making/native/verify_aobs.py checks offline that a signature matches exactly once.
    uintptr_t findCode(const CodeSite &site)
    {
        if (site.signature.empty())
            return moduleAddress(site.module, site.moduleOffset);

        const std::vector<SignatureByte> signature = parseSignature(site.signature);

        uintptr_t start = 0, end = UINTPTR_MAX;
        if (site.module)
        {
            size_t size = 0;
            if (!getModuleInfo(site.module, start, size))
            {
                std::cerr << "[!] Module not loaded: " << toUtf8(site.module) << std::endl;
                return 0;
            }
            end = start + size;
        }

        uintptr_t match = scanExecutable(start, end, signature);
        if (match == 0)
        {
            std::cerr << "[!] Signature not found: " << site.signature.substr(0, 47) << (site.signature.size() > 47 ? " ..." : "") << "\n";
            return 0;
        }
        return match + site.offset;
    }

    /// Overwrites the instructions at site with bytes.
    bool patchCode(const std::string &name, const CodeSite &site, const std::vector<BYTE> &bytes)
    {
        if (!claimName(name))
            return false;
        uintptr_t address = findCode(site);
        if (address == 0)
            return false;

        Modification patch;
        patch.address = address;
        patch.originalBytes.resize(bytes.size());
        if (!readBytes(address, patch.originalBytes.data(), bytes.size()) || !writeCode(address, bytes))
        {
            std::cerr << "[!] Could not patch '" << name << "' at 0x" << std::hex << address << std::dec << ".\n";
            return false;
        }

        modifications[name] = std::move(patch);
        std::cout << "[+] Patched '" << name << "' at 0x" << std::hex << address << std::dec << "\n";
        return true;
    }

    /// Replaces the first overwriteLen bytes at site with a jump to a code cave, whose code body
    /// assembles. overwriteLen covers whole instructions and is at least the jump's five bytes; what
    /// is left over is filled with NOPs. The cave is allocated within rel32 reach of site.
    bool hookCode(const std::string &name, const CodeSite &site, size_t overwriteLen, const std::function<void(CaveBuilder &)> &body)
    {
        if (overwriteLen < 5)
        {
            std::cerr << "[!] '" << name << "' overwrites " << overwriteLen << " bytes; a hook's jump needs 5.\n";
            return false;
        }
        if (!claimName(name))
            return false;
        uintptr_t address = findCode(site);
        if (address == 0)
            return false;

        Modification hook;
        hook.address = address;
        hook.originalBytes.resize(overwriteLen);
        if (!readBytes(address, hook.originalBytes.data(), overwriteLen))
        {
            std::cerr << "[!] Could not read the code '" << name << "' overwrites.\n";
            return false;
        }

        hook.cave = allocateCave(address);
        if (!hook.cave)
        {
            std::cerr << "[!] No free memory within reach of '" << name << "' for its cave.\n";
            return false;
        }

        // The cave is freed if building it throws, and the throw goes on to the alert.
        const uintptr_t caveAddress = reinterpret_cast<uintptr_t>(hook.cave);
        std::vector<BYTE> code;
        try
        {
            CaveBuilder cave(caveAddress, address, hook.originalBytes);
            body(cave);
            code = cave.build();
            hook.caveLabels = cave.labels();
        }
        catch (...)
        {
            VirtualFreeEx(hProcess, hook.cave, 0, MEM_RELEASE);
            throw;
        }

        std::vector<BYTE> jump(overwriteLen, 0x90);
        jump[0] = 0xE9;
        int32_t rel = static_cast<int32_t>(caveAddress - (address + 5));
        std::memcpy(&jump[1], &rel, 4);

        if (code.size() > CAVE_SIZE || !writeCode(caveAddress, code) || !writeCode(address, jump))
        {
            std::cerr << "[!] Could not install '" << name << "' (" << code.size() << " cave bytes).\n";
            writeCode(address, hook.originalBytes);
            VirtualFreeEx(hProcess, hook.cave, 0, MEM_RELEASE);
            return false;
        }

        modifications[name] = std::move(hook);
        std::cout << "[+] Hooked '" << name << "' at 0x" << std::hex << address << std::dec << "\n";
        return true;
    }

    /// Changes data a live cave reads - a label its body bound - without rebuilding the hook.
    template <typename T>
    bool writeCaveData(const std::string &name, const std::string &label, const T &value)
    {
        uintptr_t address = caveLabelAddress(name, label);
        if (address == 0)
            return false;
        if (!writeMemory(address, value))
        {
            std::cerr << "[!] Could not write '" << label << "' in the cave of '" << name << "'.\n";
            return false;
        }
        return true;
    }

    /// Reads data a live cave holds - for example a pointer the cave stashed there.
    template <typename T>
    bool readCaveData(const std::string &name, const std::string &label, T &out)
    {
        uintptr_t address = caveLabelAddress(name, label);
        if (address == 0)
            return false;
        if (!readMemory(address, out))
        {
            std::cerr << "[!] Could not read '" << label << "' in the cave of '" << name << "'.\n";
            return false;
        }
        return true;
    }

    /// Where a label of a live cave sits - for a second cave that reads or writes the first one's
    /// data. 0, with the reason on stderr, when there is no such hook or label. Undo the second cave
    /// before the first: disableAll() goes in name order.
    uintptr_t caveLabelAddress(const std::string &name, const std::string &label)
    {
        auto it = modifications.find(name);
        if (it == modifications.end() || !it->second.cave)
        {
            std::cerr << "[!] '" << name << "' is not an active hook.\n";
            return 0;
        }
        auto offset = it->second.caveLabels.find(label);
        if (offset == it->second.caveLabels.end())
        {
            std::cerr << "[!] The cave of '" << name << "' has no label '" << label << "'.\n";
            return 0;
        }
        return reinterpret_cast<uintptr_t>(it->second.cave) + offset->second;
    }

    // ------------------------------------------------------------------------------------------------
    // Held values
    // ------------------------------------------------------------------------------------------------
    // A held value is rewritten every HOLD_INTERVAL until disabled, and its chain's pointers are
    // followed again each time, so an object the game frees and reallocates - a reload, a level
    // change - is tracked rather than written over. The module base is resolved once, when the
    // value starts being held.

    /// Keeps the value at chain's end at value. Disabling leaves the last value in place.
    template <typename T>
    bool holdValue(const std::string &name, const PointerChain &chain, T value)
    {
        static_assert(std::is_trivially_copyable_v<T>, "holdValue needs a plain value type");
        if (!claimName(name) || resolve(chain) == 0)
            return false;
        const uintptr_t base = moduleAddress(chain.module, 0);
        return startValueLock(name, [this, base, offsets = chain.offsets, value]()
                              {
                                  if (uintptr_t address = followChain(base, offsets, false))
                                      writeMemory(address, value);
                              },
                              nullptr);
    }

    /// Keeps the value at chain's end at what it is now.
    template <typename T>
    bool freezeValue(const std::string &name, const PointerChain &chain)
    {
        if (!claimName(name))
            return false;
        T current{};
        if (!readValue(chain, current))
            return false;
        return holdValue(name, chain, current);
    }

    /// Keeps each float at chain's end + field at its original value x factor - for tunables such as
    /// a speed scale, where one fixed value would be wrong for another object of the same kind. An
    /// object's originals are read the first time the chain reaches it and written back on disable.
    /// An object the chain has moved off is assumed freed and left alone.
    bool scaleValues(const std::string &name, const PointerChain &chain, const std::vector<uintptr_t> &fields, float factor)
    {
        if (!claimName(name) || resolve(chain) == 0)
            return false;

        struct Scaled
        {
            uintptr_t base = 0;
            std::vector<float> originals;
        };
        auto scaled = std::make_shared<Scaled>();
        const uintptr_t moduleBase = moduleAddress(chain.module, 0);

        auto tick = [this, moduleBase, offsets = chain.offsets, fields, factor, scaled]()
        {
            uintptr_t base = followChain(moduleBase, offsets, false);
            if (base == 0)
                return;
            if (base != scaled->base)
            {
                std::vector<float> originals(fields.size());
                for (size_t i = 0; i < fields.size(); i++)
                    if (!readMemory(base + fields[i], originals[i]))
                        return;
                scaled->base = base;
                scaled->originals = std::move(originals);
            }
            for (size_t i = 0; i < fields.size(); i++)
                writeMemory(base + fields[i], scaled->originals[i] * factor);
        };

        auto restore = [this, fields, scaled]()
        {
            for (size_t i = 0; scaled->base && i < fields.size(); i++)
                writeMemory(scaled->base + fields[i], scaled->originals[i]);
        };

        return startValueLock(name, tick, restore);
    }

    // ------------------------------------------------------------------------------------------------
    // Payloads
    // ------------------------------------------------------------------------------------------------
    // The mono, il2cpp, ue, native and godot runtimes run code inside the game. The trainer carries a
    // DLL as an RCDATA resource, writes it to a folder of its own under %TEMP%, has the game load it,
    // and calls its exports, each on a thread it starts in the game:
    //
    //     extern "C" __declspec(dllexport) DWORD WINAPI Export(LPVOID call);
    //
    // How the two sides talk is PayloadChannel.h. In short: every call carries the origin set by
    // setCallOrigin() in, and its answer out - "OK", "OK:<data>" when there is something to show, or
    // the reason it was refused, which reaches the user as it is: a translations.json key for a
    // refusal the payload predicts, the error itself for one it did not. Anything the payload says
    // after that - its log, and the failure of something it had already answered OK - arrives
    // through takePayloadEvents().
    //
    // A C++ payload includes NativePayload.h, which answers the calls and runs cheats on the
    // game's main thread; a Mono payload is reached through MonoBridge (MonoBase.h), and a Godot
    // one through GodotBridge (GodotBase.h).

    /// A payload as the trainer holds it.
    struct Payload
    {
        std::wstring path;       // the file under %TEMP%
        HMODULE image = nullptr; // mapped here to look up exports; none of its code runs here
        uintptr_t base = 0;      // where the game loaded it
    };

    static constexpr DWORD PAYLOAD_TIMEOUT_MS = 10000;

    /// Set by setCallOrigin(); every payload call carries it.
    uint64_t callOrigin = 0;

    /// Writes the resource out as fileName and has the game load it - or takes on the copy an earlier
    /// run of the trainer left in the game, the same bytes under the same name. A second copy would
    /// find the first one's hooks where the game's code should be, and the first one's cheats could
    /// no longer be switched off. False, with the reason on stderr, when any step fails.
    bool injectPayload(const char *resourceName, const wchar_t *fileName, Payload &payload)
    {
        releasePayload(payload);
        if (!hProcess)
        {
            std::cerr << "[!] The game is not running.\n";
            return false;
        }

        // Before the payload, so it can say something from its first line.
        if (!payloadEvents.isOpen() && !payloadEvents.open(procId))
        {
            std::cerr << "[!] Could not create the channel the payload reports through. Error: " << GetLastError() << "\n";
            return false;
        }

        if (adoptLoadedPayload(resourceName, fileName, payload))
            return true;

        payload.path = extractResource(resourceName, fileName);
        if (payload.path.empty())
            return false;

        // Without its imports and without DllMain: the payload is built to run in the game, not here.
        payload.image = LoadLibraryExW(payload.path.c_str(), nullptr, DONT_RESOLVE_DLL_REFERENCES);
        if (!payload.image)
        {
            std::cerr << "[!] Could not map " << toUtf8(fileName) << ". Error: " << GetLastError() << "\n";
            releasePayload(payload);
            return false;
        }

        // kernel32 sits at the same address in every process of a session.
        const auto loadLibrary = reinterpret_cast<uintptr_t>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "LoadLibraryW"));
        const size_t pathBytes = (payload.path.size() + 1) * sizeof(wchar_t);
        LPVOID remotePath = allocInGame(pathBytes);
        if (!remotePath || !writeBytes(reinterpret_cast<uintptr_t>(remotePath), payload.path.c_str(), pathBytes))
        {
            std::cerr << "[!] Could not pass the path of " << toUtf8(fileName) << " to the game.\n";
            if (remotePath)
                VirtualFreeEx(hProcess, remotePath, 0, MEM_RELEASE);
            releasePayload(payload);
            return false;
        }

        DWORD exitCode = 0;
        if (!runInGame(loadLibrary, remotePath, PAYLOAD_TIMEOUT_MS, exitCode, "LoadLibraryW"))
        {
            releasePayload(payload); // the loader may still be reading remotePath, so it stays
            return false;
        }
        VirtualFreeEx(hProcess, remotePath, 0, MEM_RELEASE);

        // The thread's exit code is the module handle cut to 32 bits, so the game's module list says
        // where it went.
        payload.base = loadedModuleBase(payload.path);
        if (!payload.base)
        {
            std::cerr << "[!] The game did not load " << toUtf8(fileName) << ".\n";
            releasePayload(payload);
            return false;
        }

        std::cout << "[+] Loaded " << toUtf8(fileName) << " into the game at 0x" << std::hex << payload.base << std::dec << "\n";
        return true;
    }

    /// Lets go of the trainer's side of a payload: the image mapped here and the extracted file. The
    /// game's copy stays loaded, and its file with it, until the game exits - after which a later
    /// extractResource() deletes it.
    void releasePayload(Payload &payload)
    {
        if (payload.image)
            FreeLibrary(payload.image);
        removeExtracted(payload.path);
        payload = {};
    }

    /// Where the payload's export name is in the game: its offset in the image mapped here, from the
    /// game's base. 0, with the reason on stderr, when there is no such export.
    uintptr_t payloadExport(const Payload &payload, const char *name)
    {
        FARPROC local = payload.image ? GetProcAddress(payload.image, name) : nullptr;
#ifndef _WIN64
        // A 32-bit build decorates a WINAPI export with the size of its arguments: here one pointer.
        if (payload.image && !local)
            local = GetProcAddress(payload.image, ("_" + std::string(name) + "@4").c_str());
#endif
        if (!local || !payload.base)
        {
            std::cerr << "[!] The payload has no export '" << name << "'.\n";
            return 0;
        }
        return payload.base + (reinterpret_cast<uintptr_t>(local) - reinterpret_cast<uintptr_t>(payload.image));
    }

    /// Runs start(argument) on a new thread in the game and waits up to timeoutMs for it to return.
    /// False, with the reason on stderr, when the thread cannot start or is still running at the
    /// deadline - and then it may yet read argument, whose memory has to stay.
    bool runInGame(uintptr_t start, LPVOID argument, DWORD timeoutMs, DWORD &exitCode, const char *what)
    {
        HANDLE thread = CreateRemoteThread(hProcess, nullptr, 0, reinterpret_cast<LPTHREAD_START_ROUTINE>(start), argument, 0, nullptr);
        if (!thread)
        {
            std::cerr << "[!] Could not start " << what << " in the game. Error: " << GetLastError() << "\n";
            return false;
        }

        const bool returned = WaitForSingleObject(thread, timeoutMs) == WAIT_OBJECT_0 && GetExitCodeThread(thread, &exitCode);
        CloseHandle(thread);
        if (!returned)
            std::cerr << "[!] " << what << " did not return within " << timeoutMs / 1000 << " seconds.\n";
        return returned;
    }

    /// Calls the payload's export name with a copy of argument (argumentSize bytes; none when 0)
    /// after the call's PayloadChannel::Call, and returns its answer. False, with the reason on
    /// stderr, when the call or the answer could not be had; what the answer says is the caller's.
    bool callPayload(const Payload &payload, const char *name, const void *argument, size_t argumentSize, std::string &reply)
    {
        reply.clear();
        const uintptr_t start = payloadExport(payload, name);
        if (!start)
            return false;

        std::vector<BYTE> block(sizeof(PayloadChannel::Call) + argumentSize);
        if (argumentSize > 0)
            std::memcpy(block.data() + sizeof(PayloadChannel::Call), argument, argumentSize);

        LPVOID remote = allocInGame(block.size());
        DWORD exitCode = 0;
        if (!remote || !runCall(start, remote, block, name, exitCode, reply))
            return false;
        if (reply.empty())
        {
            std::cerr << "[!] " << name << " returned without an answer.\n";
            return false;
        }
        return true;
    }

    /// Copies block to remote - memory allocInGame() gave, which this then owns - and runs start in
    /// the game on it. block opens with a PayloadChannel::Call: the call's origin is filled in here,
    /// and what the thread left in its reply comes back in reply. The rest of block is the caller's,
    /// laid out for the address it will have in the game. False, with the reason on stderr, when the
    /// thread could not be run or its answer read.
    bool runCall(uintptr_t start, LPVOID remote, std::vector<BYTE> &block, const std::string &what, DWORD &exitCode, std::string &reply)
    {
        reply.clear();
        auto *call = reinterpret_cast<PayloadChannel::Call *>(block.data());
        call->origin = callOrigin;
        call->reply[0] = '\0'; // so a thread that never answers is not read as having answered

        const auto address = reinterpret_cast<uintptr_t>(remote);
        if (!writeBytes(address, block.data(), block.size()))
        {
            std::cerr << "[!] Could not pass " << what << " to the game.\n";
            VirtualFreeEx(hProcess, remote, 0, MEM_RELEASE);
            return false;
        }

        if (!runInGame(start, remote, PAYLOAD_TIMEOUT_MS, exitCode, what.c_str()))
            return false; // the thread may still write its answer, so the block stays

        // In pages, up to the terminator: most answers are "OK".
        const uintptr_t replyAddress = address + offsetof(PayloadChannel::Call, reply);
        bool read = true;
        char page[4096];
        for (size_t offset = 0; offset < PayloadChannel::kReplyCapacity; offset += sizeof(page))
        {
            if (!readBytes(replyAddress + offset, page, sizeof(page)))
            {
                read = false;
                break;
            }
            const size_t length = strnlen(page, sizeof(page));
            reply.append(page, length);
            if (length < sizeof(page))
                break;
        }
        VirtualFreeEx(hProcess, remote, 0, MEM_RELEASE);

        if (!read)
            std::cerr << "[!] Could not read the answer of " << what << ".\n";
        return read;
    }

    /// What an answer means for the caller: true for "OK", and for "OK:<data>" with the data stored
    /// when the caller wants it; anything else is false, with the answer as the message to show.
    static bool acceptReply(const std::string &reply, std::string &message, std::string *data = nullptr)
    {
        if (reply == "OK")
            return true;
        if (reply.rfind("OK:", 0) == 0)
        {
            if (data)
                *data = reply.substr(3);
            return true;
        }
        message = reply;
        return false;
    }

    /// size bytes of read-write memory in the game. nullptr, with the reason on stderr, when it cannot
    /// be had.
    LPVOID allocInGame(size_t size)
    {
        LPVOID memory = VirtualAllocEx(hProcess, nullptr, size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (!memory)
            std::cerr << "[!] Could not allocate " << size << " bytes in the game. Error: " << GetLastError() << "\n";
        return memory;
    }

    /// Writes the trainer's RCDATA resource out as fileName, in a new folder under %TEMP% so that no
    /// two trainers, or two runs of one, share a file - first deleting what earlier runs left there.
    /// The path, or empty with the reason on stderr.
    std::wstring extractResource(const char *resourceName, const wchar_t *fileName)
    {
        const std::string_view data = resourceData(resourceName);
        if (data.empty())
        {
            std::cerr << "[!] The trainer has no " << resourceName << " resource.\n";
            return L"";
        }

        GUID guid{};
        wchar_t folderName[64] = {};
        wchar_t temp[MAX_PATH] = {};
        if (FAILED(CoCreateGuid(&guid)) || !StringFromGUID2(guid, folderName, 64) || !GetTempPathW(MAX_PATH, temp))
        {
            std::cerr << "[!] Could not name a temporary folder for " << toUtf8(fileName) << ".\n";
            return L"";
        }
        removeStaleExtracted(temp);
        const std::wstring folder = std::wstring(temp) + EXTRACT_PREFIX + folderName;
        const std::wstring path = folder + L"\\" + fileName;
        if (!CreateDirectoryW(folder.c_str(), nullptr))
        {
            std::cerr << "[!] Could not create " << toUtf8(folder) << ". Error: " << GetLastError() << "\n";
            return L"";
        }

        HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        DWORD written = 0;
        const bool saved = file != INVALID_HANDLE_VALUE && WriteFile(file, data.data(), static_cast<DWORD>(data.size()), &written, nullptr) && written == data.size();
        if (file != INVALID_HANDLE_VALUE)
            CloseHandle(file);
        if (!saved)
        {
            std::cerr << "[!] Could not write " << toUtf8(path) << ".\n";
            removeExtracted(path);
            return L"";
        }
        return path;
    }

    /// The trainer's RCDATA resource, or empty when it has none.
    static std::string_view resourceData(const char *resourceName)
    {
        const HMODULE self = GetModuleHandleW(nullptr);
        const HRSRC resource = FindResourceA(self, resourceName, MAKEINTRESOURCEA(10)); // RT_RCDATA
        const HGLOBAL loaded = resource ? LoadResource(self, resource) : nullptr;
        const char *data = loaded ? static_cast<const char *>(LockResource(loaded)) : nullptr;
        return data ? std::string_view(data, SizeofResource(self, resource)) : std::string_view();
    }

    /// Deletes a file extractResource() wrote, and its folder. A file still loaded somewhere stays.
    static void removeExtracted(const std::wstring &path)
    {
        if (path.empty())
            return;
        DeleteFileW(path.c_str());
        RemoveDirectoryW(path.substr(0, path.find_last_of(L'\\')).c_str());
    }

    // ------------------------------------------------------------------------------------------------
    // Text
    // ------------------------------------------------------------------------------------------------

    /// UTF-8, what the console, the alerts and Mono's paths all take.
    static std::string toUtf8(const std::wstring &text)
    {
        if (text.empty())
            return "";
        const int size = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
        std::string utf8(size, '\0');
        WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), utf8.data(), size, nullptr, nullptr);
        return utf8;
    }

private:
    static constexpr size_t CAVE_SIZE = 0x1000;
    static constexpr std::chrono::milliseconds HOLD_INTERVAL{10};

    /// The ring the game instance's payloads report through, open from the first payload on.
    PayloadChannel::EventReader payloadEvents;

    struct SignatureByte
    {
        bool wildcard;
        BYTE value;
    };

    struct ValueLock
    {
        std::atomic<bool> running{true};
        std::thread thread;
        std::function<void()> onStop;
    };

    /// What one name changed. Code modifications keep the bytes they overwrote and, for a hook, the
    /// cave; a held value keeps the thread that rewrites it.
    struct Modification
    {
        uintptr_t address = 0;
        std::vector<BYTE> originalBytes;
        LPVOID cave = nullptr;
        std::map<std::string, size_t> caveLabels;
        std::unique_ptr<ValueLock> lock;
    };

    std::map<std::string, Modification> modifications;
    unsigned instance = 0; // counts the game instances attached to, for getGameInstance()

    /// Every folder extractResource() makes is named this and a GUID, so later runs can find it.
    static constexpr const wchar_t *EXTRACT_PREFIX = L"GCMPayload-";

    /// Deletes the folders earlier runs extracted to and could not delete then, because their game
    /// still had the file loaded. A file still in use stays, and so does a folder under a minute old,
    /// which another trainer may be about to have its game load.
    static void removeStaleExtracted(const std::wstring &temp)
    {
        WIN32_FIND_DATAW folder{};
        HANDLE folders = FindFirstFileW((temp + EXTRACT_PREFIX + L"*").c_str(), &folder);
        if (folders == INVALID_HANDLE_VALUE)
            return;

        const auto ticks = [](const FILETIME &time) { return (static_cast<ULONGLONG>(time.dwHighDateTime) << 32) | time.dwLowDateTime; };
        constexpr ULONGLONG MINUTE = 60ULL * 10'000'000ULL; // in FILETIME's 100 ns
        FILETIME now{};
        GetSystemTimeAsFileTime(&now);

        do
        {
            if (!(folder.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || ticks(now) < ticks(folder.ftCreationTime) + MINUTE)
                continue;
            const std::wstring path = temp + folder.cFileName;
            WIN32_FIND_DATAW file{};
            HANDLE files = FindFirstFileW((path + L"\\*").c_str(), &file);
            if (files != INVALID_HANDLE_VALUE)
            {
                do
                    if (!(file.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
                        DeleteFileW((path + L"\\" + file.cFileName).c_str());
                while (FindNextFileW(files, &file));
                FindClose(files);
            }
            RemoveDirectoryW(path.c_str());
        } while (FindNextFileW(folders, &folder));
        FindClose(folders);
    }

    /// Where the game has the module at path loaded, polling briefly while the loader lists it; 0 when
    /// it does not. Matched on the folder and file name, which extractResource() makes unique, since
    /// the loader may spell the start of the path differently.
    uintptr_t loadedModuleBase(const std::wstring &path)
    {
        const size_t fileStart = path.find_last_of(L'\\');
        const size_t folderStart = fileStart == std::wstring::npos || fileStart == 0 ? std::wstring::npos : path.find_last_of(L'\\', fileStart - 1);
        const std::wstring tail = folderStart == std::wstring::npos ? path : path.substr(folderStart);

        for (int attempt = 0; attempt < 40; attempt++)
        {
            HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, procId);
            if (snap != INVALID_HANDLE_VALUE)
            {
                uintptr_t base = 0;
                MODULEENTRY32W me{};
                me.dwSize = sizeof(me);
                for (BOOL more = Module32FirstW(snap, &me); more && !base; more = Module32NextW(snap, &me))
                {
                    const size_t length = wcslen(me.szExePath);
                    if (length >= tail.size() && _wcsicmp(me.szExePath + length - tail.size(), tail.c_str()) == 0)
                        base = reinterpret_cast<uintptr_t>(me.modBaseAddr);
                }
                CloseHandle(snap);
                if (base)
                    return base;
            }
            Sleep(50);
        }
        return 0;
    }

    /// Takes on a module named fileName that the game already has loaded from a file holding exactly
    /// the resource's bytes. False when there is none.
    bool adoptLoadedPayload(const char *resourceName, const wchar_t *fileName, Payload &payload)
    {
        const std::string_view data = resourceData(resourceName);
        HANDLE snap = data.empty() ? INVALID_HANDLE_VALUE : CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, procId);
        if (snap == INVALID_HANDLE_VALUE)
            return false;

        MODULEENTRY32W me{};
        me.dwSize = sizeof(me);
        for (BOOL more = Module32FirstW(snap, &me); more && !payload.base; more = Module32NextW(snap, &me))
        {
            if (_wcsicmp(me.szModule, fileName) == 0 && fileHolds(me.szExePath, data))
            {
                payload.path = me.szExePath;
                payload.base = reinterpret_cast<uintptr_t>(me.modBaseAddr);
            }
        }
        CloseHandle(snap);
        if (!payload.base)
            return false;

        payload.image = LoadLibraryExW(payload.path.c_str(), nullptr, DONT_RESOLVE_DLL_REFERENCES);
        if (!payload.image)
        {
            payload = {};
            return false;
        }
        std::cout << "[+] Found " << toUtf8(fileName) << " from an earlier run in the game at 0x" << std::hex << payload.base << std::dec << "\n";
        return true;
    }

    /// Whether the file at path holds exactly data.
    static bool fileHolds(const wchar_t *path, std::string_view data)
    {
        HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE)
            return false;

        LARGE_INTEGER size{};
        bool same = GetFileSizeEx(file, &size) && static_cast<unsigned long long>(size.QuadPart) == data.size();
        if (same)
        {
            std::string content(data.size(), '\0');
            DWORD read = 0;
            same = ReadFile(file, content.data(), static_cast<DWORD>(content.size()), &read, nullptr) && read == content.size() && content == data;
        }
        CloseHandle(file);
        return same;
    }

    /// base + offsets[0], then each later offset added to the pointer read at the address before it.
    uintptr_t followChain(uintptr_t base, const std::vector<uintptr_t> &offsets, bool reportFailure)
    {
        if (offsets.empty())
            return base;
        uintptr_t address = base + offsets[0];
        for (size_t i = 1; i < offsets.size(); i++)
        {
            uintptr_t next = 0;
            const bool readable = readMemory(address, next);
            if (!readable || next == 0)
            {
                if (reportFailure)
                    std::cerr << "[!] Pointer chain broke at link " << i << ": 0x" << std::hex << address << std::dec
                              << (readable ? " holds null" : " is unreadable") << " - is the game past its menus?\n";
                return 0;
            }
            address = next + offsets[i];
        }
        return address;
    }

    bool claimName(const std::string &name)
    {
        if (!isActive(name))
            return true;
        std::cerr << "[!] '" << name << "' is already active.\n";
        return false;
    }

    void undo(Modification &modification)
    {
        if (modification.lock)
        {
            modification.lock->running = false;
            if (modification.lock->thread.joinable())
                modification.lock->thread.join();
            if (modification.lock->onStop)
                modification.lock->onStop();
            return;
        }

        writeCode(modification.address, modification.originalBytes);
        if (modification.cave)
            VirtualFreeEx(hProcess, modification.cave, 0, MEM_RELEASE);
    }

    bool startValueLock(const std::string &name, std::function<void()> tick, std::function<void()> onStop)
    {
        Modification held;
        held.lock = std::make_unique<ValueLock>();
        held.lock->onStop = std::move(onStop);
        ValueLock *lock = held.lock.get();
        lock->thread = std::thread([lock, tick = std::move(tick)]()
                                   {
                                       while (lock->running)
                                       {
                                           tick();
                                           std::this_thread::sleep_for(HOLD_INTERVAL);
                                       }
                                   });
        modifications[name] = std::move(held);
        std::cout << "[+] Holding '" << name << "'\n";
        return true;
    }

    bool writeCode(uintptr_t address, const std::vector<BYTE> &bytes)
    {
        if (!writeBytes(address, bytes.data(), bytes.size()))
            return false;
        FlushInstructionCache(hProcess, reinterpret_cast<LPCVOID>(address), bytes.size());
        return true;
    }

    static std::vector<SignatureByte> parseSignature(const std::string &signature)
    {
        std::vector<SignatureByte> bytes;
        std::istringstream in(signature);
        for (std::string token; in >> token;)
        {
            if (token == "??" || token == "?")
            {
                bytes.push_back({true, 0});
                continue;
            }
            if (token.size() != 2 || !std::isxdigit(static_cast<unsigned char>(token[0])) || !std::isxdigit(static_cast<unsigned char>(token[1])))
                throw std::invalid_argument("Bad AOB token '" + token + "' in \"" + signature + "\"");
            bytes.push_back({false, static_cast<BYTE>(std::stoul(token, nullptr, 16))});
        }
        if (bytes.empty() || bytes.front().wildcard)
            throw std::invalid_argument("An AOB has to start with a concrete byte: \"" + signature + "\"");
        return bytes;
    }

    /// The first match in committed executable memory between start and end.
    uintptr_t scanExecutable(uintptr_t start, uintptr_t end, const std::vector<SignatureByte> &signature)
    {
        constexpr DWORD executable = PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
        constexpr size_t chunk = 16 * 1024 * 1024;
        const size_t length = signature.size();
        std::vector<BYTE> buffer;

        MEMORY_BASIC_INFORMATION mbi{};
        for (uintptr_t at = start; at < end && VirtualQueryEx(hProcess, reinterpret_cast<LPCVOID>(at), &mbi, sizeof(mbi));)
        {
            const uintptr_t regionStart = (std::max)(reinterpret_cast<uintptr_t>(mbi.BaseAddress), start);
            const uintptr_t regionEnd = (std::min)(static_cast<uintptr_t>(reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize), end);
            at = static_cast<uintptr_t>(reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize);
            if (at <= reinterpret_cast<uintptr_t>(mbi.BaseAddress))
                break; // wrapped past the top of the address space
            if (mbi.State != MEM_COMMIT || !(mbi.Protect & executable) || (mbi.Protect & PAGE_GUARD))
                continue;

            // Chunks overlap by the signature's length so a match across a boundary is still seen.
            for (uintptr_t from = regionStart; from + length <= regionEnd; from += chunk)
            {
                const size_t size = (std::min)(chunk + length - 1, regionEnd - from);
                buffer.resize(size);
                SIZE_T read = 0;
                if (!ReadProcessMemory(hProcess, reinterpret_cast<LPCVOID>(from), buffer.data(), size, &read))
                    continue;
                if (size_t found = findInBuffer(buffer.data(), read, signature); found != SIZE_MAX)
                    return from + found;
            }
        }
        return 0;
    }

    static size_t findInBuffer(const BYTE *data, size_t size, const std::vector<SignatureByte> &signature)
    {
        const size_t length = signature.size();
        const BYTE first = signature[0].value;
        for (size_t i = 0; i + length <= size;)
        {
            const void *hit = std::memchr(data + i, first, size - length + 1 - i);
            if (!hit)
                return SIZE_MAX;
            i = static_cast<const BYTE *>(hit) - data;
            size_t j = 1;
            while (j < length && (signature[j].wildcard || signature[j].value == data[i + j]))
                j++;
            if (j == length)
                return i;
            i++;
        }
        return SIZE_MAX;
    }

    /// One page for a cave, within rel32 reach of hookAddress: x86 reaches everything, x64 searches the
    /// free regions within 2 GB above hookAddress, then below it.
    LPVOID allocateCave(uintptr_t hookAddress)
    {
#if !defined(_WIN64)
        (void)hookAddress;
        return VirtualAllocEx(hProcess, nullptr, CAVE_SIZE, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
#else
        SYSTEM_INFO si{};
        GetSystemInfo(&si);
        const uintptr_t granularity = si.dwAllocationGranularity;
        const uintptr_t reach = 0x7FFF0000;
        const uintptr_t lowest = (std::max)(reinterpret_cast<uintptr_t>(si.lpMinimumApplicationAddress), hookAddress > reach ? hookAddress - reach : 0);
        const uintptr_t highest = (std::min)(reinterpret_cast<uintptr_t>(si.lpMaximumApplicationAddress), hookAddress + reach);
        auto alignUp = [granularity](uintptr_t x) { return (x + granularity - 1) / granularity * granularity; };
        auto alignDown = [granularity](uintptr_t x) { return x / granularity * granularity; };
        auto tryAt = [this](uintptr_t candidate) -> LPVOID
        { return VirtualAllocEx(hProcess, reinterpret_cast<LPVOID>(candidate), CAVE_SIZE, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE); };

        MEMORY_BASIC_INFORMATION mbi{};
        for (uintptr_t at = hookAddress; at < highest && VirtualQueryEx(hProcess, reinterpret_cast<LPCVOID>(at), &mbi, sizeof(mbi));)
        {
            const uintptr_t base = reinterpret_cast<uintptr_t>(mbi.BaseAddress);
            if (mbi.State == MEM_FREE)
            {
                const uintptr_t candidate = alignUp(base);
                if (candidate + CAVE_SIZE <= base + mbi.RegionSize && candidate + CAVE_SIZE <= highest)
                    if (LPVOID cave = tryAt(candidate))
                        return cave;
            }
            at = base + mbi.RegionSize;
        }
        for (uintptr_t at = hookAddress; at > lowest && VirtualQueryEx(hProcess, reinterpret_cast<LPCVOID>(at - 1), &mbi, sizeof(mbi));)
        {
            const uintptr_t base = reinterpret_cast<uintptr_t>(mbi.BaseAddress);
            if (mbi.State == MEM_FREE && base + mbi.RegionSize >= CAVE_SIZE)
            {
                const uintptr_t candidate = alignDown(base + mbi.RegionSize - CAVE_SIZE);
                if (candidate >= base && candidate >= lowest)
                    if (LPVOID cave = tryAt(candidate))
                        return cave;
            }
            at = base;
        }
        return nullptr;
#endif
    }

    /// UTF-8 output, and QuickEdit off until exit: a selection in a Debug trainer's console blocks
    /// its logging, which freezes the UI.
    static void prepareConsole()
    {
        struct QuickEditOff
        {
            HANDLE input = GetStdHandle(STD_INPUT_HANDLE);
            DWORD saved = 0;
            bool changed = GetConsoleMode(input, &saved) &&
                           SetConsoleMode(input, (saved & ~ENABLE_QUICK_EDIT_MODE) | ENABLE_EXTENDED_FLAGS);

            ~QuickEditOff()
            {
                if (changed)
                    SetConsoleMode(input, saved | ENABLE_EXTENDED_FLAGS);
            }
        };
        static QuickEditOff quickEditOff;
        SetConsoleOutputCP(CP_UTF8);
    }

    DWORD findProcessId()
    {
        if (useWindowTitle)
        {
            WindowSearch search{&processName};
            EnumWindows(matchWindowTitle, reinterpret_cast<LPARAM>(&search));
            return search.pid;
        }

        DWORD pid = 0;
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (snap == INVALID_HANDLE_VALUE)
            return 0;
        PROCESSENTRY32W pe{};
        pe.dwSize = sizeof(pe);
        for (BOOL more = Process32FirstW(snap, &pe); more && pid == 0; more = Process32NextW(snap, &pe))
            if (_wcsicmp(pe.szExeFile, processName.c_str()) == 0)
                pid = pe.th32ProcessID;
        CloseHandle(snap);
        return pid;
    }

    struct WindowSearch
    {
        const std::wstring *title;
        DWORD pid = 0;
    };

    static BOOL CALLBACK matchWindowTitle(HWND hwnd, LPARAM param)
    {
        auto *search = reinterpret_cast<WindowSearch *>(param);
        wchar_t title[256] = {0};
        if (!IsWindowVisible(hwnd) || !GetWindowTextW(hwnd, title, 256) || *search->title != title)
            return TRUE;
        GetWindowThreadProcessId(hwnd, &search->pid);
        return FALSE;
    }
};
