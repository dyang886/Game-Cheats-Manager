// CDPBase.h
// Base class for trainers targeting web-based desktop games (Tauri/WebView2, Electron, CEF, NW.js).
// Communicates via Chrome DevTools Protocol (CDP) over a persistent WebSocket connection.
// Derived classes implement game-specific cheat functions using executeCheat().
#pragma once

#include <winsock2.h>
#include <Windows.h>
#include <winhttp.h>
#include <iphlpapi.h>
#include <tlhelp32.h>
#include <cstdint>
#include <string>
#include <vector>
#include <iostream>
#include <shlobj.h>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>

#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "iphlpapi.lib")
#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "user32.lib")

using json = nlohmann::json;

/// DevTools binds IPv4 only; connecting by name costs ~2s resolving ::1 first.
static constexpr const wchar_t *CDP_HOST = L"127.0.0.1";

/// How the game process receives the remote debugging port argument.
enum class CDPLaunchMethod
{
    /// WebView2 / Tauri: set env var WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS
    WebView2EnvVar,
    /// Electron / CEF / NW.js: append --remote-debugging-port=PORT to command line
    CommandLineArg,
    /// Games whose launcher exe rejects unknown flags: open steam://run/{appId}//--remote-debugging-port=PORT/
    /// so Steam passes the flag to the inner Electron process exactly as a Steam launch option would.
    /// gamePath is not used for launching.
    SteamLaunchUrl,
    /// Electron games that refuse every DevTools flag. The game starts as usual - through Steam when
    /// the trainer has a Steam app id, else from gamePath - and the trainer opens the Node inspector
    /// in its main process, as Node's process._debugProcess(pid) does, on Node's port 9229. Page
    /// scripts reach the game's frame through Electron's own webFrameMain.executeJavaScript(), and a
    /// cheat whose logic lives in the main process runs there with executeMainCheat(). The trainer
    /// names the game's exe with setNodeProcessName(), and closes the inspector again when it exits.
    NodeInspector,
};

class CDPBase
{
public:
    std::string gamePath;

    CDPBase(const std::string &settingsKey, CDPLaunchMethod method = CDPLaunchMethod::WebView2EnvVar, const std::string &steamAppId = "")
        : settingsKey_(settingsKey), launchMethod_(method), steamAppId_(steamAppId)
    {
        prepareConsole();
        loadSettings();
        if (nodeMode())
            cdpPort_ = NODE_INSPECTOR_PORT;
    }

    virtual ~CDPBase()
    {
        // The game never asked for an inspector: close the one the trainer opened. A moment later,
        // so the call answers before its own connection goes.
        if (nodeMode() && wsHandle_)
            wsEvaluate(cachedWsPath_, "setTimeout(() => process.mainModule.require('inspector').close(), 100); ''", nullptr, false);
        wsDisconnect();
    }

    // ============================================================
    // The game instance
    // ============================================================
    // The trainer reaches the game through its page, on the DevTools port the game was started with,
    // and marks the page it attaches to. A page that reloads loses the mark - and with it everything
    // the cheats set up in it - so it is a new instance. A trainer closed and opened again while the
    // game runs finds its mark and attaches by itself; a page without one is only taken for the game
    // once Launch Game has started or found the game on that port.

    /// Whether the trainer is attached to the game's page, attaching first if it can.
    bool isProcessRunning()
    {
        // The inspector opens a moment after it is asked to; the next poll finds it.
        if (nodeMode() && !portListening())
            openNodeInspector();

        std::string mark;
        if (!portListening() || !readMark(mark))
        {
            // A page that missed one answer stays the game while its port is still open.
            if (!mark_.empty() && portListening())
                return true;
            if (!mark_.empty())
                detach();
            wsDisconnect();
            cachedWsPath_.clear();
            return false;
        }

        if (!mark_.empty() && mark == mark_)
            return true;
        if (!mark_.empty())
            detach(); // the page reloaded

        if (mark.empty())
        {
            if (!portIsGame_)
                return false;
            mark = std::to_string(GetCurrentProcessId()) + "-" + std::to_string(GetTickCount64());
            std::string ignored;
            if (!evaluate("globalThis['" + markKey() + "'] = '" + mark + "'", ignored))
                return false;
        }

        mark_ = mark;
        portIsGame_ = true;
        ++instance_;
        return true;
    }

    /// Which instance of the game the trainer is attached to: a number that changes whenever the
    /// page it reaches is a different one, and 0 while there is none.
    unsigned getGameInstance() const { return mark_.empty() ? 0 : instance_; }

    /// What TrainerApp shows for the game: the DevTools address, and the port while attached; with
    /// the Node inspector, the game's exe and its process id.
    std::wstring getProcessName() const
    {
        if (nodeMode())
            return nodeExe_;
        return std::wstring(CDP_HOST) + L":" + std::to_wstring(cdpPort_);
    }

    DWORD getProcessId() const
    {
        if (mark_.empty())
            return 0;
        return nodeMode() ? nodePid_ : static_cast<DWORD>(cdpPort_);
    }

    // ============================================================
    // What the page says
    // ============================================================
    // A cheat whose script leaves something running in the page - a timer that holds a value, a
    // handler the game calls later - can fail after executeCheat() has answered. That code catches the
    // error and hands it to reportFailure(), and TrainerApp shows it under "A cheat stopped working.",
    // as it does for a payload's held cheat: the scripts a cdp trainer leaves in the page are its
    // payload.

    /// What the page reported after a call answered: the same shape as TrainerBase::PayloadEvent,
    /// which TrainerApp reads both as. A page reports only failures, and none belongs to one click.
    struct PayloadEvent
    {
        bool failure;
        uint64_t origin;
        std::string text;
    };

    /// The failures the page has reported since the last call, oldest first. Only over the connection
    /// already open: a poll this frequent must never wait on finding the page again, which
    /// isProcessRunning() does once a second.
    std::vector<PayloadEvent> takePayloadEvents()
    {
        std::vector<PayloadEvent> events;
        if (mark_.empty() || !wsHandle_)
            return events;

        std::string reported;
        if (!pageEvaluate(cachedWsPath_, takeFailuresScript(), &reported) || reported.empty() ||
            reported.rfind("fail", 0) == 0)
            return events;

        const json texts = json::parse(reported, nullptr, false);
        if (texts.is_array())
            for (const json &text : texts)
                if (text.is_string())
                    events.push_back({true, 0, text.get<std::string>()});
        return events;
    }

