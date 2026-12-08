// CDPBase.h
// Base class for trainers targeting web-based desktop games (Tauri/WebView2, Electron, CEF, NW.js).
// Communicates via Chrome DevTools Protocol (CDP) over a persistent WebSocket connection.
// Derived classes implement game-specific cheat functions using executeCheat().
#pragma once

#include <winsock2.h>
#include <Windows.h>
#include <winhttp.h>
#include <iphlpapi.h>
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
    }

    virtual ~CDPBase()
    {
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

    /// What TrainerApp shows for the game: the DevTools address, and the port while attached.
    std::wstring getProcessName() const
    {
        return std::wstring(CDP_HOST) + L":" + std::to_wstring(cdpPort_);
    }

    DWORD getProcessId() const
    {
        return mark_.empty() ? 0 : static_cast<DWORD>(cdpPort_);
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
        if (!wsEvaluate(cachedWsPath_, takeFailuresScript(), &reported) || reported.empty() ||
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
        // SteamLaunchUrl doesn't use gamePath for launching.
        if (gamePath.empty() && launchMethod_ != CDPLaunchMethod::SteamLaunchUrl)
        {
            std::cerr << "[!] No game path is set.\n";
            return false;
        }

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

        if (result.rfind("fail", 0) == 0)
        {
            message = result.rfind("fail: ", 0) == 0 ? result.substr(6) : result;
            return false;
        }
        if (data)
            *data = result;
        return true;
    }

    /// The statement that code a script leaves running - a timer, a handler - runs to report error,
    /// a caught exception or a reason string of its own: `} catch (e) { " + reportFailure("e") + " }`.
    /// The trainer hears of each different message once for the page.
    std::string reportFailure(const std::string &error) const
    {
        return "globalThis['" + failuresKey() + "'].report(" + error + ");";
    }

private:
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
            std::cerr << "[!] The game's page did not answer on port " << cdpPort_ << ".\n";
            return false;
        }

        if (wsEvaluate(cachedWsPath_, expression, &result))
            return true;

        wsDisconnect();
        cachedWsPath_.clear();
        if (discoverPageWsPath(cachedWsPath_) && wsEvaluate(cachedWsPath_, expression, &result))
            return true;

        std::cerr << "[!] Lost the connection to the game's page on port " << cdpPort_ << ".\n";
        return false;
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

    bool wsEvaluate(const std::string &wsPath, const std::string &expression, std::string *result)
    {
        if (!wsHandle_ && !wsReconnect(wsPath))
            return false;

        int msgId = nextMsgId_++;

        json msg = {
            {"id", msgId},
            {"method", "Runtime.evaluate"},
            {"params", {{"expression", expression}, {"returnByValue", true}, {"awaitPromise", false}}}};
        std::string msgStr = msg.dump();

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
                if (!result)
                    return true;

                // An error the script's own try cannot catch - a syntax error, or DevTools refusing
                // the call - is a failure too, not a script that returned nothing.
                const json body = resp.value("result", json::object());
                if (resp.contains("error"))
                {
                    *result = "fail: " + resp["error"].value("message", std::string("DevTools refused the call."));
                }
                else if (body.contains("exceptionDetails"))
                {
                    const json &details = body["exceptionDetails"];
                    std::string text = details.value("exception", json::object()).value("description", std::string());
                    if (text.empty())
                        text = details.value("text", std::string("The script threw."));
                    *result = "fail: " + text.substr(0, text.find('\n'));
                }
                else if (body.contains("result") && body["result"].contains("value"))
                {
                    const json &value = body["result"]["value"];
                    *result = value.is_string() ? value.get<std::string>() : value.dump();
                }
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