    // ============================================================
    // Game Launching
    // ============================================================

    /// Starts the game with its DevTools port open, or takes the game already answering on the port
    /// it was last started with. False, with the reason on stderr, when it cannot be started.
    bool launchGame()
    {
        if (gamePath.empty() && needsGamePath())
        {
            std::cerr << "[!] No game path is set.\n";
            return false;
        }

        if (nodeMode())
            return launchNodeGame();

        if (portListening() && checkCDP())
        {
            portIsGame_ = true;
            saveSettings();
            return true;
        }

        // Nothing answers on the old port, so whatever the trainer held there is gone.
        if (!mark_.empty())
            detach();
        wsDisconnect();
        cachedWsPath_.clear();
        cdpPort_ = findFreePort(9222);

        std::string workDir;
        if (!gamePath.empty())
        {
            workDir = gamePath;
            size_t lastSlash = workDir.find_last_of("\\/");
            if (lastSlash != std::string::npos)
                workDir = workDir.substr(0, lastSlash);
        }

        STARTUPINFOA si = {};
        PROCESS_INFORMATION pi = {};
        si.cb = sizeof(si);

        // Never hand our token to the game; WebView2 also ignores the env var for elevated hosts.
        const bool elevated = isElevated();
        bool ok = false;
        std::string target;

        if (launchMethod_ == CDPLaunchMethod::WebView2EnvVar)
        {
            std::string envVal = "--remote-debugging-port=" + std::to_string(cdpPort_);
            SetEnvironmentVariableA("WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS", envVal.c_str());

            target = gamePath;
            if (elevated)
                ok = launchAsShellUser(gamePath, std::string(), workDir);
            else
                ok = CreateProcessA(gamePath.c_str(), nullptr, nullptr, nullptr, FALSE, CREATE_NEW_PROCESS_GROUP, nullptr, workDir.c_str(), &si, &pi);
        }
        else if (launchMethod_ == CDPLaunchMethod::CommandLineArg)
        {
            std::string cmdLine = "\"" + gamePath + "\" --remote-debugging-port=" + std::to_string(cdpPort_);

            target = gamePath;
            if (elevated)
                ok = launchAsShellUser(gamePath, cmdLine, workDir);
            else
                ok = CreateProcessA(nullptr, cmdLine.data(), nullptr, nullptr, FALSE, CREATE_NEW_PROCESS_GROUP, nullptr, workDir.c_str(), &si, &pi);
        }
        else // CDPLaunchMethod::SteamLaunchUrl
        {
            std::string url = "steam://run/" + steamAppId_ + "//--remote-debugging-port=" + std::to_string(cdpPort_) + "/";

            // The port rides in the URL, so Explorer relaying is enough to shed elevation here.
            target = url;
            if (elevated)
                ok = launchViaShell(url);
            else
                ok = ((UINT_PTR)ShellExecuteA(nullptr, "open", url.c_str(), nullptr, nullptr, SW_HIDE) > 32);
        }

        if (!ok)
        {
            std::cerr << "[!] Could not start " << target << " (error " << GetLastError() << ").\n";
            return false;
        }

        if (pi.hProcess)
        {
            CloseHandle(pi.hProcess);
            CloseHandle(pi.hThread);
        }
        portIsGame_ = true;
        saveSettings();
        return true;
    }

    /// Whether launchGame() starts the game from gamePath; a Steam launch needs no path.
    bool needsGamePath() const
    {
        if (nodeMode())
            return steamAppId_.empty();
        return launchMethod_ != CDPLaunchMethod::SteamLaunchUrl;
    }

    // ============================================================
    // Settings Persistence
    // ============================================================

    /// Remembers the game path and the port, so the next run reattaches to a game still running.
    void saveSettings()
    {
        std::string path = getSettingsFilePath();
        json settings;

        std::ifstream ifile(path);
        if (ifile.is_open())
        {
            try
            {
                ifile >> settings;
            }
            catch (...)
            {
            }
            ifile.close();
        }
        else
        {
            std::filesystem::create_directories(std::filesystem::path(path).parent_path());
        }

        settings["game_path"] = gamePath;
        settings["cdp_port"] = cdpPort_;

        std::ofstream ofile(path);
        ofile << settings.dump(4);
    }

protected:
    /// For a game that shows more than one page - a launcher, cloud or settings window beside its
    /// own - a script that is true only in the game's page, such as "typeof cc === 'object'". The
    /// trainer then attaches to, marks and runs its cheats in no other page. Set it in the trainer's
    /// constructor.
    void setGamePageTest(const std::string &test)
    {
        gamePageTest_ = test;
    }

    /// With CDPLaunchMethod::NodeInspector: the game's exe, such as L"Game.exe". Its main process -
    /// the copy not started by another copy - is the one the trainer opens the inspector in.
    void setNodeProcessName(const std::wstring &exe)
    {
        nodeExe_ = exe;
    }

    /// Finds every object whose prototype is what prototypeExpression gives - a WebAssembly
    /// prototype, a game class's - in the game's page and stores them there as an array under
    /// globalThis[globalName], through DevTools' Runtime.queryObjects. For objects nothing in the
    /// page names, such as the WebAssembly instance a player keeps inside its module. The expression
    /// is evaluated in the game's page itself (its frame, with a game page test), so it names that
    /// realm's prototype. Returns how many it found; -1 when it could not ask, with the reason on
    /// stderr.
    int collectObjects(const std::string &prototypeExpression, const std::string &globalName)
    {
        std::string found;
        if (nodeMode())
        {
            if (cachedWsPath_.empty() && !discoverPageWsPath(cachedWsPath_))
            {
                std::cerr << "[!] The game's inspector did not answer.\n";
                return -1;
            }
            const std::string call = relayCall("collect", json(gamePageTest_).dump() + "," + json(prototypeExpression).dump() + "," + json(globalName).dump());
            if (!wsEvaluate(cachedWsPath_, call, &found, true))
            {
                std::cerr << "[!] Lost the connection to the game's inspector.\n";
                return -1;
            }
        }
        else
        {
            if (cachedWsPath_.empty() && !discoverPageWsPath(cachedWsPath_))
            {
                std::cerr << "[!] The game's page did not answer on port " << cdpPort_ << ".\n";
                return -1;
            }
            json prototype, objects, stored;
            if (!wsCommand(cachedWsPath_, "Runtime.evaluate", {{"expression", prototypeExpression}}, prototype) ||
                !prototype.contains("result") || !prototype["result"].contains("objectId"))
            {
                std::cerr << "[!] " << prototypeExpression << " is not an object in the game's page.\n";
                return -1;
            }
            if (!wsCommand(cachedWsPath_, "Runtime.queryObjects", {{"prototypeObjectId", prototype["result"]["objectId"]}}, objects) ||
                !objects.contains("objects") ||
                !wsCommand(cachedWsPath_, "Runtime.callFunctionOn",
                           {{"objectId", objects["objects"]["objectId"]},
                            {"returnByValue", true},
                            {"functionDeclaration", "function(){globalThis[" + json(globalName).dump() + "]=Array.from(this);return String(this.length);}"}},
                           stored) ||
                !stored.contains("result") || !stored["result"].contains("value"))
            {
                std::cerr << "[!] DevTools could not list the objects of " << prototypeExpression << ".\n";
                return -1;
            }
            found = stored["result"]["value"].get<std::string>();
        }
        if (found == NODE_NO_PAGE)
        {
            std::cerr << "[!] The game's page is not open yet.\n";
            return -1;
        }
        if (found.rfind("fail", 0) == 0)
        {
            std::cerr << "[!] " << found << "\n";
            return -1;
        }
        return std::atoi(found.c_str());
    }

    /// Lets go of the page instance: what the cheats set up in it went with it. A trainer that
    /// keeps per-instance state of its own overrides it, drops that state, and calls on to the base.
    virtual void detach()
    {
        mark_.clear();
    }

    /// Runs a cheat's script in the game's page and passes its answer on. The script returns
    /// 'fail: <reason>' to refuse - a translations.json key for a refusal it predicts - and anything
    /// else for success, which *data receives; a throw is a refusal with the error's message. A
    /// script that could not run at all leaves message empty and its reason on stderr. What the
    /// script leaves running reports its failures through reportFailure().
    bool executeCheat(const std::string &script, std::string &message, std::string *data = nullptr)
    {
        message.clear();
        std::string result;
        if (!evaluate(installFailuresScript() + "try{" + script + "}catch(_e){'fail: '+_e.message}", result))
            return false;
        return answer(result, message, data);
    }

    /// With CDPLaunchMethod::NodeInspector: runs a cheat's script in the game's main process, for game
    /// logic that lives there rather than in the page - Node, with Electron's and the game's modules
    /// through process.mainModule. It answers as executeCheat()'s script does, and may end in a
    /// promise, which is awaited. What it changes there outlives the page, so a page reload does not
    /// take it back: the trainer does, in its detach() and its destructor.
    bool executeMainCheat(const std::string &script, std::string &message, std::string *data = nullptr)
    {
        message.clear();
        if (!nodeMode())
        {
            std::cerr << "[!] executeMainCheat() needs CDPLaunchMethod::NodeInspector.\n";
            return false;
        }
        const std::string expression = "try{" + script + "}catch(_e){'fail: '+_e.message}";
        std::string result;
        bool ok = (!cachedWsPath_.empty() || discoverPageWsPath(cachedWsPath_)) &&
                  wsEvaluate(cachedWsPath_, expression, &result, true);
        if (!ok)
        {
            wsDisconnect();
            cachedWsPath_.clear();
            ok = discoverPageWsPath(cachedWsPath_) && wsEvaluate(cachedWsPath_, expression, &result, true);
        }
        if (!ok)
        {
            std::cerr << "[!] Lost the connection to the game's inspector.\n";
            return false;
        }
        return answer(result, message, data);
    }

    /// The statement that code a script leaves running - a timer, a handler - runs to report error,
    /// a caught exception or a reason string of its own: `} catch (e) { " + reportFailure("e") + " }`.
    /// The trainer hears of each different message once for the page.
    std::string reportFailure(const std::string &error) const
    {
        return "globalThis['" + failuresKey() + "'].report(" + error + ");";
    }

private:
    /// A cheat script's answer: 'fail: <reason>' (or a bare 'fail…') refuses with the reason in
    /// message; anything else succeeds, and *data receives it.
    static bool answer(const std::string &result, std::string &message, std::string *data)
    {
        if (result.rfind("fail", 0) == 0)
        {
            message = result.rfind("fail: ", 0) == 0 ? result.substr(6) : result;
            return false;
        }
        if (data)
            *data = result;
        return true;
    }

    void loadSettings()
    {
        std::string path = getSettingsFilePath();
        std::ifstream file(path);
        if (!file.is_open())
            return;

        try
        {
            json settings;
            file >> settings;

            if (settings.contains("game_path"))
                gamePath = settings["game_path"].get<std::string>();
            if (settings.contains("cdp_port"))
                cdpPort_ = settings["cdp_port"].get<int>();
        }
        catch (...)
        {
        }
    }

    /// Evaluates expression in the game's page, reconnecting once if the connection dropped. False,
    /// with the reason on stderr, when the page cannot be reached.
    bool evaluate(const std::string &expression, std::string &result)
    {
        if (cachedWsPath_.empty() && !discoverPageWsPath(cachedWsPath_))
        {
            if (nodeMode())
                std::cerr << "[!] The game's inspector did not answer on port " << cdpPort_ << ".\n";
            else
                std::cerr << "[!] The game's page did not answer on port " << cdpPort_ << ".\n";
            return false;
        }

        bool ok = pageEvaluate(cachedWsPath_, expression, &result);
        if (!ok)
        {
            wsDisconnect();
            cachedWsPath_.clear();
            ok = discoverPageWsPath(cachedWsPath_) && pageEvaluate(cachedWsPath_, expression, &result);
        }
        if (!ok)
        {
            std::cerr << "[!] Lost the connection to the game's page on port " << cdpPort_ << ".\n";
            return false;
        }
        if (result == NODE_NO_PAGE)
        {
            std::cerr << "[!] The game's page is not open yet.\n";
            return false;
        }
        return true;
    }

    /// Evaluates expression in the game's page over the connection to wsPath: directly, or with the
    /// Node inspector through the relay in the game's main process.
    bool pageEvaluate(const std::string &wsPath, const std::string &expression, std::string *result)
    {
        if (!nodeMode())
            return wsEvaluate(wsPath, expression, result);
        return wsEvaluate(wsPath, relayCall("run", json(gamePageTest_).dump() + "," + json(expression).dump()), result, true);
    }

    bool nodeMode() const { return launchMethod_ == CDPLaunchMethod::NodeInspector; }

    // ============================================================
    // The Node inspector (CDPLaunchMethod::NodeInspector)
    // ============================================================

    static constexpr int NODE_INSPECTOR_PORT = 9229; // Node's default; _debugProcess cannot choose another
    static constexpr const char *NODE_NO_PAGE = "__gcm_no_page__";

    /// The game's main process: a copy of nodeExe_ that no other copy started (the rest are its
    /// renderers and helpers). 0 when the game is not running.
    DWORD findNodeProcess() const
    {
        if (nodeExe_.empty())
            return 0;
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (snap == INVALID_HANDLE_VALUE)
            return 0;
        std::vector<std::pair<DWORD, DWORD>> copies; // pid, parent pid
        PROCESSENTRY32W entry = {};
        entry.dwSize = sizeof(entry);
        for (BOOL more = Process32FirstW(snap, &entry); more; more = Process32NextW(snap, &entry))
            if (_wcsicmp(entry.szExeFile, nodeExe_.c_str()) == 0)
                copies.emplace_back(entry.th32ProcessID, entry.th32ParentProcessID);
        CloseHandle(snap);
        for (const auto &[pid, parent] : copies)
        {
            bool startedByCopy = false;
            for (const auto &other : copies)
                startedByCopy |= other.first == parent;
            if (!startedByCopy)
                return pid;
        }
        return 0;
    }

    /// Opens the Node inspector in the game's main process, as process._debugProcess(pid) does: Node
    /// keeps the address of its debug handler in a file mapping named after the process, and a thread
    /// started at that address opens the inspector. Asks each process once.
    void openNodeInspector()
    {
        const DWORD pid = findNodeProcess();
        if (pid == 0 || pid == nodeAsked_)
            return;
        nodeAsked_ = pid;

        const std::wstring mappingName = L"node-debug-handler-" + std::to_wstring(pid);
        HANDLE mapping = OpenFileMappingW(FILE_MAP_READ, FALSE, mappingName.c_str());
        if (!mapping)
        {
            std::cerr << "[!] The game's process has no Node debug handler (error " << GetLastError() << ").\n";
            return;
        }
        auto *handler = static_cast<LPTHREAD_START_ROUTINE *>(MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, sizeof(LPTHREAD_START_ROUTINE)));
        HANDLE process = OpenProcess(PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION | PROCESS_VM_OPERATION | PROCESS_VM_WRITE | PROCESS_VM_READ, FALSE, pid);
        if (!handler || !process)
            std::cerr << "[!] The game is running, but the trainer could not open it (error " << GetLastError()
                      << "). Running the trainer as administrator may help.\n";
        else
        {
            HANDLE thread = CreateRemoteThread(process, nullptr, 0, *handler, nullptr, 0, nullptr);
            if (!thread)
                std::cerr << "[!] Could not open the game's inspector (error " << GetLastError() << ").\n";
            else
            {
                WaitForSingleObject(thread, 2000);
                CloseHandle(thread);
            }
        }
        if (process)
            CloseHandle(process);
        if (handler)
            UnmapViewOfFile(handler);
        CloseHandle(mapping);
    }

    /// Starts the game as usual, or takes it if it runs: the inspector opens once it is up.
    bool launchNodeGame()
    {
        if (findNodeProcess() != 0)
            return true;

        bool ok = false;
        std::string target;
        if (!steamAppId_.empty())
        {
            target = "steam://run/" + steamAppId_;
            ok = isElevated() ? launchViaShell(target) : ((UINT_PTR)ShellExecuteA(nullptr, "open", target.c_str(), nullptr, nullptr, SW_HIDE) > 32);
        }
        else
        {
            target = gamePath;
            std::string workDir = gamePath.substr(0, gamePath.find_last_of("\\/") == std::string::npos ? 0 : gamePath.find_last_of("\\/"));
            if (isElevated())
                ok = launchAsShellUser(gamePath, std::string(), workDir);
            else
            {
                STARTUPINFOA si = {};
                si.cb = sizeof(si);
                PROCESS_INFORMATION pi = {};
                ok = CreateProcessA(gamePath.c_str(), nullptr, nullptr, nullptr, FALSE, CREATE_NEW_PROCESS_GROUP, nullptr, workDir.empty() ? nullptr : workDir.c_str(), &si, &pi);
                if (ok)
                {
                    CloseHandle(pi.hProcess);
                    CloseHandle(pi.hThread);
                }
            }
        }
        if (!ok)
        {
            std::cerr << "[!] Could not start " << target << " (error " << GetLastError() << ").\n";
            return false;
        }
        saveSettings();
        return true;
    }

    /// An expression for the inspector: calls method on the relay the trainer keeps in the game's main
    /// process - put there by the first call of each run of the game - with args, a JSON list without
    /// its brackets.
    std::string relayCall(const std::string &method, const std::string &args) const
    {
        return "(async () => (globalThis['__gcm_" + settingsKey_ + "_relay'] ??= (" + relayScript() + ")())." + method + "(" + args + "))()";
    }

    /// The relay. run(test, script) runs script in the first frame of any window where the game page
    /// test holds, and answers as Runtime.evaluate with returnByValue would; collect(test, prototype,
    /// name) does what collectObjects() does, through the window's own DevTools session, which it
    /// attaches for the call and leaves again.
    static const char *relayScript()
    {
        return R"JS(() => {
  const { webContents } = process.mainModule.require('electron');
  const browserPage = /^(devtools|chrome|chrome-extension|edge):/;
  const r = { frame: null };
  const usable = f => { try { return !!f && !f.detached && !browserPage.test(f.url); } catch (e) { return false; } };
  const holds = (f, t) => f.executeJavaScript(t ? '!!(' + t + ')' : 'true').then(v => v === true, () => false);
  r.find = async t => {
    if (usable(r.frame) && await holds(r.frame, t)) return r.frame;
    r.frame = null;
    for (const wc of webContents.getAllWebContents()) {
      let frames = [];
      try { if (!wc.isDestroyed()) frames = wc.mainFrame.framesInSubtree; } catch (e) {}
      for (const f of frames) if (usable(f) && await holds(f, t)) return (r.frame = f);
    }
    return null;
  };
  r.run = async (t, script) => {
    const f = await r.find(t);
    if (!f) return '__gcm_no_page__';
    let v;
    try { v = await f.executeJavaScript(script); } catch (e) { return 'fail: ' + ((e && e.message) || e); }
    return v === undefined ? '' : typeof v === 'string' ? v : JSON.stringify(v);
  };
  r.collect = async (t, prototype, name) => {
    const f = await r.find(t);
    if (!f) return '__gcm_no_page__';
    const dbg = webContents.fromFrame(f).debugger, mine = !dbg.isAttached(), contexts = [];
    const heard = (_e, method, params) => {
      if (method === 'Runtime.executionContextCreated' && params.context.auxData && params.context.auxData.isDefault) contexts.push(params.context.id);
    };
    dbg.on('message', heard);
    try {
      if (mine) dbg.attach('1.3');
      await dbg.sendCommand('Runtime.enable');
      await new Promise(done => setTimeout(done, 100));
      for (const id of contexts) {
        const test = await dbg.sendCommand('Runtime.evaluate', { expression: t ? '!!(' + t + ')' : 'true', contextId: id, returnByValue: true });
        if (!test.result || test.result.value !== true) continue;
        const p = await dbg.sendCommand('Runtime.evaluate', { expression: prototype, contextId: id });
        if (!p.result || !p.result.objectId) return 'fail: ' + prototype + ' is not an object in the game page';
        const q = await dbg.sendCommand('Runtime.queryObjects', { prototypeObjectId: p.result.objectId });
        const n = await dbg.sendCommand('Runtime.callFunctionOn', { objectId: q.objects.objectId, returnByValue: true,
          functionDeclaration: 'function () { globalThis[' + JSON.stringify(name) + '] = Array.from(this); return String(this.length); }' });
        return n.result.value;
      }
      return 'fail: the game page has no script context';
    } catch (e) {
      return 'fail: ' + ((e && e.message) || e);
    } finally {
      dbg.removeListener('message', heard);
      if (mine) { try { await dbg.sendCommand('Runtime.disable'); } catch (e) {} try { dbg.detach(); } catch (e) {} }
    }
  };
  return r;
})JS";
    }

    /// The global the trainer marks its page with - one per trainer, so two never take each other's.
    std::string markKey() const
    {
        return "__gcm_" + settingsKey_;
    }

    /// The script that reads the page's mark, empty when it has none.
    std::string markScript() const
    {
        return "String(globalThis['" + markKey() + "'] ?? '')";
    }

    /// The page's mark, empty when it has none. False when the page cannot be reached.
    bool readMark(std::string &mark)
    {
        return evaluate(markScript(), mark) && mark.rfind("fail", 0) != 0;
    }

    /// The global holding the page's half of reportFailure(): the messages reported and not yet
    /// taken, and every message reported so far, so each is reported once.
    std::string failuresKey() const
    {
        return "__gcm_" + settingsKey_ + "_failures";
    }

    /// Puts that global in the page unless it is there. executeCheat() runs it before every script,
    /// so code a script leaves running can count on it, a reloaded page included.
    std::string installFailuresScript() const
    {
        return "globalThis['" + failuresKey() + "']??={queue:[],seen:new Set(),report(e){"
               "const t=String((e&&e.message)||e);"
               "if(!this.seen.has(t)){this.seen.add(t);this.queue.push(t);}}};";
    }

    /// Takes what was reported since the last time: a JSON array of messages, or '' for none.
    std::string takeFailuresScript() const
    {
        return "(()=>{const f=globalThis['" + failuresKey() + "'];"
               "return f&&f.queue.length?JSON.stringify(f.queue.splice(0)):'';})()";
    }

    std::string settingsKey_;
    CDPLaunchMethod launchMethod_;
    std::string steamAppId_;
    std::string gamePageTest_; // setGamePageTest(); empty when any page will do
    int cdpPort_ = 9222;
    bool portIsGame_ = false; // Launch Game started or found the game on cdpPort_, or its page had the mark
    std::string mark_;        // the mark of the page attached to; empty while there is none
    unsigned instance_ = 0;   // counts the pages attached to, for getGameInstance()
    std::string cachedWsPath_;
    std::wstring nodeExe_;    // setNodeProcessName()
    DWORD nodePid_ = 0;       // the game's main process, once its inspector answered
    DWORD nodeAsked_ = 0;     // the process openNodeInspector() last asked

    // Persistent WebSocket connection handles
    HINTERNET wsSession_ = nullptr;
    HINTERNET wsConnect_ = nullptr;
    HINTERNET wsHandle_ = nullptr;
    int nextMsgId_ = 1;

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

    std::string getSettingsFilePath()
    {
        PWSTR appdata = nullptr;
        SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &appdata);
        std::filesystem::path dir(appdata);
        CoTaskMemFree(appdata);
        return (dir / "GCM Settings" / (settingsKey_ + ".json")).string();
    }

    /// True when this process holds an elevated (administrator) token.
    static bool isElevated()
    {
        HANDLE token = nullptr;
        if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
            return false;

        TOKEN_ELEVATION elevation = {};
        DWORD returned = 0;
        bool elevated = GetTokenInformation(token, TokenElevation, &elevation, sizeof(elevation), &returned) && elevation.TokenIsElevated;
        CloseHandle(token);
        return elevated;
    }

    /// Duplicate the desktop shell's token, at the logged-on user's level. Caller owns it.
    static HANDLE getShellUserToken()
    {
        HWND shell = GetShellWindow();
        if (!shell)
            return nullptr;

        DWORD shellPid = 0;
        GetWindowThreadProcessId(shell, &shellPid);
        if (!shellPid)
            return nullptr;

        HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, shellPid);
        if (!process)
            return nullptr;

        HANDLE shellToken = nullptr;
        BOOL opened = OpenProcessToken(process, TOKEN_DUPLICATE, &shellToken);
        CloseHandle(process);
        if (!opened)
            return nullptr;

        HANDLE primary = nullptr;
        BOOL duplicated = DuplicateTokenEx(shellToken, TOKEN_QUERY | TOKEN_DUPLICATE | TOKEN_ASSIGN_PRIMARY | TOKEN_ADJUST_DEFAULT | TOKEN_ADJUST_SESSIONID, nullptr, SecurityImpersonation, TokenPrimary, &primary);
        CloseHandle(shellToken);

        return duplicated ? primary : nullptr;
    }

    /// Launch with the desktop user's token, as the user would have. Empty commandLine runs appPath bare.
    bool launchAsShellUser(const std::string &appPath, const std::string &commandLine, const std::string &workDir)
    {
        HANDLE token = getShellUserToken();
        if (!token)
            return false;

        std::wstring appW = utf8ToWide(appPath);
        std::wstring dirW = utf8ToWide(workDir);
        std::wstring cmdW = commandLine.empty() ? (L"\"" + appW + L"\"") : utf8ToWide(commandLine);

        // Ours, not the target user's — a null block would drop the port variable set above.
        LPWCH environment = GetEnvironmentStringsW();

        STARTUPINFOW si = {};
        si.cb = sizeof(si);
        PROCESS_INFORMATION pi = {};

        BOOL created = CreateProcessWithTokenW(token, 0, appW.c_str(), &cmdW[0], CREATE_UNICODE_ENVIRONMENT | CREATE_NEW_PROCESS_GROUP, environment, dirW.empty() ? nullptr : dirW.c_str(), &si, &pi);

        if (environment)
            FreeEnvironmentStringsW(environment);
        CloseHandle(token);

        if (!created)
            return false;

        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
        return true;
    }

    /// Open via Explorer, as a double-click would. Explorer supplies the environment, not us.
    bool launchViaShell(const std::string &target)
    {
        std::wstring cmdW = L"explorer.exe \"" + utf8ToWide(target) + L"\"";

        STARTUPINFOW si = {};
        si.cb = sizeof(si);
        PROCESS_INFORMATION pi = {};

        if (!CreateProcessW(nullptr, &cmdW[0], nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi))
            return false;

        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
        return true;
    }

    static std::wstring utf8ToWide(const std::string &text)
    {
        if (text.empty())
            return std::wstring();

        int needed = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), (int)text.size(), nullptr, 0);
        std::wstring wide(needed, L'\0');
        MultiByteToWideChar(CP_UTF8, 0, text.c_str(), (int)text.size(), &wide[0], needed);
        return wide;
    }

    int findFreePort(int startPort)
    {
        // Nothing else here touches Winsock, so socket() would fail with WSANOTINITIALISED.
        WSADATA wsaData = {};
        bool wsaOk = (WSAStartup(MAKEWORD(2, 2), &wsaData) == 0);
        if (!wsaOk)
            return startPort;

        int chosen = startPort;
        for (int port = startPort; port < startPort + 100; ++port)
        {
            SOCKET sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
            if (sock == INVALID_SOCKET)
                continue;

            sockaddr_in addr = {};
            addr.sin_family = AF_INET;
            addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            addr.sin_port = htons((u_short)port);

            int result = bind(sock, (sockaddr *)&addr, sizeof(addr));
            closesocket(sock);

            if (result == 0)
            {
                chosen = port;
                break;
            }
        }

        WSACleanup();
        return chosen;
    }

    // ============================================================
    // CDP HTTP / WebSocket Implementation
    // ============================================================

    /// Whether anything listens on the DevTools port, from the system's table of listening sockets.
    /// It costs nothing either way, where connecting to a port nobody listens on takes a second or
    /// more, since Windows retries a refused connection - which would stall every poll while the
    /// game is not running.
    bool portListening() const
    {
        std::vector<BYTE> buffer;
        ULONG size = 0;
        DWORD result = ERROR_INSUFFICIENT_BUFFER;
        for (int attempt = 0; attempt < 3 && result == ERROR_INSUFFICIENT_BUFFER; ++attempt) // the table can grow between calls
        {
            buffer.resize(size);
            result = GetExtendedTcpTable(buffer.empty() ? nullptr : buffer.data(), &size, FALSE, AF_INET, TCP_TABLE_BASIC_LISTENER, 0);
        }
        if (result != NO_ERROR)
            return false;

        const auto *table = reinterpret_cast<const MIB_TCPTABLE *>(buffer.data());
        for (DWORD i = 0; i < table->dwNumEntries; ++i)
            if (ntohs(static_cast<u_short>(table->table[i].dwLocalPort)) == cdpPort_)
                return true;
        return false;
    }

    bool checkCDP()
    {
        HINTERNET hSession = WinHttpOpen(L"CDPTrainer", WINHTTP_ACCESS_TYPE_NO_PROXY, NULL, NULL, 0);
        if (!hSession)
            return false;

        DWORD connectTimeout = 500;
        DWORD ioTimeout = 1000;
        DWORD connectRetries = 1; // WinHTTP otherwise retries a refused connect, stalling the UI ~2s
        WinHttpSetOption(hSession, WINHTTP_OPTION_CONNECT_RETRIES, &connectRetries, sizeof(connectRetries));
        WinHttpSetOption(hSession, WINHTTP_OPTION_CONNECT_TIMEOUT, &connectTimeout, sizeof(connectTimeout));
        WinHttpSetOption(hSession, WINHTTP_OPTION_RECEIVE_TIMEOUT, &ioTimeout, sizeof(ioTimeout));
        WinHttpSetOption(hSession, WINHTTP_OPTION_SEND_TIMEOUT, &ioTimeout, sizeof(ioTimeout));

        HINTERNET hConnect = WinHttpConnect(hSession, CDP_HOST, (INTERNET_PORT)cdpPort_, 0);
        if (!hConnect)
        {
            WinHttpCloseHandle(hSession);
            return false;
        }

        HINTERNET hRequest = WinHttpOpenRequest(hConnect, L"GET", L"/json/version",
                                                NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, 0);
        if (!hRequest)
        {
            WinHttpCloseHandle(hConnect);
            WinHttpCloseHandle(hSession);
            return false;
        }

        bool ok = false;
        if (WinHttpSendRequest(hRequest, NULL, 0, NULL, 0, 0, 0) &&
            WinHttpReceiveResponse(hRequest, NULL))
        {
            DWORD statusCode = 0;
            DWORD sz = sizeof(statusCode);
            WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                NULL, &statusCode, &sz, NULL);
            ok = (statusCode == 200);
        }

        WinHttpCloseHandle(hRequest);
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        return ok;
    }

    std::string httpGet(const wchar_t *path)
    {
        HINTERNET hSession = WinHttpOpen(L"CDPTrainer", WINHTTP_ACCESS_TYPE_NO_PROXY, NULL, NULL, 0);
        if (!hSession)
            return "";

        DWORD timeout = 2000;
        DWORD connectRetries = 1; // as in checkCDP()
        WinHttpSetOption(hSession, WINHTTP_OPTION_CONNECT_RETRIES, &connectRetries, sizeof(connectRetries));
        WinHttpSetOption(hSession, WINHTTP_OPTION_CONNECT_TIMEOUT, &timeout, sizeof(timeout));
        WinHttpSetOption(hSession, WINHTTP_OPTION_RECEIVE_TIMEOUT, &timeout, sizeof(timeout));
        WinHttpSetOption(hSession, WINHTTP_OPTION_SEND_TIMEOUT, &timeout, sizeof(timeout));

        HINTERNET hConnect = WinHttpConnect(hSession, CDP_HOST, (INTERNET_PORT)cdpPort_, 0);
        if (!hConnect)
        {
            WinHttpCloseHandle(hSession);
            return "";
        }

        HINTERNET hRequest = WinHttpOpenRequest(hConnect, L"GET", path,
                                                NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, 0);
        if (!hRequest)
        {
            WinHttpCloseHandle(hConnect);
            WinHttpCloseHandle(hSession);
            return "";
        }

        std::string body;
        if (WinHttpSendRequest(hRequest, NULL, 0, NULL, 0, 0, 0) &&
            WinHttpReceiveResponse(hRequest, NULL))
        {
            DWORD avail = 0;
            while (WinHttpQueryDataAvailable(hRequest, &avail) && avail > 0)
            {
                std::vector<char> buf(avail);
                DWORD bytesRead = 0;
                WinHttpReadData(hRequest, buf.data(), avail, &bytesRead);
                body.append(buf.data(), bytesRead);
            }
        }

        WinHttpCloseHandle(hRequest);
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        return body;
    }

    /// The game's page. A game can show more than one - a splash, a hidden helper window, a cloud or
    /// launcher window - and DevTools lists the most recently active first, so the first page is not
    /// always the same one. With a game page test (setGamePageTest()) only the pages it holds for
    /// count. Of those, the page with this trainer's mark wins: the one attached to, or for a reopened
    /// trainer the one its last run marked. Otherwise the first of them - with a test, none until the
    /// game's page has loaded; without one, the first page that is not the browser's own. The
    /// connection stays open to a page found by its mark.
    bool discoverPageWsPath(std::string &outPath)
    {
        if (!portListening())
            return false;
        const json targets = json::parse(httpGet(L"/json"), nullptr, false);
        if (targets.is_discarded() || !targets.is_array())
            return false;

        // With the Node inspector: the target is the game's main process, when the port is its and
        // not another Node program's.
        if (nodeMode())
        {
            const DWORD pid = findNodeProcess();
            for (const auto &target : targets)
            {
                const std::string wsUrl = target.value("webSocketDebuggerUrl", "");
                const size_t hostStart = wsUrl.find("//");
                const size_t pathStart = hostStart == std::string::npos ? std::string::npos : wsUrl.find('/', hostStart + 2);
                if (target.value("type", "") != "node" || pathStart == std::string::npos)
                    continue;
                std::string answer;
                wsDisconnect();
                if (pid != 0 && wsEvaluate(wsUrl.substr(pathStart), "String(process.pid)", &answer) && answer == std::to_string(pid))
                {
                    outPath = wsUrl.substr(pathStart);
                    nodePid_ = pid;
                    portIsGame_ = true;
                    return true;
                }
            }
            wsDisconnect();
            std::cerr << "[!] Port " << cdpPort_ << " belongs to another program's inspector, not the game's.\n";
            return false;
        }

        std::vector<std::string> pages;
        for (const auto &target : targets)
        {
            const std::string wsUrl = target.value("webSocketDebuggerUrl", "");
            if (target.value("type", "") != "page" || wsUrl.empty() || isBrowserPage(target.value("url", "")))
                continue;
            const size_t hostStart = wsUrl.find("//");
            const size_t pathStart = hostStart == std::string::npos ? std::string::npos : wsUrl.find('/', hostStart + 2);
            if (pathStart != std::string::npos)
                pages.push_back(wsUrl.substr(pathStart));
        }
        if (pages.empty())
            return false;
        if (pages.size() == 1 && gamePageTest_.empty())
        {
            outPath = pages.front();
            return true;
        }

        // Each page answers with its mark, or '!' when the test says it is not the game's page.
        const std::string probe = gamePageTest_.empty()
                                      ? markScript()
                                      : "((" + gamePageTest_ + ") ? " + markScript() + " : '!')";
        std::string firstGamePage;
        for (const std::string &page : pages)
        {
            std::string mark;
            wsDisconnect(); // wsEvaluate() talks to whichever page is connected
            if (!wsEvaluate(page, probe, &mark) || mark == "!" || mark.rfind("fail", 0) == 0)
                continue;
            if (!mark.empty() && (mark_.empty() || mark == mark_))
            {
                outPath = page;
                return true;
            }
            if (firstGamePage.empty())
                firstGamePage = page;
        }
        wsDisconnect();

        if (gamePageTest_.empty())
            firstGamePage = pages.front();
        if (firstGamePage.empty())
            return false;
        outPath = firstGamePage;
        return true;
    }

    /// A page of the browser itself - its DevTools, settings, dialogs or extensions - never the game's.
    static bool isBrowserPage(const std::string &url)
    {
        for (const char *scheme : {"devtools://", "chrome://", "edge://", "chrome-extension://", "extension://"})
            if (url.rfind(scheme, 0) == 0)
                return true;
        return false;
    }

    /// Runtime.evaluate over the connection to wsPath. awaitPromise for an expression that gives a
    /// promise, such as a call to the Node relay, whose answer is what the promise resolves to.
    bool wsEvaluate(const std::string &wsPath, const std::string &expression, std::string *result, bool awaitPromise = false)
    {
        json response;
        if (!wsCommand(wsPath, "Runtime.evaluate",
                       {{"expression", expression}, {"returnByValue", true}, {"awaitPromise", awaitPromise}}, response))
            return false;
        if (!result)
            return true;

        // An error the script's own try cannot catch - a syntax error, or DevTools refusing the call -
        // is a failure too, not a script that returned nothing.
        result->clear();
        if (response.contains("error"))
        {
            *result = "fail: " + response["error"].value("message", std::string("DevTools refused the call."));
        }
        else if (response.contains("exceptionDetails"))
        {
            const json &details = response["exceptionDetails"];
            std::string text = details.value("exception", json::object()).value("description", std::string());
            if (text.empty())
                text = details.value("text", std::string("The script threw."));
            *result = "fail: " + text.substr(0, text.find('\n'));
        }
        else if (response.contains("result") && response["result"].contains("value"))
        {
            const json &value = response["result"]["value"];
            *result = value.is_string() ? value.get<std::string>() : value.dump();
        }
        return true;
    }

    /// Sends one DevTools command over the connection to wsPath and waits for its answer: *result is
    /// the answer's "result", or {"error": ...} when DevTools refused the command. False when the
    /// connection failed.
    bool wsCommand(const std::string &wsPath, const std::string &method, const json &params, json &result)
    {
        if (!wsHandle_ && !wsReconnect(wsPath))
            return false;

        int msgId = nextMsgId_++;
        const std::string msgStr = json{{"id", msgId}, {"method", method}, {"params", params}}.dump();

        DWORD err = WinHttpWebSocketSend(wsHandle_,
                                         WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE,
                                         (PVOID)msgStr.c_str(), (DWORD)msgStr.size());

        if (err != ERROR_SUCCESS)
        {
            wsDisconnect();
            return false;
        }

        for (int attempts = 0; attempts < 50; attempts++)
        {
            std::string response = wsReadMessage(wsHandle_);
            if (response.empty())
            {
                wsDisconnect();
                return false;
            }

            json resp = json::parse(response, nullptr, false);
            if (resp.is_discarded())
                continue;

            if (resp.contains("id") && resp["id"].get<int>() == msgId)
            {
                result = resp.contains("error") ? json{{"error", resp["error"]}} : resp.value("result", json::object());
                return true;
            }
        }

        wsDisconnect();
        return false;
    }

    bool wsReconnect(const std::string &wsPath)
    {
        wsDisconnect();

        wsSession_ = WinHttpOpen(L"CDPTrainer", WINHTTP_ACCESS_TYPE_NO_PROXY, NULL, NULL, 0);
        if (!wsSession_)
            return false;

        DWORD connectTimeout = 2000;
        DWORD sendRecvTimeout = 3000;
        WinHttpSetOption(wsSession_, WINHTTP_OPTION_CONNECT_TIMEOUT, &connectTimeout, sizeof(connectTimeout));
        WinHttpSetOption(wsSession_, WINHTTP_OPTION_RECEIVE_TIMEOUT, &sendRecvTimeout, sizeof(sendRecvTimeout));
        WinHttpSetOption(wsSession_, WINHTTP_OPTION_SEND_TIMEOUT, &sendRecvTimeout, sizeof(sendRecvTimeout));

        wsConnect_ = WinHttpConnect(wsSession_, CDP_HOST, (INTERNET_PORT)cdpPort_, 0);
        if (!wsConnect_)
        {
            wsDisconnect();
            return false;
        }

        std::wstring wPath(wsPath.begin(), wsPath.end());
        HINTERNET hRequest = WinHttpOpenRequest(wsConnect_, L"GET", wPath.c_str(),
                                                NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, 0);
        if (!hRequest)
        {
            wsDisconnect();
            return false;
        }

        WinHttpSetOption(hRequest, WINHTTP_OPTION_UPGRADE_TO_WEB_SOCKET, NULL, 0);

        if (!WinHttpSendRequest(hRequest, WINHTTP_NO_ADDITIONAL_HEADERS, 0, NULL, 0, 0, 0) ||
            !WinHttpReceiveResponse(hRequest, NULL))
        {
            WinHttpCloseHandle(hRequest);
            wsDisconnect();
            return false;
        }

        wsHandle_ = WinHttpWebSocketCompleteUpgrade(hRequest, 0);
        WinHttpCloseHandle(hRequest);

        if (!wsHandle_)
        {
            wsDisconnect();
            return false;
        }

        return true;
    }

    void wsDisconnect()
    {
        if (wsHandle_)
        {
            WinHttpCloseHandle(wsHandle_);
            wsHandle_ = nullptr;
        }
        if (wsConnect_)
        {
            WinHttpCloseHandle(wsConnect_);
            wsConnect_ = nullptr;
        }
        if (wsSession_)
        {
            WinHttpCloseHandle(wsSession_);
            wsSession_ = nullptr;
        }
    }

    std::string wsReadMessage(HINTERNET hWs)
    {
        std::string message;
        char buffer[8192];
        DWORD bytesRead = 0;
        WINHTTP_WEB_SOCKET_BUFFER_TYPE bufferType;

        do
        {
            DWORD err = WinHttpWebSocketReceive(hWs, buffer, sizeof(buffer), &bytesRead, &bufferType);
            if (err != ERROR_SUCCESS)
                return "";

            if (bufferType == WINHTTP_WEB_SOCKET_CLOSE_BUFFER_TYPE)
                return "";

            message.append(buffer, bytesRead);
        } while (bufferType == WINHTTP_WEB_SOCKET_UTF8_FRAGMENT_BUFFER_TYPE ||
                 bufferType == WINHTTP_WEB_SOCKET_BINARY_FRAGMENT_BUFFER_TYPE);

        return message;
    }
};
