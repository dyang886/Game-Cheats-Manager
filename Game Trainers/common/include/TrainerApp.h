// TrainerApp.h
// The whole trainer window: the language switch, the cover image and process status, the option
// columns and the dispatch from a widget to its handler. A trainer supplies one function; everything
// else about it is declared in its CMakeLists.txt (see cmake/AddTrainer.cmake) and arrives as compile
// definitions.
//
//   #include "TrainerApp.h"
//
//   void register_cheats(TrainerUI &ui)
//   {
//       ui.toggle(
//           "God Mode",
//           [](Trainer &t, bool enable, const Value &, std::string &message)
//           { return t.toggleGodMode(enable, message); }
//       );
//
//       ui.toggle(
//           "Game Speed Multiplier", FloatInput("1", "0.01", "100"),
//           [](Trainer &t, bool enable, const Value &value, std::string &message)
//           { return t.setGameSpeedMultiplier(enable, value.f(), message); },
//           "Restart Level"                              // hover text, behind an info mark
//       );
//
//       ui.apply(
//           "Set Health", IntInput("100", "0", "999999999"),
//           [](Trainer &t, const Value &value, std::string &message)
//           { return t.setHealth(value.i(), message); }
//       );
//
//       // An option with rows of its own is written as a block. The sub-rows are assigned after the
//       // option so they sit under it, and are static because the handler outlives this function.
//       {
//           static SubInput level;
//           static SubToggle every_level;
//
//           ui.apply(
//               "Unlock All Levels",
//               [](Trainer &t, const Value &, std::string &message)
//               { return t.unlockLevels(level.i(), every_level.on(), message); }
//           );
//
//           level = ui.subInput("Which Level", IntInput("1", "1", "99"));
//           every_level = ui.subToggle("Unlock Every Level");
//           ui.subApply("Relock All", handler);   // a second action on the same subject
//       }
//
//       // Under a toggle, the sub-rows are what the handler reads when the toggle is switched on,
//       // so they lock while it is on - as the toggle's own input does. A sub-toggle can start ticked.
//       {
//           static SubToggle first, second;
//
//           ui.toggle(
//               "Auto Pickup Coins",
//               [](Trainer &t, bool enable, const Value &, std::string &message)
//               { return t.toggleCoins(enable, first.on(), second.on(), message); }
//           );
//
//           first = ui.subToggle("Coin 1", true);
//           second = ui.subToggle("Coin 2", true);
//       }
//
//       // A watch reads instead of writes. While it is on, its readings show what the handler
//       // reads back, read again every half second. A reading's text is a translations.json key
//       // and its tone colours it. With no readout names there is one reading, after the label:
//       ui.watch(
//           "Detect Doppelganger",
//           [](Trainer &t, Readings &readings, std::string &message)
//           { return t.readCustomer(readings[0], message); }
//       );
//
//       // Named readouts each get a row of their own under the watch, and are filled in the
//       // order they are named.
//       ui.watch(
//           "Detect Doppelganger", {"At the Counter", "In a Car"},
//           [](Trainer &t, Readings &readings, std::string &message)
//           { return t.readCustomers(readings[0], readings[1], message); }
//       );
//
//       // Toggles that patch the same code cannot be on together. Named once they are declared,
//       // switching one on switches the others off first.
//       ui.exclusive({"Set Exp", "Set Stat Points", "Set Skill Points"});
//
//       ui.column(2);    // everything after this goes to the second column, created by this
//       ui.separator();  // blank row
//   }
//
// Columns fill in reading order, the first until it is full and then the next, with an option and
// its sub-rows kept together - see "main.cpp" in docs/create_trainer.md.
//
// demo/ registers one of every call here against a pretend game, to see them all at once:
// .\build_trainers.ps1 -Demo builds and opens it.
//
// An option or a sub-row input can also carry a lookup table instead of hover text. It opens from a
// list button after the input, and writes the row the user picks into it:
//
//   ui.apply(
//       "Add Plant to Garden", IntInput("0", "0", "39"),
//       handler,
//       InfoTable("Plant List", {"ID", "Name"}, {60, 200}, &Trainer::plantList)
//   );
//
// A label is the option's key everywhere: the text shown, the translations.json entry and the
// handler's identity, so there is no second name-keyed list to keep in step.
//
// What a value means belongs in trainer.h; the option list only reports what the widgets say.
//
// A cdp trainer reaches the game over a DevTools port the game only opens when the trainer starts
// it, so it shows a Launch Game button over its first column, level with the language switch. When
// the launch needs the game's path, the path goes under the button, and clicking it picks another.
// Nothing in the option list asks for either.
//
// ------------------------------------------------------------------------------------------------
// Reporting failure
//
// The alert a user sees always opens with the generic line - "Failed to activate." - and then
// carries whatever the failure actually said. Nothing is swallowed: the handler's message, any
// exception text, and anything written to std::cerr all reach the box.
//
// So a handler reports the real reason and lets failure_message() frame it. A message that
// matches a translations.json key is translated, which is what a refusal the trainer itself
// predicts should use; anything else - an exception string, a runtime error - is shown verbatim,
// which is the right answer for a failure no one anticipated. Both are better than returning
// false with nothing, which leaves the generic line standing alone.
//
// A watch fails the way a toggle does, whether on the click or on a later read: the alert, then
// switched off. A state the game can simply be in - nothing to read yet - is a reading, not a failure.
// A lookup table's rows fail the same way, with "Failed to load the list." and no table.
//
// Every base hands a reason back the same way: a cheat that fails returns false with the reason in
// message when the game side refused, or with message empty and the reason on stderr when the call
// itself could not be made. Where the game side answers from differs by runtime:
//
//   mono     invokeCheat() calls a static method of GCMInjection in Mono.cs, which returns its
//   il2cpp   answer - "OK", "OK:<data>" or the reason - as does an export of IL2CPP.cpp, UE.cpp or
//   ue       Native.cpp. Both answer through the call itself; see PayloadChannel.h. A cheat that
//   native   throws is a refusal with the exception's type and message.
//
//   godot    invokeCheat() calls a function of Godot.gd, which returns the same answers. GDScript has
//            no exceptions, and an exported game does not check for null: a call on it crashes. So a
//            cheat checks for what it needs and returns the reason itself.
//
//   cdp      executeCheat() runs the cheat's script, which returns 'fail: <reason>' to refuse. A
//            throw is a refusal with the error's message. What the script leaves running in the
//            page - a timer that holds a value, a handler the game calls later - catches its own
//            errors and hands them to reportFailure().
//
//   none     the work happens in trainer.h itself. TrainerBase writes every failure's reason to
//            stderr, and a refusal the trainer predicts goes in message.
//
// A payload can also fail after it has answered OK: a game that stops running frames while out of
// focus runs a cheat only once it resumes, and a held cheat's upkeep runs every frame. So can what a
// cdp script leaves in the page. Such a failure is reported through the payload's events - a cdp
// page's reports - and shown the moment it arrives: the alert the click would have given, its toggle
// put back, or, for a held cheat's upkeep, once under "A cheat stopped working." See "Failures after
// the answer".
//
// ------------------------------------------------------------------------------------------------
// The game instance
//
// Before every click, and once a second, the trainer asks its base whether the game is running.
// The base attaches to one instance of the game and reports which through getGameInstance(); when
// that changes - the game exited or restarted, or a cdp game's page reloaded - every toggle is reset
// to off, since its cheat went with the instance. State a Trainer keeps about one instance goes in
// its override of the base's detach(), which the base calls when the instance goes. Closing the
// window switches every toggle off through its handler, so a trainer opened again while the game
// runs finds it as it was.
//
// ------------------------------------------------------------------------------------------------
// The window
//
// Drawn with Dear ImGui (common/imgui) on Direct3D 11 - the GPU where there is one, Windows' software
// renderer where not. Every size is in units the monitor's DPI scale turns into pixels, and none is
// the trainer's to set: the layout is fixed (see "Layout units and theme") and the window is sized to
// what it holds, measured in every language, so switching language moves nothing but the text. It is
// never smaller than UI_MIN_WIDTH by UI_MIN_HEIGHT.
//
//   - a row is its switch or Apply button, its label, its input or reading, and its info mark or
//     list button, each following the last at one gap. The columns of options are left-aligned
//     and centred down the window as one block, each top-aligned in it, whichever is the tallest;
//   - every control - switch, button, input - is one height, fill and edge; the switch is a pill. A
//     locked input goes flat, with a padlock; a watch's reading is a coloured status, not a box;
//   - an option's sub-rows hang from it on tree lines, closer together than one option and the
//     next, and a sub-toggle is a checkbox: a setting its option reads, not a cheat of its own;
//   - hover text sits behind the info mark; a lookup table opens as a window inside the trainer's;
//   - an alert is a dialog that blocks the window until it is closed. Ctrl+C copies its text;
//   - the window redraws only when something changed: input, a status or reading that moved, a
//     blinking caret. Idle, it sleeps until its next timer.
#pragma once

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <exception>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <random>
#include <sstream>
#include <stdexcept>
#include <string>
#include <tuple>
#include <unordered_map>
#include <vector>

#include "Reading.h"
#include "trainer.h"

// After trainer.h: CDPBase has to include winsock2.h before anything brings in Windows.h.
#include <commdlg.h>
#include <d3d11.h>
#include <dwmapi.h>
#include <shlobj.h>
#include <wincodec.h>
#include <nlohmann/json.hpp>

#include "imgui.h"
#include "imgui_impl_dx11.h"
#include "imgui_impl_win32.h"
#include "imgui_internal.h"

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

// ============================================================
// What a trainer declares
// ============================================================

// IntelliSense parses this header outside any target, so it sees none of add_trainer()'s
// definitions. __INTELLISENSE__ is never defined by the compiler, so these cannot reach a build.
#if defined(__INTELLISENSE__)
#ifndef TRAINER_APP_NAME
#define TRAINER_APP_NAME "Trainer"
#endif
#ifndef TRAINER_APP_GAME_VERSION
#define TRAINER_APP_GAME_VERSION "0.0"
#endif
#ifndef TRAINER_APP_TRAINER_VERSION
#define TRAINER_APP_TRAINER_VERSION "0.0"
#endif
#endif

#if !defined(TRAINER_APP_NAME) || !defined(TRAINER_APP_GAME_VERSION) || !defined(TRAINER_APP_TRAINER_VERSION)
#error "TrainerApp.h expects the trainer to be built through add_trainer() in its CMakeLists.txt"
#endif

struct TrainerAppInfo
{
    /// The trainer's folder name: also the executable name and the title's translations.json key.
    const char *name;
    const char *gameVersion;
    const char *trainerVersion;
};

static const TrainerAppInfo trainer_app{
    TRAINER_APP_NAME,
    TRAINER_APP_GAME_VERSION,
    TRAINER_APP_TRAINER_VERSION,
};

/// An option's input text when it fired. Options without an input get "0".
class Value
{
public:
    explicit Value(const char *text) : text_((text && text[0]) ? text : "0") {}

    int i() const { return std::stoi(text_); }
    float f() const { return std::stof(text_); }
    const std::string &str() const { return text_; }

private:
    std::string text_;
};

/// What an input accepts as it is typed.
enum InputKind
{
    GCM_INT_INPUT = 1,
    GCM_FLOAT_INPUT = 2,
};

/// A numeric input on an option. Typed values are clamped to [min, max] before a handler runs.
struct Input
{
    const char *value = nullptr;
    const char *min = nullptr;
    const char *max = nullptr;
    int type = GCM_INT_INPUT;
};

inline Input IntInput(const char *value, const char *min, const char *max)
{
    return Input{value, min, max, GCM_INT_INPUT};
}

inline Input FloatInput(const char *value, const char *min, const char *max)
{
    return Input{value, min, max, GCM_FLOAT_INPUT};
}

/// An input's text and limits. It lives as long as the window.
struct Field
{
    char text[64] = {};
    std::string def, min, max;
    bool isFloat = false;
};

/// A sub-option's input. Safe to read before the widget exists or while empty, so handlers need no
/// guarding.
class SubInput
{
public:
    SubInput() = default;
    explicit SubInput(const Field *field) : field_(field) {}

    int i() const { return filled() ? std::stoi(field_->text) : 0; }
    float f() const { return filled() ? std::stof(field_->text) : 0.0f; }
    std::string str() const { return filled() ? field_->text : std::string(); }

private:
    bool filled() const { return field_ && field_->text[0]; }
    const Field *field_ = nullptr;
};

/// The same for a sub-option's switch.
class SubToggle
{
public:
    SubToggle() = default;
    explicit SubToggle(const bool *on) : on_(on) {}

    bool on() const { return on_ && *on_; }

private:
    const bool *on_ = nullptr;
};

/// Fills rows with one row per line as '>'-separated fields. Returns false to fail, as a handler
/// does: the reason in message, or on std::cerr.
using RowSource = bool (Trainer::*)(std::string &rows, std::string &message);

/// What an option carries besides its control, at the end of its row. A plain string is hover text,
/// behind an info mark; InfoTable() is instead a list button, which opens a lookup window, and the row
/// the user picks is written into the option's input.
struct Info
{
    Info() = default;
    Info(const char *hover) : text(hover) {} // implicit, so a bare string still reads as an info

    const char *text = nullptr;

    const char *titleKey = nullptr;
    std::vector<std::string> columns;
    std::vector<int> widths;
    RowSource rows = nullptr;

    bool isTable() const { return rows != nullptr; }
};

/// titleKey names the window and is a translations.json key. rows is the Trainer member that reads
/// the rows, each field of which is run through t(); picking a row writes its first field into the
/// input. widths are the columns' widths in units, one per column.
inline Info InfoTable(const char *titleKey, std::vector<std::string> columns, std::vector<int> widths,
                      RowSource rows)
{
    Info info;
    info.titleKey = titleKey;
    info.columns = std::move(columns);
    info.widths = std::move(widths);
    info.rows = rows;
    return info;
}

/// Return false to fail. A message is shown through t(), so it must match a translations.json key;
/// empty falls back to generic wording plus anything written to std::cerr.
using ToggleHandler = std::function<bool(Trainer &, bool, const Value &, std::string &)>;
using ApplyHandler = std::function<bool(Trainer &, const Value &, std::string &)>;

/// Return false to fail, as a toggle handler does. On success the readings fill the watch's boxes
/// in order; the vector arrives sized to the box count, so the handler fills it by index.
using WatchHandler = std::function<bool(Trainer &, Readings &, std::string &)>;

// ============================================================
// Resources, text and language
// ============================================================

constexpr int font_size = 15;

/// ImGui sizes a font by its ascent + descent, which for Noto Sans SC is 1.448 em; this is the size
/// that draws a font_size em, and it is also the height of a line.
constexpr float font_line = font_size * 1.448f;

/// A size down, for a button's caption and a cdp trainer's game path.
constexpr float font_small = font_line * 0.9f;

/// An RCDATA resource embedded by add_trainer()'s resources.rc; null with size 0 when it is absent.
static const unsigned char *load_resource(const char *resource_name, DWORD &size)
{
    size = 0;
    HRSRC resource = FindResourceA(nullptr, resource_name, MAKEINTRESOURCEA(10)); // RT_RCDATA
    if (!resource)
        return nullptr;
    HGLOBAL data = LoadResource(nullptr, resource);
    if (!data)
        return nullptr;
    size = SizeofResource(nullptr, resource);
    if (size == 0)
    {
        std::cerr << "Error: Failed to load resource: " << resource_name << std::endl;
        return nullptr;
    }
    return static_cast<const unsigned char *>(LockResource(data));
}

static std::unordered_map<std::string, std::unordered_map<std::string, std::string>> translations;
static std::string language = "en_US";

static void load_translations(const char *resource_name)
{
    DWORD size = 0;
    const unsigned char *data = load_resource(resource_name, size);

    nlohmann::json j = nlohmann::json::parse(std::string(reinterpret_cast<const char *>(data), size));
    for (auto &lang : j.items())
        for (auto &text : lang.value().items())
            translations[lang.key()][text.key()] = text.value();
}

/// Shared by every trainer: %APPDATA%\GCM Settings\trainers.json, which also holds GCM's own
/// trainer settings - so it is read, changed and written back, never replaced.
static std::string language_settings_path()
{
    PWSTR folder = nullptr;
    SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &folder);
    std::filesystem::path path = std::filesystem::path(folder) / "GCM Settings" / "trainers.json";
    CoTaskMemFree(folder);
    return path.string();
}

static void save_language()
{
    const std::string path = language_settings_path();
    nlohmann::json settings;

    if (std::filesystem::exists(path))
    {
        std::ifstream file(path);
        file >> settings;
    }
    else
    {
        std::filesystem::create_directories(std::filesystem::path(path).parent_path());
    }

    settings["language"] = language;

    std::ofstream file(path);
    file << settings.dump(4);
}

/// The language GCM last set, or else the system's: Chinese for any Chinese locale, English for
/// everything else.
static void load_language()
{
    const std::string path = language_settings_path();
    if (std::filesystem::exists(path))
    {
        std::ifstream file(path);
        nlohmann::json settings;
        file >> settings;
        if (settings.contains("language"))
        {
            language = settings["language"].get<std::string>();
            return;
        }
    }

    wchar_t locale_name[LOCALE_NAME_MAX_LENGTH];
    if (GetUserDefaultLocaleName(locale_name, LOCALE_NAME_MAX_LENGTH) > 0)
    {
        const std::wstring locale(locale_name);
        if (locale == L"zh-CN" || locale == L"zh-Hans-HK" || locale == L"zh-Hans-MO" || locale == L"zh-SG" ||
            locale == L"zh-HK" || locale == L"zh-MO" || locale == L"zh-TW")
            language = "zh_CN";
        else if (locale == L"en-US")
            language = "en_US";
    }

    save_language();
}

/// key's text in lang; key itself when it has none. Taking a pointer, not a string, so a key with no
/// translation never comes back as the inside of a temporary.
static const char *t_in(const std::string &lang, const char *key)
{
    auto lang_it = translations.find(lang);
    if (lang_it != translations.end())
    {
        auto trans_it = lang_it->second.find(key);
        if (trans_it != lang_it->second.end())
            return trans_it->second.c_str();
    }
    return key;
}

/// key's text in the current language.
static const char *t(const char *key) { return t_in(language, key); }
static const char *t(const std::string &key) { return t_in(language, key.c_str()); }

/// The languages the switch offers, which every layout is measured in.
struct LanguageChoice
{
    const char *name, *code;
};
static const LanguageChoice g_language_choices[] = {{"English", "en_US"},
                                                    {"\xE7\xAE\x80\xE4\xBD\x93\xE4\xB8\xAD\xE6\x96\x87", "zh_CN"}};

static std::wstring widen(const std::string &utf8)
{
    if (utf8.empty())
        return {};
    const int size = MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, nullptr, 0);
    std::wstring wide(size > 0 ? size - 1 : 0, L'\0');
    if (size > 0)
        MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, &wide[0], size);
    return wide;
}

static std::string narrow(const std::wstring &wide)
{
    if (wide.empty())
        return {};
    const int size = WideCharToMultiByte(CP_UTF8, 0, wide.c_str(), -1, nullptr, 0, nullptr, nullptr);
    std::string utf8(size > 0 ? size - 1 : 0, '\0');
    if (size > 0)
        WideCharToMultiByte(CP_UTF8, 0, wide.c_str(), -1, &utf8[0], size, nullptr, nullptr);
    return utf8;
}

// ============================================================
// Layout units and theme
// ============================================================
// Every size below is in units, which the window's DPI scale turns into pixels: at 100% a unit is a
// pixel. None of it is a trainer's to set - the window is sized to what it holds.
//
//   [switch or Apply] gap [label] gap [input or reading] gap [info mark or list button]
//
// A row's parts follow each other at one gap, so a row is as long as its label makes it. Columns
// are left-aligned, each as wide as its widest row in any language. They are centred down the space
// between UI_TOP_GAP and UI_BOTTOM_GAP as one block, and each is top-aligned in it, whichever column
// is the tallest. A cdp trainer's Launch Game sits over the first column, level with the language
// switch; the game's path, when it shows one, goes under it, and UI_TOP_GAP is then kept under that.

constexpr float UI_MARGIN = 24;         // the window's left and top edges to the cover, and under its status
constexpr float UI_LANG_EDGE = 12;      // the language switch, as far from the window's top as from its right
constexpr float UI_LANG_HEIGHT = 30;
constexpr float UI_TOP_GAP = 50;        // above the rows: under the language switch, or a cdp trainer's game path
constexpr float UI_PATH_GAP = 6;        // between Launch Game and the game's path under it
constexpr float UI_COVER_TOP = UI_MARGIN; // the cover sits as far from the top as from the left
constexpr float UI_COVER_GAP = 60;      // between the cover and its status, and the first column
constexpr float UI_COLUMN_GAP = 30;     // between one column of options and the next
constexpr float UI_END_GAP = 60;        // after the last column, to the window's right edge
constexpr float UI_BOTTOM_GAP = 60;     // under the lowest row, to the window's bottom edge
constexpr float UI_ROW_GAP = 10;        // between one row and the next
constexpr float UI_SUB_ROW_GAP = 6;     // above a sub-row: an option's rows sit closer, as one group
constexpr float UI_GAP = 10;            // between the parts of a row
constexpr float UI_OPTION_HEIGHT = 22;  // every row and every control, about font_size * 1.5
constexpr float UI_BUTTON_WIDTH = 50;   // an Apply button, and a switch
constexpr float UI_INPUT_WIDTH = 120;
constexpr float UI_READOUT_WIDTH = 180; // the most a watch's reading takes
constexpr float UI_SLOT = 22;           // the list button that ends a row
constexpr float UI_INFO_SIZE = 14;      // the info mark that ends a row, so it sits UI_GAP from what precedes it
constexpr float UI_SUB_INDENT = UI_BUTTON_WIDTH + UI_GAP; // a sub-row's step in
constexpr float UI_CHECK = 16;          // a sub-switch's checkbox
constexpr float UI_ROUNDING = 5;        // every control's corners
constexpr float UI_COVER_W = 200;
constexpr float UI_COVER_H = 300;
constexpr float UI_STATUS_GAP = 16;     // between the cover and the process status under it
constexpr float UI_STATUS_HEIGHT = 82;  // the status's three lines
constexpr float UI_TABLE_SCROLLBAR_SIZE = 16;
constexpr float UI_TABLE_MAX_HEIGHT = 500; // a lookup table's window, which shrinks to fewer rows

/// The smallest the window's client area gets. Width a layout does not need goes to the right; height
/// it does not need is shared above and below the columns of options.
constexpr float UI_MIN_WIDTH = 750;
constexpr float UI_MIN_HEIGHT = 550;

/// Pixels per unit: the monitor's DPI scale.
static float g_scale = 1.0f;

static float px(float units) { return units * g_scale; }

/// A point in units as a whole pixel, so edges and images land on the pixel grid.
static ImVec2 at(float x, float y) { return ImVec2(std::floor(x * g_scale + 0.5f), std::floor(y * g_scale + 0.5f)); }

static ImVec4 hex(unsigned rgb, float alpha = 1.0f)
{
    return ImVec4(((rgb >> 16) & 0xFF) / 255.0f, ((rgb >> 8) & 0xFF) / 255.0f, (rgb & 0xFF) / 255.0f, alpha);
}

// GCM's own dark palette (src/scripts/widgets/custom_widgets.py), on the trainers' background.
namespace theme
{
static const ImVec4 background = hex(0x1C1C1C);
// What is pressed - a button, a switch - is raised a step above the background...
static const ImVec4 control = hex(0x2C2C2C);
static const ImVec4 control_hover = hex(0x353535);
static const ImVec4 control_press = hex(0x252525);
static const ImVec4 border = hex(0x444444);
static const ImVec4 border_hover = hex(0x5E5E5E);
// ...what is typed into is sunk a step below it, and what cannot be typed into is flat, with no edge.
static const ImVec4 field = hex(0x131313);
static const ImVec4 field_flat = hex(0x262626);
static const ImVec4 accent = hex(0x0080E3);
static const ImVec4 accent_hover = hex(0x1A90E8);
static const ImVec4 accent_press = hex(0x0070C9);
static const ImVec4 text = hex(0xE8E8E8);
static const ImVec4 text_dim = hex(0x9A9A9A);
static const ImVec4 text_locked = hex(0x787878);
static const ImVec4 good = hex(0x4CD964);
static const ImVec4 bad = hex(0xFF5252);
static const ImVec4 warning = hex(0xF1C40F);
static const ImVec4 knob_off = hex(0xC4C4C4);
static const ImVec4 knob_on = hex(0xFFFFFF);
} // namespace theme

static ImU32 color(const ImVec4 &c) { return ImGui::GetColorU32(c); } // with the disabled alpha applied

/// The style at scale, built fresh each time so a DPI change rescales from the base sizes.
static void apply_style(float scale)
{
    ImGuiStyle style;
    ImGui::StyleColorsDark(&style);

    style.WindowRounding = 8;
    style.ChildRounding = 6;
    style.FrameRounding = UI_ROUNDING;
    style.PopupRounding = 6;
    style.ScrollbarRounding = 6;
    style.GrabRounding = UI_ROUNDING;
    style.WindowBorderSize = 1;
    style.PopupBorderSize = 1;
    style.FrameBorderSize = 1;
    style.WindowPadding = ImVec2(12, 10);
    style.FramePadding = ImVec2(6, 3);
    style.ItemSpacing = ImVec2(8, 6);
    style.CellPadding = ImVec2(6, 3);
    style.ScrollbarSize = 12;
    style.WindowTitleAlign = ImVec2(0.0f, 0.5f);
    style.DisabledAlpha = 0.4f;

    ImVec4 *c = style.Colors;
    c[ImGuiCol_Text] = theme::text;
    c[ImGuiCol_TextDisabled] = theme::text_dim;
    c[ImGuiCol_WindowBg] = hex(0x202020);
    c[ImGuiCol_ChildBg] = hex(0, 0);
    c[ImGuiCol_PopupBg] = hex(0x262626);
    c[ImGuiCol_Border] = theme::border;
    c[ImGuiCol_BorderShadow] = hex(0, 0);
    c[ImGuiCol_FrameBg] = theme::field;
    c[ImGuiCol_FrameBgHovered] = theme::field; // an input's edge, not its fill, shows hover and focus
    c[ImGuiCol_FrameBgActive] = theme::field;
    c[ImGuiCol_TitleBg] = hex(0x262626);
    c[ImGuiCol_TitleBgActive] = hex(0x2D2D2D);
    c[ImGuiCol_TitleBgCollapsed] = hex(0x262626);
    c[ImGuiCol_ScrollbarBg] = hex(0, 0);
    c[ImGuiCol_ScrollbarGrab] = hex(0x3A3A3A);
    c[ImGuiCol_ScrollbarGrabHovered] = hex(0x4A4A4A);
    c[ImGuiCol_ScrollbarGrabActive] = hex(0x5A5A5A);
    c[ImGuiCol_ResizeGrip] = hex(0xFFFFFF, 0.06f); // a lookup table's corner, grey like its scrollbar
    c[ImGuiCol_ResizeGripHovered] = hex(0xFFFFFF, 0.16f);
    c[ImGuiCol_ResizeGripActive] = hex(0xFFFFFF, 0.24f);
    c[ImGuiCol_CheckMark] = theme::accent;
    c[ImGuiCol_SliderGrab] = theme::accent;
    c[ImGuiCol_SliderGrabActive] = theme::accent_hover;
    c[ImGuiCol_Button] = theme::control;
    c[ImGuiCol_ButtonHovered] = theme::control_hover;
    c[ImGuiCol_ButtonActive] = theme::control_press;
    c[ImGuiCol_Header] = hex(0x0080E3, 0.35f);
    c[ImGuiCol_HeaderHovered] = hex(0x0080E3, 0.20f);
    c[ImGuiCol_HeaderActive] = hex(0x0080E3, 0.45f);
    c[ImGuiCol_Separator] = hex(0x3A3A3A);
    c[ImGuiCol_TableHeaderBg] = hex(0x2A2A2A);
    c[ImGuiCol_TableBorderStrong] = hex(0x3A3A3A);
    c[ImGuiCol_TableBorderLight] = hex(0x303030);
    c[ImGuiCol_TableRowBg] = hex(0, 0);
    c[ImGuiCol_TableRowBgAlt] = hex(0xFFFFFF, 0.025f);
    c[ImGuiCol_TextSelectedBg] = hex(0x0080E3, 0.40f);
    c[ImGuiCol_NavCursor] = theme::accent;
    c[ImGuiCol_ModalWindowDimBg] = hex(0x000000, 0.55f);
    c[ImGuiCol_InputTextCursor] = theme::text;

    style.ScaleAllSizes(scale);
    style.FontSizeBase = font_line;
    style.FontScaleDpi = scale;
    ImGui::GetStyle() = style;
}

// ============================================================
// The window's state
// ============================================================

struct ToggleData;
struct WatchData;
struct InfoTableData;

/// What a toggle's click works from. on is what its switch shows.
struct ToggleData
{
    Trainer *trainer;
    std::string optionName;
    bool on = false;
    Field *input = nullptr;
    std::vector<ToggleData *> rivals = {}; // toggles that cannot be on with this one (ui.exclusive)
    uint64_t origin = 0;                   // the origin of its last click (see "Failures after the answer")
};

/// What an Apply button's click works from.
struct ApplyData
{
    Trainer *trainer;
    std::string optionName;
    Field *input;
};

enum class RowKind
{
    Toggle,
    Apply,
    SubToggle,
    SubApply,
    SubInput,
    Readout, // one of a watch's named readings
    Separator,
};

/// One row of a column.
struct Row
{
    RowKind kind;
    std::string label;               // a translations.json key
    Field *field = nullptr;          // its input
    const char *hover = nullptr;     // info text, a translations.json key
    InfoTableData *table = nullptr;  // or a lookup table that fills field
    ToggleData *toggle = nullptr;    // Toggle
    ApplyData *apply = nullptr;      // Apply, SubApply
    bool subOn = false;              // SubToggle
    ToggleData *lock = nullptr;      // a sub-row: the toggle it is locked under while that is on
    WatchData *watch = nullptr;      // a watch's Toggle row with its box beside the label, or a Readout
    size_t box = 0;                  // which of the watch's readings that box shows
    float height = UI_OPTION_HEIGHT; // Separator
};

static std::vector<std::vector<Row *>> g_columns;

/// Every option toggle, watches included, in creation order.
static std::vector<ToggleData *> option_toggles;

static HWND g_hwnd = nullptr;
static Trainer *g_trainer = nullptr;

/// True only while turn_off_all_toggles() is running, as the window closes.
static bool trainer_closing = false;

/// Work a click asked for, run once the frame it was seen in is on screen - never inside a frame,
/// since a handler can open an alert, which draws frames of its own.
static std::vector<std::function<void()>> g_pending;

// ------------------------------------------------------------
// When to draw
// ------------------------------------------------------------

static double now_seconds()
{
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

static int g_frames_wanted = 0;     // draw at least this many frames
static double g_active_until = 0.0; // draw every frame until then: input is under way
static double g_caret_due = 0.0;    // the next frame the text caret blinks at; 0 for none

/// Something on screen changed outside any input: draw it. Three frames, since ImGui places a window
/// that appears in the frame after it is asked for.
static void request_frames(int frames = 3)
{
    g_frames_wanted = ImMax(g_frames_wanted, frames);
}

static void keep_active(double seconds)
{
    g_active_until = ImMax(g_active_until, now_seconds() + seconds);
}

// ============================================================
// Alerts
// ============================================================

struct Alert
{
    std::string text;
    bool open = true;
};

/// The alerts open, innermost last. Only that one is drawn; those under it wait for it to close.
static std::vector<Alert *> g_alert_stack;

/// How many alerts are open. A failure that arrives meanwhile waits for them to close.
static int g_alerts_open = 0;

static bool g_quit = false;
static bool g_close_requested = false;

static void event_loop(const std::function<bool()> &done, bool outermost);

/// An alert that blocks the window and returns once it is closed - and stays quiet while the trainer
/// is shutting down.
static void trainer_alert(const std::string &message)
{
    if (trainer_closing || g_quit || !g_hwnd)
        return;

    Alert alert{message};
    ++g_alerts_open;
    g_alert_stack.push_back(&alert);
    request_frames();

    event_loop([&alert] { return !alert.open; }, false);

    g_alert_stack.pop_back();
    --g_alerts_open;
    request_frames();
}

/// Always leads with the generic line, then everything the failure actually said: the handler's
/// message - translated when it is a translations.json key, left as-is when it is raw text like
/// an exception - and whatever reached std::cerr.
static std::string failure_message(const std::string &generic, const std::string &message,
                                   const std::string &details)
{
    std::string text = t(generic);

    if (!message.empty())
        text += std::string("\n\n") + t(message);

    if (!details.empty())
        text += std::string("\n\n") + details;

    return text;
}

/// Runs call with std::cerr captured into details, and a throw caught into it too: what a call
/// wrote or threw is the reason its alert gives, and nothing escapes into the event loop.
static bool run_captured(const std::function<bool()> &call, std::string &details)
{
    std::ostringstream capture;
    auto *previous = std::cerr.rdbuf(capture.rdbuf());

    bool status = false;
    try
    {
        status = call();
    }
    catch (const std::exception &e)
    {
        capture << e.what();
        status = false;
    }
    catch (...)
    {
        capture << "An exception that carries no message.";
        status = false;
    }

    std::cerr.rdbuf(previous);
    details = capture.str();
    return status;
}

/// Shows a toggle on or off. Its input locks while it is on, and so do the rows under it, since
/// they are what its handler read - both follow on when they are drawn.
static void show_toggle_state(ToggleData *data, bool on)
{
    data->on = on;
    request_frames();
}

// ============================================================
// Failures after the answer
// ============================================================
// A payload can answer a click OK and fail afterwards: a cheat the game ran only once it resumed
// refused, or a held cheat's per-frame upkeep failed (see PayloadChannel.h; a cdp page reports the
// same way through CDPBase::reportFailure(), never for a click). So each click stamps
// its payload calls with an origin, kept here with the click, and a failure that names one is shown
// the moment it arrives - the alert the click itself would have given, with the toggle it belongs
// to put back as it was before the click.

/// The click a payload call was made for.
struct ClickOrigin
{
    ToggleData *toggle; // null for an Apply button
    bool enabling;
};

/// A failure the payload reported, waiting for the alerts in front of it to close.
struct LateFailure
{
    uint64_t origin;
    std::string text;
};

/// This game instance's clicks, by origin.
static std::unordered_map<uint64_t, ClickOrigin> g_click_origins;

static std::deque<LateFailure> g_late_failures;

/// Failures of no click of this instance that have been shown: each is shown once.
static std::vector<std::string> g_unowned_failures_shown;

/// A fresh origin for a click. Its upper half is drawn once per run, so a failure from a payload an
/// earlier run of the trainer left in the game never names a click of this one.
static uint64_t new_origin(ToggleData *toggle, bool enabling)
{
    static const uint64_t run = static_cast<uint64_t>(std::random_device{}()) << 32;
    static uint32_t serial = 0;
    const uint64_t origin = run | ++serial;
    g_click_origins[origin] = {toggle, enabling};
    return origin;
}

/// Stamps the payload calls that follow with origin, for a base that makes them; 0 for none.
template <class T>
static void set_call_origin(T *trainer, uint64_t origin)
{
    if constexpr (requires { trainer->setCallOrigin(origin); })
        trainer->setCallOrigin(origin);
}

/// A new game instance: none of the last one's clicks can fail any more.
static void forget_origins()
{
    g_click_origins.clear();
    g_late_failures.clear();
    g_unowned_failures_shown.clear();
}

/// The alert for a failure - empty when it has been shown already - with its toggle put back first,
/// if the failed click is still the toggle's last and still what it shows.
static std::string take_late_failure(const LateFailure &failure)
{
    auto found = g_click_origins.find(failure.origin);
    if (found == g_click_origins.end())
    {
        // A held cheat's upkeep, which belongs to no one click.
        auto &shown = g_unowned_failures_shown;
        if (std::find(shown.begin(), shown.end(), failure.text) != shown.end())
            return "";
        shown.push_back(failure.text);
        return failure_message("A cheat stopped working.", failure.text, "");
    }

    const ClickOrigin click = found->second;
    if (!click.toggle)
        return failure_message("Failed to activate.", failure.text, "");

    ToggleData *toggle = click.toggle;
    if (toggle->origin == failure.origin && toggle->on == click.enabling)
        show_toggle_state(toggle, !click.enabling);
    return failure_message("Failed to activate / deactivate.", failure.text, "");
}

/// The game may be in front when a failure arrives, and Windows does not let the trainer take the
/// focus from it, so the alert opens behind it. The taskbar button flashes until the trainer is up.
static void flash_if_in_background()
{
    if (!g_hwnd || GetForegroundWindow() == g_hwnd)
        return;

    FLASHWINFO flash{sizeof(flash), g_hwnd, FLASHW_ALL | FLASHW_TIMERNOFG, 0, 0};
    FlashWindowEx(&flash);
}

/// Shows the failures that have arrived, one alert after another - or leaves them for the next look
/// while an alert is already open.
static void show_late_failures()
{
    if (g_alerts_open > 0 || trainer_closing)
        return;

    while (!g_late_failures.empty())
    {
        const LateFailure failure = g_late_failures.front();
        g_late_failures.pop_front();

        const std::string alert = take_late_failure(failure);
        if (alert.empty())
            continue;
        flash_if_in_background();
        trainer_alert(alert);
    }
}

// ============================================================
// The game instance
// ============================================================

/// Puts every toggle back to off, its input editable and the rows under it unlocked. No handler
/// runs: the instance the cheats lived in is gone, and the base has already let go of it.
static void reset_options()
{
    for (ToggleData *toggle : option_toggles)
        show_toggle_state(toggle, false);
}

/// The game instance the options were last set against; 0 for none.
static unsigned g_game_instance = 0;

/// Whether the game is running - the one place the trainer asks. When the instance the options were
/// set against is gone, or another has taken its place, the options are reset first, so none shows
/// a cheat that is not on. details receives why a game that is running could not be reached.
static bool game_running(Trainer *trainer, std::string &details)
{
    const bool running = run_captured([trainer] { return trainer->isProcessRunning(); }, details);
    const unsigned instance = running ? trainer->getGameInstance() : 0;
    if (instance != g_game_instance)
    {
        reset_options();
        forget_origins();
        g_game_instance = instance;
    }
    return running;
}

// ============================================================
// Inputs
// ============================================================

/// Numeric "a < b" via strtold (handles decimals/negatives and saturates instead of throwing on
/// overflow, so out-of-range input still clamps); lexicographic fallback if a side isn't a number.
static bool less_numeric(const std::string &a, const std::string &b)
{
    char *ea = nullptr, *eb = nullptr;
    long double va = std::strtold(a.c_str(), &ea);
    long double vb = std::strtold(b.c_str(), &eb);
    if (ea == a.c_str() || eb == b.c_str())
        return a < b;
    return va < vb;
}

static void set_field(Field *field, const std::string &text)
{
    std::snprintf(field->text, sizeof(field->text), "%s", text.c_str());
}

/// Puts an empty value back to the default and a value outside [min, max] to the nearer end. Run
/// when an edit ends, and again before a handler reads the input.
static void clamp_field(Field *field)
{
    const std::string value = field->text;

    if (value.empty())
        set_field(field, field->def);
    else if (less_numeric(value, field->min))
        set_field(field, field->min);
    else if (less_numeric(field->max, value))
        set_field(field, field->max);
}

/// The text a handler reads from an input, clamped first; null for none.
static const char *read_field(Field *field)
{
    if (!field)
        return nullptr;
    clamp_field(field);
    return field->text;
}

/// The input an option carries when its Input names one; null when it names none.
static Field *make_field(const Input &input)
{
    if (!input.value || !input.min || !input.max)
        return nullptr;

    Field *field = new Field;
    field->def = input.value;
    field->min = input.min;
    field->max = input.max;
    field->isFloat = input.type == GCM_FLOAT_INPUT;
    set_field(field, field->def);
    return field;
}

/// What a number input accepts as it is typed: digits and signs, and a float's point and exponent.
/// The range is applied once editing ends.
static int filter_number(ImGuiInputTextCallbackData *data)
{
    const Field *field = static_cast<const Field *>(data->UserData);
    const ImWchar c = data->EventChar;
    if ((c >= '0' && c <= '9') || c == '-' || c == '+')
        return 0;
    if (field->isFloat && (c == '.' || c == 'e' || c == 'E'))
        return 0;
    return 1;
}

// ============================================================
// Dispatch
// ============================================================

static std::unordered_map<std::string, ToggleHandler> g_toggle_handlers;
static std::unordered_map<std::string, ApplyHandler> g_apply_handlers;

/// A toggle's click. Its switch already shows what the click asked for, and is put back if the click
/// fails.
static void toggle_callback(ToggleData *toggleData)
{
    Trainer *trainer = toggleData->trainer;
    const bool isEnabled = toggleData->on;

    const unsigned instance = g_game_instance;
    std::string details;
    if (!game_running(trainer, details))
    {
        trainer_alert(failure_message("Please run the game first.", "", details));
        toggleData->on = false;
        return;
    }

    // A game that restarted since the last look has just had every option reset, this one too. Its
    // cheat went with the old instance, so switching off is done; switching on goes ahead.
    if (g_game_instance != instance)
    {
        if (!isEnabled)
            return;
        toggleData->on = true;
    }

    // A rival is switched off the way the user would, through its own callback. One that will not
    // go off has already said why, and still holds what this one needs, so this one stays off.
    if (isEnabled)
    {
        for (ToggleData *rival : toggleData->rivals)
        {
            if (!rival->on)
                continue;

            rival->on = false;
            toggle_callback(rival);
            if (rival->on)
            {
                toggleData->on = false;
                return;
            }
        }
    }

    toggleData->origin = new_origin(toggleData, isEnabled);
    set_call_origin(trainer, toggleData->origin);

    std::string message;
    const bool status = run_captured(
        [&]
        {
            auto handler = g_toggle_handlers.find(toggleData->optionName);
            if (handler == g_toggle_handlers.end())
                throw std::logic_error("No handler is registered for \"" + toggleData->optionName + "\".");
            return handler->second(*trainer, isEnabled, Value(read_field(toggleData->input)), message);
        },
        details);
    set_call_origin(trainer, 0);

    if (!status)
    {
        trainer_alert(failure_message("Failed to activate / deactivate.", message, details));
        toggleData->on = !isEnabled;
        request_frames();
        return;
    }

    // What the handler just read stays as it read it until the toggle is off again.
    show_toggle_state(toggleData, isEnabled);
}

static void apply_callback(ApplyData *applyData)
{
    Trainer *trainer = applyData->trainer;

    std::string details;
    if (!game_running(trainer, details))
    {
        trainer_alert(failure_message("Please run the game first.", "", details));
        return;
    }

    set_call_origin(trainer, new_origin(nullptr, true));

    std::string message;
    const bool status = run_captured(
        [&]
        {
            auto handler = g_apply_handlers.find(applyData->optionName);
            if (handler == g_apply_handlers.end())
                throw std::logic_error("No handler is registered for \"" + applyData->optionName + "\".");
            return handler->second(*trainer, Value(read_field(applyData->input)), message);
        },
        details);
    set_call_origin(trainer, 0);

    if (!status)
        trainer_alert(failure_message("Failed to activate.", message, details));
}

// ============================================================
// Info: lookup tables
// ============================================================

/// One lookup table: the input it writes into, how to fill it, and its window once opened.
struct InfoTableData
{
    Trainer *trainer;
    Field *input; // null when its option has none
    std::string titleKey;
    std::vector<std::string> columns;
    std::vector<int> widths;
    RowSource rows;

    bool open = false;
    bool raise = false; // bring it to the front next frame
    std::vector<std::vector<std::string>> items;
    int selected = -1;
};

/// Every lookup table, in creation order.
static std::vector<InfoTableData *> g_info_tables;

/// Opens the table centred on the trainer, or raises it when it is already open. Its rows are read
/// from the game on every open; when they cannot be, the alert says why and no table opens.
static void info_table_callback(InfoTableData *table_data)
{
    Trainer *trainer = table_data->trainer;

    std::string details;
    if (!game_running(trainer, details))
    {
        trainer_alert(failure_message("Please run the game first.", "", details));
        return;
    }

    std::string rows, message;
    if (!run_captured([&] { return (trainer->*table_data->rows)(rows, message); }, details))
    {
        trainer_alert(failure_message("Failed to load the list.", message, details));
        return;
    }

    if (table_data->open)
    {
        table_data->raise = true;
        request_frames();
        return;
    }

    std::vector<std::vector<std::string>> items;
    const size_t column_count = table_data->columns.size();
    std::istringstream lines(rows);
    std::string line;
    while (std::getline(lines, line))
    {
        line.erase(std::remove(line.begin(), line.end(), '\r'), line.end());

        std::vector<std::string> fields;
        std::istringstream fieldStream(line);
        std::string field;
        while (std::getline(fieldStream, field, '>'))
            fields.push_back(t(field));

        if (fields.size() >= column_count)
        {
            fields.resize(column_count);
            items.push_back(fields);
        }
    }

    table_data->items = std::move(items);
    table_data->selected = -1;
    table_data->open = true;
    table_data->raise = true;
    request_frames();
}

// ============================================================
// Watches
// ============================================================

/// A watch's toggle, readings and handler. It lives as long as the window.
struct WatchData
{
    Trainer *trainer;
    ToggleData *toggle;
    size_t boxes = 0;
    std::vector<Reading> shown; // one per box
    WatchHandler handler;
    double due = 0.0; // when it reads next; 0 while it is not polling
};

static std::vector<WatchData *> g_watches;

/// How long a watch that is on waits before reading again.
static constexpr double watch_interval = 0.5;

/// Fills the boxes in order; a box with no reading, or an empty one, is cleared.
static void show_readings(WatchData *watch, const Readings &readings)
{
    for (size_t i = 0; i < watch->boxes; ++i)
        watch->shown[i] = i < readings.size() ? readings[i] : Reading{};
    request_frames(1);
}

/// The handler with its readings sized to the boxes, so it can fill them by index.
static bool call_watch(WatchData *watch, Readings &readings, std::string &message)
{
    readings.assign(watch->boxes, Reading{});
    return watch->handler(*watch->trainer, readings, message);
}

static void watch_poll(WatchData *watch)
{
    // Switched off - by the user, or by a game instance that is gone.
    std::string details;
    if (!game_running(watch->trainer, details) || !watch->toggle->on)
    {
        show_readings(watch, {});
        return;
    }

    Readings readings;
    std::string message;
    if (!run_captured([&] { return call_watch(watch, readings, message); }, details))
    {
        // Switched off through its own callback, so the rows under it unlock as they would for the user.
        watch->toggle->on = false;
        toggle_callback(watch->toggle);
        trainer_alert(failure_message("Failed to activate / deactivate.", message, details));
        return;
    }

    show_readings(watch, readings);
    watch->due = now_seconds() + watch_interval;
}

/// The watch's toggle handler. The first read happens on the click, so it fails exactly as a toggle
/// would; the timer takes over from there.
static bool watch_switch(WatchData *watch, bool enable, std::string &message)
{
    watch->due = 0.0;
    show_readings(watch, {});

    if (!enable)
        return true;

    Readings readings;
    if (!call_watch(watch, readings, message))
        return false;

    show_readings(watch, readings);
    watch->due = now_seconds() + watch_interval;
    return true;
}

static ImVec4 tone_color(Tone tone)
{
    switch (tone)
    {
    case Tone::Good:
        return theme::good;
    case Tone::Bad:
        return theme::bad;
    default:
        return theme::text;
    }
}

// ============================================================
// Game launch (cdp)
// ============================================================

/// For a trainer that launches the game, the button that does, over the first column.
struct Launcher
{
    bool needsPath = false;
    char path[MAX_PATH * 3] = {}; // shown read-only: clicking it opens the file picker
    std::function<void()> browse;
    std::function<void()> launch;
};

static Launcher *g_launcher = nullptr;

template <class T>
static void place_game_launcher(T &trainer)
{
    if constexpr (requires(T &game) { game.launchGame(); })
    {
        Launcher *launcher = new Launcher;
        launcher->needsPath = trainer.needsGamePath();
        std::snprintf(launcher->path, sizeof(launcher->path), "%s", trainer.gamePath.c_str());

        launcher->browse = [&trainer, launcher]
        {
            // The dialog runs a message loop of its own, which would let a second click open another.
            static bool open = false;
            if (open)
                return;
            open = true;

            wchar_t path[MAX_PATH] = {};
            MultiByteToWideChar(CP_UTF8, 0, launcher->path, -1, path, MAX_PATH);
            const std::wstring title = widen(t("Select Game Executable"));

            OPENFILENAMEW ofn = {};
            ofn.lStructSize = sizeof(ofn);
            ofn.hwndOwner = g_hwnd;
            ofn.lpstrFilter = L"Executables (*.exe)\0*.exe\0All Files\0*.*\0";
            ofn.lpstrFile = path;
            ofn.nMaxFile = MAX_PATH;
            ofn.lpstrTitle = title.c_str();
            ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;

            if (GetOpenFileNameW(&ofn))
            {
                const std::string utf8 = narrow(path);
                std::snprintf(launcher->path, sizeof(launcher->path), "%s", utf8.c_str());
                trainer.gamePath = utf8;
                trainer.saveSettings();
            }

            open = false;
            request_frames();
        };

        launcher->launch = [&trainer, launcher]
        {
            if (launcher->needsPath)
            {
                trainer.gamePath = launcher->path;
                if (trainer.gamePath.empty())
                {
                    trainer_alert(t("Please set the game path first."));
                    return;
                }
            }

            std::string details;
            if (!run_captured([&trainer] { return trainer.launchGame(); }, details))
                trainer_alert(failure_message("Failed to launch game.", "", details));
        };

        g_launcher = launcher;
    }
}

// ============================================================
// The option list
// ============================================================

/// Declares the options, in the order they appear down the window. Handed to register_cheats().
class TrainerUI
{
public:
    explicit TrainerUI(Trainer *trainer) : trainer_(trainer)
    {
        g_columns.assign(1, {});
    }

    /// Sends everything declared after this into column n, counting from 1, and makes the columns up
    /// to it. Below 1 means the first.
    void column(int n)
    {
        current_ = n < 1 ? 0 : n - 1;
        if (g_columns.size() <= static_cast<size_t>(current_))
            g_columns.resize(static_cast<size_t>(current_) + 1);
    }

    void toggle(const char *label, ToggleHandler handler, Info info = {})
    {
        place(label, Input{}, std::move(info), /*isToggle=*/true);
        g_toggle_handlers[label] = std::move(handler);
    }

    void toggle(const char *label, Input input, ToggleHandler handler, Info info = {})
    {
        place(label, input, std::move(info), /*isToggle=*/true);
        g_toggle_handlers[label] = std::move(handler);
    }

    void apply(const char *label, ApplyHandler handler, Info info = {})
    {
        place(label, Input{}, std::move(info), /*isToggle=*/false);
        g_apply_handlers[label] = std::move(handler);
    }

    void apply(const char *label, Input input, ApplyHandler handler, Info info = {})
    {
        place(label, input, std::move(info), /*isToggle=*/false);
        g_apply_handlers[label] = std::move(handler);
    }

    /// A switch that reads rather than writes: while it is on the handler is polled, and its reading
    /// is shown after the label, where a toggle's input would sit. It is a toggle in every other way, so the
    /// trainer switches it off with the rest when the game closes and the rows under it lock.
    void watch(const char *label, WatchHandler handler, Info info = {})
    {
        watch(label, std::vector<const char *>{}, std::move(handler), std::move(info));
    }

    /// As above, with one row per named readout under the watch instead of a box beside it. Each
    /// name is a translations.json key, and the handler fills the readings in the same order.
    void watch(const char *label, std::vector<const char *> readouts, WatchHandler handler, Info info = {})
    {
        Row *row = place(label, Input{}, std::move(info), /*isToggle=*/true);

        WatchData *watch = new WatchData{trainer_, row->toggle};
        watch->handler = std::move(handler);

        if (readouts.empty())
        {
            row->watch = watch;
            row->box = 0;
            watch->boxes = 1;
        }

        // Not tied to the watch's switch the way sub-rows are: they only show, so locking them while
        // it is on would grey them out.
        for (const char *name : readouts)
        {
            Row *readout = add(RowKind::Readout, name);
            readout->watch = watch;
            readout->box = watch->boxes++;
        }

        watch->shown.assign(watch->boxes, Reading{});
        g_watches.push_back(watch);
        g_toggle_handlers[label] = [watch](Trainer &, bool enable, const Value &, std::string &message)
        { return watch_switch(watch, enable, message); };
    }

    /// A checkbox indented under the option above, with no handler of its own - that option's handler
    /// reads it when it fires. It starts ticked when on is set.
    SubToggle subToggle(const char *label, bool on = false)
    {
        Row *row = add(RowKind::SubToggle, label);
        row->subOn = on;
        row->lock = lastToggle_;
        return SubToggle{&row->subOn};
    }

    /// An Apply button indented under the option above, for a second action on the same subject.
    void subApply(const char *label, ApplyHandler handler)
    {
        Row *row = add(RowKind::SubApply, label);
        row->apply = new ApplyData{trainer_, label, nullptr};
        row->lock = lastToggle_;
        g_apply_handlers[label] = std::move(handler);
    }

    /// As subToggle, for a value rather than a flag. A lookup table on it writes into this input.
    SubInput subInput(const char *label, Input input, Info info = {})
    {
        Row *row = add(RowKind::SubInput, label);
        row->field = make_field(input);
        row->lock = lastToggle_;
        attachInfo(row, info);
        return SubInput{row->field};
    }

    /// Toggles, already declared, that cannot be on together - cheats that patch the same code.
    /// Switching one on first switches the others off, each through its own handler.
    void exclusive(std::initializer_list<const char *> labels)
    {
        std::vector<ToggleData *> group;
        for (const char *label : labels)
            for (ToggleData *data : option_toggles)
                if (data->optionName == label)
                    group.push_back(data);

        for (ToggleData *data : group)
            for (ToggleData *other : group)
                if (other != data)
                    data->rivals.push_back(other);
    }

    /// Blank row, for grouping unrelated options.
    void separator(int height = 5)
    {
        Row *row = add(RowKind::Separator, "");
        row->height = static_cast<float>(height);
    }

private:
    Row *add(RowKind kind, const char *label)
    {
        Row *row = new Row{kind, label};
        g_columns[current_].push_back(row);
        return row;
    }

    /// A hover text, or a lookup table that writes into the row's input.
    void attachInfo(Row *row, const Info &info)
    {
        if (info.isTable())
        {
            row->table = new InfoTableData{trainer_, row->field, info.titleKey, info.columns, info.widths, info.rows};
            g_info_tables.push_back(row->table);
        }
        else if (info.text)
            row->hover = info.text;
    }

    Row *place(const char *label, Input input, Info info, bool isToggle)
    {
        Row *row = add(isToggle ? RowKind::Toggle : RowKind::Apply, label);
        row->field = make_field(input);
        attachInfo(row, info);

        lastToggle_ = nullptr;
        if (isToggle)
        {
            row->toggle = new ToggleData{trainer_, label};
            row->toggle->input = row->field;
            option_toggles.push_back(row->toggle);
            lastToggle_ = row->toggle;
        }
        else
            row->apply = new ApplyData{trainer_, label, row->field};
        return row;
    }

    Trainer *trainer_ = nullptr;
    int current_ = 0;
    ToggleData *lastToggle_ = nullptr; // the option sub-rows are being placed under, when a toggle
};

// The one thing the trainer supplies.
void register_cheats(TrainerUI &ui);

// ============================================================
// The game process
// ============================================================

/// Switches every toggle option back off through its own callback, so each cheat is undone in the
/// game. Run as the window closes, with alerts silenced.
static void turn_off_all_toggles()
{
    trainer_closing = true;

    for (ToggleData *toggle : option_toggles)
    {
        if (!toggle->on)
            continue;

        toggle->on = false;
        toggle_callback(toggle);
    }

    trainer_closing = false;
}

/// The status readout under the cover image.
struct ProcessStatus
{
    std::string exe;
    bool running = false;
    DWORD id = 0;
};

static ProcessStatus g_status;

/// Set by console_control_handler(), which runs on a thread of its own, for the process poll to act
/// on in the UI thread.
static std::atomic<bool> g_console_closing{false};

/// A Debug trainer's console is closing, or got Ctrl+C: the trainer closes as its window would, so
/// every cheat is switched off first, rather than being cut off with the game still patched. The
/// process poll closes the window, main() returns and ends the process; this thread waits for that.
static BOOL WINAPI console_control_handler(DWORD event)
{
    if (event != CTRL_C_EVENT && event != CTRL_BREAK_EVENT && event != CTRL_CLOSE_EVENT)
        return FALSE;
    g_console_closing = true;
    Sleep(INFINITE);
    return TRUE;
}

/// Asks the window to close; open alerts are dismissed first, since closing waits for them.
static void request_close()
{
    g_close_requested = true;
    for (Alert *alert : g_alert_stack)
        alert->open = false;
}

/// Every 0.1 s: prints what a payload logged, and shows a failure - a payload's, or one a cdp page
/// reported - the moment it arrives.
static void take_payload_events()
{
    for (auto &event : g_trainer->takePayloadEvents())
    {
        if (event.failure)
            g_late_failures.push_back({event.origin, std::move(event.text)});
        else
            std::cout << event.text << "\n";
    }
    show_late_failures();
}

/// Once a second: the game's process name, green while it runs and red once it is gone, and its id.
/// Returns false once the trainer is closing.
static bool poll_process()
{
    if (g_console_closing)
    {
        request_close();
        return false;
    }

    std::string details; // a reason is for a click's alert; the status line shows the state
    ProcessStatus status;
    status.running = game_running(g_trainer, details);
    status.exe = narrow(g_trainer->getProcessName());
    status.id = g_trainer->getProcessId();

    if (status.exe != g_status.exe || status.running != g_status.running || status.id != g_status.id)
    {
        g_status = status;
        request_frames(1);
    }
    return true;
}

// ------------------------------------------------------------
// Timers
// ------------------------------------------------------------

static double g_poll_due = 0.0;   // poll_process; 0 once stopped
static double g_events_due = 0.0; // take_payload_events

/// Runs whatever is due. Each is rearmed before it runs, since an alert it opens runs this loop
/// again.
static void run_timers()
{
    const double now = now_seconds();

    if (g_events_due && now >= g_events_due)
    {
        g_events_due = now + 0.1;
        take_payload_events();
    }

    if (g_poll_due && now >= g_poll_due)
    {
        g_poll_due = 0.0;
        if (poll_process())
            g_poll_due = now_seconds() + 1.0;
    }

    for (WatchData *watch : g_watches)
    {
        if (watch->due && now_seconds() >= watch->due)
        {
            watch->due = 0.0;
            watch_poll(watch);
        }
    }
}

/// The soonest a timer is due; 0 for none.
static double next_timer()
{
    double next = 0.0;
    auto consider = [&next](double due)
    {
        if (due && (!next || due < next))
            next = due;
    };
    consider(g_events_due);
    consider(g_poll_due);
    for (WatchData *watch : g_watches)
        consider(watch->due);
    return next;
}

// ============================================================
// Direct3D and the cover image
// ============================================================

static ID3D11Device *g_device = nullptr;
static ID3D11DeviceContext *g_context = nullptr;
static IDXGISwapChain *g_swap_chain = nullptr;
static ID3D11RenderTargetView *g_target = nullptr;
static bool g_occluded = false;
static UINT g_resize_w = 0, g_resize_h = 0;
static UINT g_pending_dpi = 0; // a DPI change to apply before the next frame
static bool g_presented = false;

/// Every how many display refreshes a frame is shown: about 60 a second, whatever the monitor.
static UINT g_sync_interval = 1;

static void create_target()
{
    ID3D11Texture2D *back_buffer = nullptr;
    g_swap_chain->GetBuffer(0, IID_PPV_ARGS(&back_buffer));
    if (back_buffer)
    {
        g_device->CreateRenderTargetView(back_buffer, nullptr, &g_target);
        back_buffer->Release();
    }
}

static void release_target()
{
    if (g_target)
    {
        g_target->Release();
        g_target = nullptr;
    }
}

static void release_device()
{
    release_target();
    if (g_swap_chain)
        g_swap_chain->Release();
    if (g_context)
        g_context->Release();
    if (g_device)
        g_device->Release();
    g_swap_chain = nullptr;
    g_context = nullptr;
    g_device = nullptr;
}

/// A flip-model swap chain where Windows has one (10 and later), the older kind where not; the GPU
/// where there is one, Windows' software renderer (WARP) where not.
static bool create_device()
{
    for (DXGI_SWAP_EFFECT effect : {DXGI_SWAP_EFFECT_FLIP_DISCARD, DXGI_SWAP_EFFECT_DISCARD})
    {
        DXGI_SWAP_CHAIN_DESC sd = {};
        sd.BufferCount = 2;
        sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        sd.OutputWindow = g_hwnd;
        sd.SampleDesc.Count = 1;
        sd.Windowed = TRUE;
        sd.SwapEffect = effect;

        const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0};
        D3D_FEATURE_LEVEL level;
        for (D3D_DRIVER_TYPE driver : {D3D_DRIVER_TYPE_HARDWARE, D3D_DRIVER_TYPE_WARP})
        {
            HRESULT hr = D3D11CreateDeviceAndSwapChain(nullptr, driver, nullptr, 0, levels, 2, D3D11_SDK_VERSION,
                                                       &sd, &g_swap_chain, &g_device, &level, &g_context);
            if (SUCCEEDED(hr))
            {
                // Alt+Enter would make the trainer full screen.
                IDXGIFactory *factory = nullptr;
                if (SUCCEEDED(g_swap_chain->GetParent(IID_PPV_ARGS(&factory))))
                {
                    factory->MakeWindowAssociation(g_hwnd, DXGI_MWA_NO_ALT_ENTER);
                    factory->Release();
                }
                create_target();
                return true;
            }
        }
    }
    return false;
}

static ID3D11ShaderResourceView *g_cover = nullptr;
static ImVec2 g_cover_units; // its size in units
static ImVec2 g_cover_pixels;

/// Decodes the cover (LOGO_IMG) through WIC, fitted into 200 x 300 units - aspect kept, never
/// enlarged - and resampled once to the exact pixels it covers at this
/// DPI, so it is drawn 1:1.
static void load_cover()
{
    if (g_cover)
    {
        g_cover->Release();
        g_cover = nullptr;
    }

    DWORD size = 0;
    const unsigned char *data = load_resource("LOGO_IMG", size);
    if (!data || size == 0)
        return;

    IWICImagingFactory *factory = nullptr;
    IWICStream *stream = nullptr;
    IWICBitmapDecoder *decoder = nullptr;
    IWICBitmapFrameDecode *frame = nullptr;
    IWICBitmapScaler *scaler = nullptr;
    IWICFormatConverter *converter = nullptr;

    UINT iw = 0, ih = 0;
    bool ok = SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))) &&
              SUCCEEDED(factory->CreateStream(&stream)) &&
              SUCCEEDED(stream->InitializeFromMemory(const_cast<BYTE *>(data), size)) &&
              SUCCEEDED(factory->CreateDecoderFromStream(stream, nullptr, WICDecodeMetadataCacheOnDemand, &decoder)) &&
              SUCCEEDED(decoder->GetFrame(0, &frame)) && SUCCEEDED(frame->GetSize(&iw, &ih)) && iw && ih;

    if (ok)
    {
        float fit = ImMin(UI_COVER_W / iw, UI_COVER_H / ih);
        if (fit > 1.0f)
            fit = 1.0f;
        g_cover_units = ImVec2(std::floor(iw * fit + 0.5f), std::floor(ih * fit + 0.5f));
        const UINT pw = ImMax(1u, static_cast<UINT>(g_cover_units.x * g_scale + 0.5f));
        const UINT ph = ImMax(1u, static_cast<UINT>(g_cover_units.y * g_scale + 0.5f));
        g_cover_pixels = ImVec2(static_cast<float>(pw), static_cast<float>(ph));

        ok = SUCCEEDED(factory->CreateBitmapScaler(&scaler)) &&
             (SUCCEEDED(scaler->Initialize(frame, pw, ph, WICBitmapInterpolationModeHighQualityCubic)) ||
              SUCCEEDED(scaler->Initialize(frame, pw, ph, WICBitmapInterpolationModeFant))) &&
             SUCCEEDED(factory->CreateFormatConverter(&converter)) &&
             SUCCEEDED(converter->Initialize(scaler, GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr,
                                             0.0, WICBitmapPaletteTypeCustom));

        std::vector<BYTE> pixels(static_cast<size_t>(pw) * ph * 4);
        if (ok)
            ok = SUCCEEDED(converter->CopyPixels(nullptr, pw * 4, static_cast<UINT>(pixels.size()), pixels.data()));

        if (ok)
        {
            D3D11_TEXTURE2D_DESC desc = {};
            desc.Width = pw;
            desc.Height = ph;
            desc.MipLevels = 1;
            desc.ArraySize = 1;
            desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            desc.SampleDesc.Count = 1;
            desc.Usage = D3D11_USAGE_IMMUTABLE;
            desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            D3D11_SUBRESOURCE_DATA init = {pixels.data(), pw * 4, 0};
            ID3D11Texture2D *texture = nullptr;
            if (SUCCEEDED(g_device->CreateTexture2D(&desc, &init, &texture)))
            {
                g_device->CreateShaderResourceView(texture, nullptr, &g_cover);
                texture->Release();
            }
        }
    }

    for (IUnknown *object : std::initializer_list<IUnknown *>{converter, scaler, frame, decoder, stream, factory})
        if (object)
            object->Release();
}

// ============================================================
// Drawing
// ============================================================

static void update_window_title()
{
    if (!g_hwnd)
        return;

    const std::string title = std::string(t(trainer_app.name)) + " | Game ver." + trainer_app.gameVersion +
                              " | Trainer ver." + trainer_app.trainerVersion;
    SetWindowTextW(g_hwnd, widen(title).c_str());
}

/// Everything that depends on the language: the labels and the widths sized to them follow on the
/// next frame; the title is the window's own.
static void apply_language(const std::string &lang)
{
    language = lang;
    save_language();
    update_window_title();
    request_frames();
}

static float text_units(const char *text) { return ImGui::CalcTextSize(text).x / g_scale; }

/// Where a row's text sits so a 22-unit row centres its line.
static float text_y(float row_y) { return row_y + (UI_OPTION_HEIGHT - ImGui::GetFontSize() / g_scale) * 0.5f; }

static void draw_text(float x, float y, const ImVec4 &col, const char *text)
{
    ImGui::GetWindowDrawList()->AddText(at(x, y), color(col), text);
}

/// Text clipped to [x, right), for a value that may not fit.
static void draw_text_clipped(float x, float y, float right, const ImVec4 &col, const char *text)
{
    const ImVec2 p = at(x, y);
    const ImVec4 clip(p.x, p.y, at(right, 0).x, p.y + ImGui::GetFontSize() + 1);
    ImGui::GetWindowDrawList()->AddText(nullptr, 0.0f, p, color(col), text, nullptr, 0.0f, &clip);
}

static float line_width() { return ImMax(1.0f, std::floor(g_scale)); }

/// What every pressable control is drawn as: a box raised a step above the background, with an edge
/// that lightens under the mouse. rounding is in pixels.
static void draw_control_box(const ImVec2 &p, const ImVec2 &q, bool hovered, bool held, float rounding = px(UI_ROUNDING),
                             ImDrawFlags corners = ImDrawFlags_RoundAll)
{
    ImDrawList *dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p, q, color(held ? theme::control_press : hovered ? theme::control_hover : theme::control),
                      rounding, corners);
    dl->AddRect(p, q, color(hovered ? theme::border_hover : theme::border), rounding, line_width(), corners);
}

/// A switch: a pill as wide as an Apply button and in its colours, with a round knob at the left when
/// off and at the right, on the accent, when on. The knob shrinks a little while pressed. Returns true
/// when clicked.
static bool draw_switch(const char *id, bool on, float x, float y)
{
    const ImVec2 p = at(x, y), q = at(x + UI_BUTTON_WIDTH, y + UI_OPTION_HEIGHT);
    ImGui::SetCursorScreenPos(p);
    const bool pressed = ImGui::InvisibleButton(id, ImVec2(q.x - p.x, q.y - p.y));
    const bool hovered = ImGui::IsItemHovered();
    const bool held = ImGui::IsItemActive();

    ImDrawList *dl = ImGui::GetWindowDrawList();
    const float r = (q.y - p.y) * 0.5f;
    if (on)
        dl->AddRectFilled(p, q, color(held ? theme::accent_press : hovered ? theme::accent_hover : theme::accent), r);
    else
        draw_control_box(p, q, hovered, held, r);

    const float knob = r - px(3) - (held ? px(1) : 0.0f);
    dl->AddCircleFilled(ImVec2(on ? q.x - r : p.x + r, p.y + r), knob, color(on ? theme::knob_on : theme::knob_off));
    return pressed;
}

/// A sub-switch: a checkbox centred on its row, as it is a setting its option reads rather than a cheat
/// of its own. Returns true when clicked.
static bool draw_checkbox(const char *id, bool on, float x, float y)
{
    const ImVec2 hp = at(x, y), hq = at(x + UI_CHECK, y + UI_OPTION_HEIGHT);
    ImGui::SetCursorScreenPos(hp);
    const bool pressed = ImGui::InvisibleButton(id, ImVec2(hq.x - hp.x, hq.y - hp.y));
    const bool hovered = ImGui::IsItemHovered();
    const bool held = ImGui::IsItemActive();

    const float top = y + (UI_OPTION_HEIGHT - UI_CHECK) * 0.5f;
    const ImVec2 p = at(x, top), q = at(x + UI_CHECK, top + UI_CHECK);
    ImDrawList *dl = ImGui::GetWindowDrawList();
    if (on)
    {
        dl->AddRectFilled(p, q, color(held ? theme::accent_press : hovered ? theme::accent_hover : theme::accent), px(4));
        dl->PathLineTo(ImVec2(p.x + px(3.8f), p.y + px(8.2f)));
        dl->PathLineTo(ImVec2(p.x + px(6.8f), p.y + px(11.2f)));
        dl->PathLineTo(ImVec2(p.x + px(12.2f), p.y + px(5.0f)));
        dl->PathStroke(color(theme::knob_on), px(1.8f));
    }
    else
        draw_control_box(p, q, hovered, held, px(4));
    return pressed;
}

/// A button with its caption centred. Returns true when clicked.
static bool draw_button(const char *id, const char *text, float x, float y, float w, float h = UI_OPTION_HEIGHT)
{
    const ImVec2 p = at(x, y), q = at(x + w, y + h);
    ImGui::SetCursorScreenPos(p);
    const bool pressed = ImGui::InvisibleButton(id, ImVec2(q.x - p.x, q.y - p.y));
    draw_control_box(p, q, ImGui::IsItemHovered(), ImGui::IsItemActive());

    // A caption a size down from the labels, so "Apply" keeps a margin in a 50-unit button.
    ImGui::PushFont(nullptr, font_small);
    const ImVec2 size = ImGui::CalcTextSize(text);
    const ImVec2 tp(std::floor(p.x + (q.x - p.x - size.x) * 0.5f), std::floor(p.y + (q.y - p.y - size.y) * 0.5f));
    const ImVec4 clip(p.x + px(2), p.y, q.x - px(2), q.y);
    ImGui::GetWindowDrawList()->AddText(nullptr, 0.0f, tp, color(theme::text), text, nullptr, 0.0f, &clip);
    ImGui::PopFont();
    return pressed;
}

/// The "i" that ends a row with hover text: a circle UI_INFO_SIZE across, from x, centred on the row.
static void draw_info_hover(const char *key, float x, float y)
{
    const ImVec2 p = at(x, y), q = at(x + UI_INFO_SIZE, y + UI_OPTION_HEIGHT);
    ImGui::SetCursorScreenPos(p);
    ImGui::InvisibleButton("##info", ImVec2(q.x - p.x, q.y - p.y));
    const bool hovered = ImGui::IsItemHovered();

    ImDrawList *dl = ImGui::GetWindowDrawList();
    const ImVec2 c(std::floor((p.x + q.x) * 0.5f) + 0.5f, std::floor((p.y + q.y) * 0.5f) + 0.5f);
    const ImU32 col = color(hovered ? theme::text : theme::text_dim);
    dl->AddCircle(c, px(UI_INFO_SIZE * 0.5f), col, 0, ImMax(1.0f, px(1.2f)));
    dl->AddCircleFilled(ImVec2(c.x, c.y - px(3.4f)), px(1.1f), col);
    dl->AddRectFilled(ImVec2(c.x - px(0.9f), c.y - px(1.3f)), ImVec2(c.x + px(0.9f), c.y + px(4.0f)), col);

    if (ImGui::BeginItemTooltip())
    {
        ImGui::PushTextWrapPos(px(360));
        ImGui::TextUnformatted(t(key));
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
}

/// The list button that ends a row with a lookup table. Returns true when clicked.
static bool draw_list_button(const InfoTableData *table, float x, float y)
{
    const ImVec2 p = at(x, y), q = at(x + UI_SLOT, y + UI_OPTION_HEIGHT);
    ImGui::SetCursorScreenPos(p);
    const bool pressed = ImGui::InvisibleButton("##list", ImVec2(q.x - p.x, q.y - p.y));
    const bool hovered = ImGui::IsItemHovered();
    draw_control_box(p, q, hovered, ImGui::IsItemActive());

    ImDrawList *dl = ImGui::GetWindowDrawList();
    const ImU32 col = color(hovered ? theme::text : hex(0xBBBBBB));
    const float cx = (p.x + q.x) * 0.5f, cy = (p.y + q.y) * 0.5f;
    for (int i = -1; i <= 1; ++i)
    {
        const float ly = std::floor(cy + i * px(4.5f));
        dl->AddRectFilled(ImVec2(cx - px(5.5f), ly - px(0.8f)), ImVec2(cx - px(3.9f), ly + px(0.8f)), col);
        dl->AddRectFilled(ImVec2(cx - px(2.4f), ly - px(0.7f)), ImVec2(cx + px(5.5f), ly + px(0.7f)), col);
    }

    if (ImGui::BeginItemTooltip())
    {
        ImGui::TextUnformatted(t(table->titleKey));
        ImGui::EndTooltip();
    }
    return pressed;
}

/// A padlock centred on (cx, cy), for an input that is locked.
static void draw_padlock(float cx, float cy, const ImVec4 &col)
{
    ImDrawList *dl = ImGui::GetWindowDrawList();
    const ImU32 c = color(col);
    const ImVec2 body_p = at(cx - 4, cy - 1), body_q = at(cx + 4, cy + 5);
    dl->AddRectFilled(body_p, body_q, c, px(1));
    dl->PathArcTo(ImVec2((body_p.x + body_q.x) * 0.5f, body_p.y), px(2.6f), IM_PI, IM_PI * 2.0f, 10);
    dl->PathStroke(c, ImMax(1.0f, px(1.3f)));
}

/// A text input's inner margin, so a locked box shows its text exactly where the input did.
constexpr float UI_FIELD_PAD = 7;

/// An option's numeric input. While it takes edits it is sunk below the background, with an edge
/// that lightens under the mouse and turns accent while typed in. Locked - its toggle is on, so the
/// handler has read it, or the option it sits under is - it goes flat with no edge, its text dims
/// behind a padlock, and it takes nothing.
static void draw_field(Field *field, float x, float y, float w, bool locked)
{
    const ImVec2 p = at(x, y), q = at(x + w, y + UI_OPTION_HEIGHT);
    ImDrawList *dl = ImGui::GetWindowDrawList();
    ImGui::SetCursorScreenPos(p);

    if (locked)
    {
        ImGui::InvisibleButton("##locked", ImVec2(q.x - p.x, q.y - p.y));
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetMouseCursor(ImGuiMouseCursor_NotAllowed);
        dl->AddRectFilled(p, q, color(theme::field_flat), px(UI_ROUNDING));
        const float lock_cx = x + w - UI_FIELD_PAD - 4;
        draw_text_clipped(x + UI_FIELD_PAD, text_y(y), lock_cx - 8, theme::text_locked, field->text);
        draw_padlock(lock_cx, y + UI_OPTION_HEIGHT * 0.5f, theme::text_locked);
        return;
    }

    ImGui::SetNextItemWidth(q.x - p.x);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,
                        ImVec2(px(UI_FIELD_PAD), ImMax(0.0f, std::floor((q.y - p.y - ImGui::GetFontSize()) * 0.5f))));
    ImGui::InputText("##field", field->text, sizeof(field->text),
                     ImGuiInputTextFlags_CallbackCharFilter | ImGuiInputTextFlags_AutoSelectAll, filter_number, field);
    ImGui::PopStyleVar();
    const bool active = ImGui::IsItemActive(), hovered = ImGui::IsItemHovered();
    if (ImGui::IsItemDeactivatedAfterEdit())
        clamp_field(field);

    // ImGui drew the edge at rest; under the mouse and while typed in, it is drawn again over that.
    if (active || hovered)
        dl->AddRect(p, q, color(active ? theme::accent : theme::border_hover), px(UI_ROUNDING), line_width());
}

/// A watch's reading: a status, not an input - a pill tinted in its tone, with a dot, as wide as its
/// text up to max_w. Nothing read yet shows a dash.
static void draw_readout(const Reading &reading, float x, float y, float max_w)
{
    if (reading.text.empty())
    {
        draw_text(x + 4, text_y(y), theme::text_locked, "\xE2\x80\x94");
        return;
    }

    const char *text = t(reading.text);
    const ImVec4 tone = tone_color(reading.tone);
    constexpr float pad = 9, dot = 6, dot_gap = 6;
    const float w = ImMin(max_w, pad + dot + dot_gap + text_units(text) + pad);
    const ImVec2 p = at(x, y), q = at(x + w, y + UI_OPTION_HEIGHT);

    ImDrawList *dl = ImGui::GetWindowDrawList();
    const ImVec4 fill = reading.tone == Tone::Neutral ? hex(0xFFFFFF, 0.07f) : ImVec4(tone.x, tone.y, tone.z, 0.15f);
    dl->AddRectFilled(p, q, color(fill), (q.y - p.y) * 0.5f);
    dl->AddCircleFilled(ImVec2(at(x + pad + dot * 0.5f, 0).x, (p.y + q.y) * 0.5f), px(dot * 0.5f),
                        color(reading.tone == Tone::Neutral ? theme::text_dim : tone));
    draw_text_clipped(x + pad + dot + dot_gap, text_y(y), x + w - pad * 0.5f, tone, text);
}

/// A path cut from the left behind an ellipsis until it fits width units: its end is what tells one
/// game's from another.
static std::string fit_from_left(const char *text, float width)
{
    if (text_units(text) <= width)
        return text;
    const char *ellipsis = "\xE2\x80\xA6";
    const float room = width - text_units(ellipsis);
    const char *s = text;
    while (*s && text_units(s) > room)
    {
        ++s;
        while ((*s & 0xC0) == 0x80) // to the next character's first byte
            ++s;
    }
    return std::string(ellipsis) + s;
}

// ------------------------------------------------------------
// Layout
// ------------------------------------------------------------

/// Where a row's parts sit, in units from its column's left edge; a part the row lacks is at -1.
struct RowGeometry
{
    float control = -1, label = 0, box = -1, boxWidth = 0, slot = -1, end = 0;
};

/// The row's parts for a label label_w units wide, each following the last at UI_GAP.
static RowGeometry row_geometry(const Row *row, float label_w)
{
    RowGeometry g;
    float x = 0;
    switch (row->kind)
    {
    case RowKind::Toggle:
    case RowKind::Apply:
        g.control = 0;
        x = UI_BUTTON_WIDTH + UI_GAP;
        break;
    case RowKind::SubToggle:
    case RowKind::SubApply:
        g.control = UI_SUB_INDENT;
        x = UI_SUB_INDENT + (row->kind == RowKind::SubToggle ? UI_CHECK : UI_BUTTON_WIDTH) + UI_GAP;
        break;
    case RowKind::SubInput:
    case RowKind::Readout:
        x = UI_SUB_INDENT;
        break;
    case RowKind::Separator:
        return g;
    }

    g.label = x;
    x += label_w;
    if (row->field || row->watch)
    {
        g.box = x + UI_GAP;
        g.boxWidth = row->field ? UI_INPUT_WIDTH : UI_READOUT_WIDTH;
        x = g.box + g.boxWidth;
    }
    if (row->hover || row->table) // a row with both shows the list button
    {
        g.slot = x + UI_GAP;
        x = g.slot + (row->table ? UI_SLOT : UI_INFO_SIZE);
    }
    g.end = x;
    return g;
}

/// Launch Game's width: its play mark and its caption in whichever language is the wider.
static float launch_button_width()
{
    float caption = 0;
    for (const LanguageChoice &lang : g_language_choices)
        caption = ImMax(caption, text_units(t_in(lang.code, "Launch Game")));
    return 16 + 10 + 8 + caption + 16; // margin, play mark, gap, caption, margin
}

/// The highest a first row goes: UI_TOP_GAP under the language switch, or under a cdp trainer's game
/// path when it shows one.
static float content_top()
{
    float bottom = UI_LANG_EDGE + UI_LANG_HEIGHT;
    if (g_launcher && g_launcher->needsPath)
        bottom += UI_PATH_GAP + font_small;
    return bottom + UI_TOP_GAP;
}

struct ColumnLayout
{
    float x = 0, width = 0;
    bool shown = false; // holds anything
};

struct Layout
{
    float panelWidth = UI_COVER_W; // the cover and the process status under it
    std::vector<ColumnLayout> columns;
    float rowsTop = 0;             // where every column of options starts
    float launchX = 0;             // a cdp trainer's Launch Game, over the first column
    ImVec2 size;                   // the window's client area
};

/// A row under an option: one of its settings, a second action, or one of its readings.
static bool is_sub_row(const Row *row)
{
    return row->kind == RowKind::SubToggle || row->kind == RowKind::SubApply || row->kind == RowKind::SubInput ||
           row->kind == RowKind::Readout;
}

/// Where each row of column c starts down the window, from top: UI_ROW_GAP between every two rows,
/// or UI_SUB_ROW_GAP above a sub-row. bottom receives where the last one ends.
static std::vector<float> layout_rows(size_t c, float top, float &bottom)
{
    float y = top;
    bottom = y;
    std::vector<float> ys;
    const std::vector<Row *> &rows = g_columns[c];
    for (size_t r = 0; r < rows.size(); ++r)
    {
        ys.push_back(y);
        bottom = y + (rows[r]->kind == RowKind::Separator ? rows[r]->height : UI_OPTION_HEIGHT);
        y = bottom + (r + 1 < rows.size() && is_sub_row(rows[r + 1]) ? UI_SUB_ROW_GAP : UI_ROW_GAP);
    }
    return ys;
}

/// The whole window's layout, measured in every language the switch offers so that switching moves
/// nothing: the cover's panel as wide as the cover or its widest status line, each column as wide as
/// its widest row, and the window as large as what it holds plus its margins, and no smaller than
/// UI_MIN_WIDTH by UI_MIN_HEIGHT. The columns of options are centred down the space between
/// UI_TOP_GAP and UI_BOTTOM_GAP as one block - the tallest column's height - and each is top-aligned
/// in it.
static Layout compute_layout()
{
    Layout layout;
    const std::string exe = narrow(g_trainer->getProcessName());
    for (const LanguageChoice &lang : g_language_choices)
    {
        layout.panelWidth = ImMax(layout.panelWidth, text_units(t_in(lang.code, "Process Name:")));
        layout.panelWidth = ImMax(layout.panelWidth, text_units(exe.c_str()));
        layout.panelWidth = ImMax(layout.panelWidth, text_units(t_in(lang.code, "Process ID:")) + 5 + text_units("0000000"));
    }

    // The cover's column keeps the margin below it as on its other sides; the rows keep UI_BOTTOM_GAP.
    float x = UI_MARGIN + layout.panelWidth;
    bool first = true;
    float height = UI_COVER_TOP + g_cover_units.y + UI_STATUS_GAP + UI_STATUS_HEIGHT + UI_MARGIN;
    float tallest = 0; // the tallest column of options
    layout.columns.resize(g_columns.size());
    for (size_t c = 0; c < g_columns.size(); ++c)
    {
        ColumnLayout &col = layout.columns[c];
        for (const LanguageChoice &lang : g_language_choices)
            for (const Row *row : g_columns[c])
                if (row->kind != RowKind::Separator)
                    col.width = ImMax(col.width, row_geometry(row, text_units(t_in(lang.code, row->label.c_str()))).end);
        col.shown = col.width > 0;
        if (!col.shown)
            continue;

        col.x = x + (first ? UI_COVER_GAP : UI_COLUMN_GAP);
        x = col.x + col.width;
        first = false;

        float column_height = 0;
        layout_rows(c, 0.0f, column_height);
        tallest = ImMax(tallest, column_height);
    }
    const float top = content_top();
    height = ImMax(height, top + tallest + UI_BOTTOM_GAP);

    float lang_width = 0;
    for (const LanguageChoice &lang : g_language_choices)
        lang_width += text_units(lang.name) + 24;
    // The language switch shares the top with the cover, and with Launch Game when there is one, so
    // the window is at least wide enough for them side by side.
    float top_width = UI_MARGIN + UI_COVER_W + UI_COVER_GAP + lang_width + UI_LANG_EDGE;
    layout.launchX = UI_MARGIN + layout.panelWidth + UI_COVER_GAP; // where the first column starts
    if (g_launcher)
        top_width = ImMax(top_width, layout.launchX + launch_button_width() + UI_COLUMN_GAP + lang_width + UI_LANG_EDGE);
    layout.size = ImVec2(std::ceil(ImMax(ImMax(x + UI_END_GAP, top_width), UI_MIN_WIDTH)),
                         std::ceil(ImMax(height, UI_MIN_HEIGHT)));
    // What the window has over the tallest column - from the cover's column or the minimum height -
    // goes half above it and half below.
    layout.rowsTop = top + std::floor((layout.size.y - top - UI_BOTTOM_GAP - tallest) * 0.5f);
    return layout;
}

/// The window's client area in units, set by size_window_to_content() before it is shown.
static ImVec2 g_client_units(800, 600);

// ------------------------------------------------------------
// The window's parts
// ------------------------------------------------------------

/// English and Chinese, as one segmented control at the top right.
static void draw_language_switch()
{
    constexpr float pad = 12;

    float total = 0;
    for (const LanguageChoice &choice : g_language_choices)
        total += text_units(choice.name) + pad * 2;

    const float right = g_client_units.x - UI_LANG_EDGE;
    float x = right - total;
    const float y = UI_LANG_EDGE;

    ImDrawList *dl = ImGui::GetWindowDrawList();
    const ImVec2 p = at(x, y), q = at(right, y + UI_LANG_HEIGHT);
    dl->AddRectFilled(p, q, color(theme::control), px(UI_ROUNDING));
    dl->AddRect(p, q, color(theme::border), px(UI_ROUNDING), line_width());

    for (const LanguageChoice &choice : g_language_choices)
    {
        const float w = text_units(choice.name) + pad * 2;
        const bool current = language == choice.code;
        const ImVec2 a = at(x, y), b = at(x + w, y + UI_LANG_HEIGHT);
        ImGui::PushID(choice.code);
        ImGui::SetCursorScreenPos(a);
        const bool pressed = ImGui::InvisibleButton("##lang", ImVec2(b.x - a.x, b.y - a.y));
        const bool hovered = ImGui::IsItemHovered();
        ImGui::PopID();

        if (current)
            dl->AddRectFilled(ImVec2(a.x + px(2), a.y + px(2)), ImVec2(b.x - px(2), b.y - px(2)), color(theme::accent),
                              px(UI_ROUNDING - 1));
        const ImVec4 col = current ? theme::knob_on : hovered ? theme::text : hex(0xAAAAAA);
        const ImVec2 size = ImGui::CalcTextSize(choice.name);
        dl->AddText(ImVec2(std::floor(a.x + (b.x - a.x - size.x) * 0.5f), std::floor(a.y + (b.y - a.y - size.y) * 0.5f)),
                    color(col), choice.name);

        if (pressed && !current)
        {
            const std::string code = choice.code;
            g_pending.push_back([code] { apply_language(code); });
        }
        x += w;
    }
}

/// The cover image at the top left, and the process status under it.
static void draw_cover_and_status(float panel_width)
{
    ImDrawList *dl = ImGui::GetWindowDrawList();
    if (g_cover)
    {
        const ImVec2 p = at(UI_MARGIN, UI_COVER_TOP);
        dl->AddImageRounded(ImTextureRef((ImTextureID)(intptr_t)g_cover), p,
                            ImVec2(p.x + g_cover_pixels.x, p.y + g_cover_pixels.y), ImVec2(0, 0), ImVec2(1, 1),
                            IM_COL32_WHITE, px(6));
    }

    const float y = UI_COVER_TOP + g_cover_units.y + UI_STATUS_GAP;
    draw_text(UI_MARGIN, y, theme::text_dim, t("Process Name:"));
    draw_text_clipped(UI_MARGIN, y + font_size + 10, UI_MARGIN + panel_width, g_status.running ? theme::good : theme::bad,
                      g_status.exe.c_str());

    const char *id_label = t("Process ID:");
    const float id_y = y + font_size + 45;
    draw_text(UI_MARGIN, id_y, theme::text_dim, id_label);
    const std::string id = g_status.id ? std::to_string(g_status.id) : "N/A";
    draw_text(UI_MARGIN + text_units(id_label) + 5, id_y, theme::text, id.c_str());
}

/// A folder, 14 units wide and 11 high, centred on cx, cy.
static void draw_folder_icon(float cx, float cy, const ImVec4 &c)
{
    ImDrawList *dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(at(cx - 7, cy - 5.5f), at(cx - 1.5f, cy - 2), color(c), px(1.5f)); // its tab
    dl->AddRectFilled(at(cx - 7, cy - 3.5f), at(cx + 7, cy + 5.5f), color(c), px(1.5f));
}

/// A cdp trainer's launcher from x, over the first column: Launch Game, level with the language
/// switch, and under it - when the launch needs one - the game's path a size down and dim, which
/// brightens under the cursor and opens the file picker when clicked. With no path yet, it asks for
/// one.
static void draw_launcher(float x)
{
    Launcher *launcher = g_launcher;
    ImDrawList *dl = ImGui::GetWindowDrawList();
    ImGui::PushID("launcher");

    // The window's one filled button: everything else waits on it.
    const float y = UI_LANG_EDGE, w = launch_button_width();
    const ImVec2 p = at(x, y), q = at(x + w, y + UI_LANG_HEIGHT);
    ImGui::SetCursorScreenPos(p);
    if (ImGui::InvisibleButton("##launch", ImVec2(q.x - p.x, q.y - p.y)))
        g_pending.push_back(launcher->launch);
    const bool hovered = ImGui::IsItemHovered(), held = ImGui::IsItemActive();
    dl->AddRectFilled(p, q, color(held ? theme::accent_press : hovered ? theme::accent_hover : theme::accent),
                      px(UI_ROUNDING));
    const char *caption = t("Launch Game");
    const float cx = x + std::floor((w - 18 - text_units(caption)) * 0.5f), cy = y + UI_LANG_HEIGHT * 0.5f;
    dl->AddTriangleFilled(at(cx + 1.5f, cy - 5), at(cx + 1.5f, cy + 5), at(cx + 10, cy), color(theme::knob_on));
    draw_text(cx + 18, y + (UI_LANG_HEIGHT - ImGui::GetFontSize() / g_scale) * 0.5f, theme::knob_on, caption);

    if (launcher->needsPath)
    {
        ImGui::PushFont(nullptr, font_small);
        const float py = y + UI_LANG_HEIGHT + UI_PATH_GAP, text_x = x + 14 + 7; // the folder, then a gap
        const float room = g_client_units.x - UI_END_GAP - text_x;
        const char *shown = launcher->path[0] ? launcher->path : t("Select Game Executable");
        const bool cut = text_units(shown) > room;
        ImGui::SetCursorScreenPos(at(x, py));
        const bool pressed =
            ImGui::InvisibleButton("##path", ImVec2(px(text_x - x + ImMin(room, text_units(shown))), px(font_small)));
        const bool path_hovered = ImGui::IsItemHovered();
        if (path_hovered)
            ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        const ImVec4 &col = path_hovered ? theme::text : theme::text_dim;
        draw_folder_icon(x + 7, py + font_small * 0.5f, col);
        draw_text(text_x, py, col, fit_from_left(shown, room).c_str());
        ImGui::PopFont();

        if (cut && launcher->path[0] && ImGui::BeginItemTooltip())
        {
            ImGui::TextUnformatted(launcher->path);
            ImGui::EndTooltip();
        }
        if (pressed)
            g_pending.push_back(launcher->browse);
    }
    ImGui::PopID();
}

static void draw_row(Row *row, float x, float y)
{
    const bool locked_row = row->lock && row->lock->on;
    ImGui::PushID(row);
    ImGui::BeginDisabled(locked_row);

    const char *label = t(row->label);
    const RowGeometry g = row_geometry(row, text_units(label));

    switch (row->kind)
    {
    case RowKind::Toggle:
        if (draw_switch("##switch", row->toggle->on, x + g.control, y))
        {
            ToggleData *toggle = row->toggle;
            toggle->on = !toggle->on;
            g_pending.push_back([toggle] { toggle_callback(toggle); });
        }
        break;
    case RowKind::SubToggle:
        if (draw_checkbox("##check", row->subOn, x + g.control, y))
            row->subOn = !row->subOn;
        break;
    case RowKind::Apply:
    case RowKind::SubApply:
        if (draw_button("##apply", t("Apply"), x + g.control, y, UI_BUTTON_WIDTH))
        {
            ApplyData *apply = row->apply;
            g_pending.push_back([apply] { apply_callback(apply); });
        }
        break;
    default:
        break;
    }

    draw_text(x + g.label, text_y(y), theme::text, label);

    // A toggle's own input locks while it is on: it is what the handler read.
    if (row->field)
        draw_field(row->field, x + g.box, y, g.boxWidth, locked_row || (row->toggle && row->toggle->on));
    else if (row->watch)
        draw_readout(row->watch->shown[row->box], x + g.box, y, g.boxWidth);

    if (row->table)
    {
        if (draw_list_button(row->table, x + g.slot, y))
        {
            InfoTableData *table = row->table;
            g_pending.push_back([table] { info_table_callback(table); });
        }
    }
    else if (row->hover)
        draw_info_hover(row->hover, x + g.slot, y);

    ImGui::EndDisabled();
    ImGui::PopID();
}

/// The lines that tie an option's rows to it, in column c at x: a trunk from under the option, a branch
/// to each row, the last one curved. Drawn before the rows, so under them.
static void draw_sub_tree(size_t c, float x, const std::vector<float> &ys)
{
    const std::vector<Row *> &rows = g_columns[c];
    ImDrawList *dl = ImGui::GetWindowDrawList();
    const float w = line_width();
    const float off = std::fmod(w, 2.0f) == 1.0f ? 0.5f : 0.0f; // an odd width on the pixel's centre
    const ImU32 col = color(hex(0x555555));
    const float X = std::floor(at(x + UI_BUTTON_WIDTH * 0.5f, 0).x) + off; // under the option's control
    const float end = std::floor(at(x + UI_SUB_INDENT - 6, 0).x);
    const float R = px(6);
    const float mid = UI_OPTION_HEIGHT * 0.5f;

    for (size_t i = 0; i + 1 < rows.size(); ++i)
    {
        if (is_sub_row(rows[i]) || !is_sub_row(rows[i + 1]))
            continue;
        size_t j = i + 1;
        while (j + 1 < rows.size() && is_sub_row(rows[j + 1]))
            ++j;

        for (size_t k = i + 1; k < j; ++k)
        {
            const float Y = std::floor(at(0, ys[k] + mid).y) + off;
            dl->AddLine(ImVec2(X, Y), ImVec2(end, Y), col, w);
        }
        const float top = std::floor(at(0, ys[i] + UI_OPTION_HEIGHT + 3).y);
        const float Y = std::floor(at(0, ys[j] + mid).y) + off;
        dl->PathLineTo(ImVec2(X, top));
        dl->PathLineTo(ImVec2(X, Y - R));
        dl->PathArcTo(ImVec2(X + R, Y - R), R, IM_PI, IM_PI * 0.5f, 8);
        dl->PathLineTo(ImVec2(end, Y));
        dl->PathStroke(col, w);
        i = j;
    }
}

static void draw_main_window()
{
    const ImGuiViewport *viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(viewport->Pos);
    ImGui::SetNextWindowSize(viewport->Size);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::Begin("##trainer", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                     ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoBackground |
                     ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar(3);

    const Layout layout = compute_layout();

    draw_language_switch();
    if (g_launcher)
        draw_launcher(layout.launchX);
    draw_cover_and_status(layout.panelWidth);

    for (size_t c = 0; c < g_columns.size(); ++c)
    {
        const ColumnLayout &col = layout.columns[c];
        if (!col.shown)
            continue;
        float bottom = 0;
        const std::vector<float> ys = layout_rows(c, layout.rowsTop, bottom);
        draw_sub_tree(c, col.x, ys);
        for (size_t r = 0; r < g_columns[c].size(); ++r)
            if (g_columns[c][r]->kind != RowKind::Separator)
                draw_row(g_columns[c][r], col.x, ys[r]);
    }

    ImGui::SetCursorScreenPos(ImVec2(0, 0));
    ImGui::Dummy(ImVec2(0, 0));
    ImGui::End();
}

/// The open lookup tables, each a window inside the trainer's, centred on it when it opens and sized
/// to its columns and rows, up to UI_TABLE_MAX_HEIGHT; past that it scrolls. Clicking a row writes
/// its first field into the input; double-clicking also closes the window.
static void draw_info_tables()
{
    const ImGuiViewport *viewport = ImGui::GetMainViewport();
    const ImGuiStyle &style = ImGui::GetStyle();
    for (size_t i = 0; i < g_info_tables.size(); ++i)
    {
        InfoTableData *table = g_info_tables[i];
        if (!table->open)
            continue;

        // Its size as it appears, in pixels: the header and every row, plus the title bar and the
        // window's padding, with room for the scrollbar only when the rows need one. Never narrower
        // than its title and close button.
        const char *title_text = t(table->titleKey);
        const float row = ImGui::GetTextLineHeight() + style.CellPadding.y * 2;
        const float rows_h = row * static_cast<float>(table->items.size() + 1);
        // 2 pixels spare, so rounding at any DPI cannot leave the rows a pixel short of fitting and
        // put up a scrollbar for it.
        const float chrome_h = ImGui::GetFrameHeight() + style.WindowPadding.y * 2 + 2.0f;
        const float max_h = ImMin(px(UI_TABLE_MAX_HEIGHT), viewport->Size.y - px(20));
        float list_w = chrome_h + rows_h > max_h ? UI_TABLE_SCROLLBAR_SIZE : 0.0f;
        for (int width : table->widths)
            list_w += static_cast<float>(width);
        const float title_w = ImGui::CalcTextSize(title_text).x + style.FramePadding.x * 4 + ImGui::GetFrameHeight();
        const float w = ImMax(px(list_w), title_w) + style.WindowPadding.x * 2;
        ImGui::SetNextWindowSize(ImVec2(ImMin(w, viewport->Size.x - px(20)), ImMin(chrome_h + rows_h, max_h)),
                                 ImGuiCond_Appearing);
        ImGui::SetNextWindowPos(viewport->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
        if (table->raise)
        {
            ImGui::SetNextWindowFocus();
            table->raise = false;
        }

        const std::string title = std::string(title_text) + "###lookup" + std::to_string(i);
        bool open = true;
        if (ImGui::Begin(title.c_str(), &open, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings))
        {
            const int columns = static_cast<int>(table->columns.size());
            const ImGuiTableFlags flags = ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV |
                                          ImGuiTableFlags_SizingFixedFit;
            if (columns > 0 && ImGui::BeginTable("##rows", columns, flags))
            {
                ImGui::TableSetupScrollFreeze(0, 1);
                for (int c = 0; c < columns; ++c)
                    ImGui::TableSetupColumn(t(table->columns[c]), ImGuiTableColumnFlags_WidthFixed,
                                            c < static_cast<int>(table->widths.size()) ? px(static_cast<float>(table->widths[c])) - style.CellPadding.x * 2 : 0.0f);

                // The column names as labels, dim like the window's other labels: not
                // TableHeadersRow(), whose headers are buttons - lit on hover and press - for sorting
                // and reordering, which these tables do not do.
                ImGui::TableNextRow(ImGuiTableRowFlags_Headers);
                ImGui::PushStyleColor(ImGuiCol_Text, theme::text_dim);
                for (int c = 0; c < columns; ++c)
                    if (ImGui::TableSetColumnIndex(c))
                        ImGui::TextUnformatted(t(table->columns[c]));
                ImGui::PopStyleColor();

                ImGuiListClipper clipper;
                clipper.Begin(static_cast<int>(table->items.size()));
                while (clipper.Step())
                {
                    for (int r = clipper.DisplayStart; r < clipper.DisplayEnd; ++r)
                    {
                        const std::vector<std::string> &item = table->items[r];
                        ImGui::TableNextRow();
                        ImGui::TableSetColumnIndex(0);
                        ImGui::PushID(r);
                        if (ImGui::Selectable(item[0].c_str(), table->selected == r,
                                              ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowDoubleClick))
                        {
                            table->selected = r;
                            if (table->input)
                                set_field(table->input, item[0]);
                            if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
                                open = false;
                        }
                        ImGui::PopID();
                        for (int c = 1; c < columns && c < static_cast<int>(item.size()); ++c)
                        {
                            ImGui::TableSetColumnIndex(c);
                            ImGui::TextUnformatted(item[c].c_str());
                        }
                    }
                }
                ImGui::EndTable();
            }
        }
        ImGui::End();
        if (!open)
            table->open = false;
    }
}

/// The innermost alert, as a dialog that blocks the window behind it.
static void draw_alert()
{
    if (g_alert_stack.empty())
        return;

    Alert *alert = g_alert_stack.back();
    const ImGuiViewport *viewport = ImGui::GetMainViewport();
    if (!ImGui::IsPopupOpen("##alert"))
        ImGui::OpenPopup("##alert");

    const float width = ImMin(px(460), viewport->Size.x - px(40));
    ImGui::SetNextWindowPos(viewport->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(width, 0.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(px(18), px(16)));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, px(8));
    if (ImGui::BeginPopupModal("##alert", nullptr,
                               ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                                   ImGuiWindowFlags_NoSavedSettings))
    {
        ImDrawList *dl = ImGui::GetWindowDrawList();
        const ImVec2 origin = ImGui::GetCursorScreenPos();
        const float icon = px(22);
        const ImVec2 c(origin.x + icon * 0.5f, origin.y + icon * 0.5f);
        dl->AddCircleFilled(c, icon * 0.5f, color(theme::warning));
        dl->AddRectFilled(ImVec2(c.x - px(1.2f), c.y - px(6.0f)), ImVec2(c.x + px(1.2f), c.y + px(2.2f)), IM_COL32(28, 28, 28, 255));
        dl->AddCircleFilled(ImVec2(c.x, c.y + px(5.0f)), px(1.4f), IM_COL32(28, 28, 28, 255));

        const float text_x = icon + px(14);
        const float text_w = ImGui::GetContentRegionAvail().x - text_x;
        const float text_h = ImGui::CalcTextSize(alert->text.c_str(), nullptr, false, text_w).y;
        const float max_h = viewport->Size.y * 0.6f;

        ImGui::SetCursorScreenPos(ImVec2(origin.x + text_x, origin.y));
        ImGui::BeginChild("##message", ImVec2(text_w, ImMin(text_h, max_h) + px(2)), ImGuiChildFlags_None,
                          text_h > max_h ? ImGuiWindowFlags_None : ImGuiWindowFlags_NoScrollbar);
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextUnformatted(alert->text.c_str());
        ImGui::PopTextWrapPos();
        ImGui::EndChild();

        ImGui::Dummy(ImVec2(0, px(6)));
        const float button_w = 90;
        const ImVec2 here = ImGui::GetCursorScreenPos();
        const ImVec2 b = ImVec2(here.x + ImGui::GetContentRegionAvail().x - px(button_w), here.y);
        ImGui::SetCursorScreenPos(b);
        const bool clicked = ImGui::InvisibleButton("##ok", ImVec2(px(button_w), px(26)));
        const bool hovered = ImGui::IsItemHovered();
        dl->AddRectFilled(b, ImVec2(b.x + px(button_w), b.y + px(26)), color(hovered ? theme::accent_hover : theme::accent),
                          px(UI_ROUNDING));
        const ImVec2 ts = ImGui::CalcTextSize("OK");
        dl->AddText(ImVec2(std::floor(b.x + (px(button_w) - ts.x) * 0.5f), std::floor(b.y + (px(26) - ts.y) * 0.5f)),
                    IM_COL32_WHITE, "OK");

        if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_C))
            ImGui::SetClipboardText(alert->text.c_str());

        if (clicked || ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false) ||
            ImGui::IsKeyPressed(ImGuiKey_Escape, false) || ImGui::IsKeyPressed(ImGuiKey_Space, false))
        {
            alert->open = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar(2);
}

// ============================================================
// Frames and the event loop
// ============================================================

static void apply_dpi(UINT dpi)
{
    g_scale = dpi / 96.0f;
    apply_style(g_scale);
    load_cover();
}

/// When the caret of the input being edited next turns on or off; 0 when none is being edited.
static double caret_change()
{
    ImGuiContext &g = *GImGui;
    if (!g.InputTextState.ID || g.ActiveId != g.InputTextState.ID || !g.IO.ConfigInputTextCursorBlink)
        return 0.0;
    const float anim = g.InputTextState.CursorAnim;
    if (anim < 0.0f)
        return now_seconds() - anim;
    const float phase = ImFmod(anim, 1.20f);
    return now_seconds() + (phase <= 0.80f ? 0.80f - phase : 1.20f - phase) + 0.005;
}

static void render_frame()
{
    if (!g_hwnd || !g_swap_chain)
        return;

    if (g_occluded)
    {
        if (g_swap_chain->Present(0, DXGI_PRESENT_TEST) == DXGI_STATUS_OCCLUDED)
        {
            // Minimised: nothing to draw until Windows shows the window again.
            g_frames_wanted = 0;
            g_active_until = 0.0;
            return;
        }
        g_occluded = false;
    }

    if (g_pending_dpi)
    {
        apply_dpi(g_pending_dpi);
        g_pending_dpi = 0;
    }

    if (g_resize_w && g_resize_h)
    {
        release_target();
        g_swap_chain->ResizeBuffers(0, g_resize_w, g_resize_h, DXGI_FORMAT_UNKNOWN, 0);
        g_resize_w = g_resize_h = 0;
        create_target();
    }

    ImGui_ImplDX11_NewFrame();
    ImGui_ImplWin32_NewFrame();
    ImGui::NewFrame();

    draw_main_window();
    draw_info_tables();
    draw_alert();

    ImGui::Render();
    const float clear[4] = {theme::background.x, theme::background.y, theme::background.z, 1.0f};
    g_context->OMSetRenderTargets(1, &g_target, nullptr);
    g_context->ClearRenderTargetView(g_target, clear);
    ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());

    const HRESULT hr = g_swap_chain->Present(g_sync_interval, 0);
    g_occluded = hr == DXGI_STATUS_OCCLUDED;
    g_presented = true;
    if (g_frames_wanted > 0)
        --g_frames_wanted;
    g_caret_due = caret_change();

    if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET)
    {
        // A driver update or reset took the device: start over on a new one.
        ImGui_ImplDX11_Shutdown();
        if (g_cover)
        {
            g_cover->Release();
            g_cover = nullptr;
        }
        release_device();
        if (create_device())
        {
            ImGui_ImplDX11_Init(g_device, g_context);
            load_cover();
        }
        request_frames();
    }
}

static bool frame_due()
{
    const double now = now_seconds();
    return g_frames_wanted > 0 || now < g_active_until || (g_caret_due && now >= g_caret_due) || g_pending_dpi;
}

/// Sleeps until a message arrives or the next frame or timer is due.
static void wait_for_work()
{
    if (frame_due())
        return; // Present() paces a frame to the display already

    const double now = now_seconds();
    double wake = next_timer();
    if (g_caret_due && (!wake || g_caret_due < wake))
        wake = g_caret_due;
    if (g_active_until > now && (!wake || g_active_until < wake))
        wake = g_active_until;

    DWORD timeout = INFINITE;
    if (wake)
        timeout = wake <= now ? 0 : static_cast<DWORD>(std::ceil((wake - now) * 1000.0));
    MsgWaitForMultipleObjectsEx(0, nullptr, timeout, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
}

/// Switches every cheat off and closes the window; the loop ends on the WM_QUIT that follows.
static void close_window()
{
    g_close_requested = false;
    turn_off_all_toggles();
    g_poll_due = g_events_due = 0.0;
    for (WatchData *watch : g_watches)
        watch->due = 0.0;
    HWND hwnd = g_hwnd;
    g_hwnd = nullptr;
    DestroyWindow(hwnd);
}

/// Runs the window until done(): the whole run for main(), one alert's life for trainer_alert().
/// Only the outermost loop runs clicks and closes the window - an alert blocks both, as a modal
/// dialog does.
static void event_loop(const std::function<bool()> &done, bool outermost)
{
    while (!g_quit && !done())
    {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
        {
            if (msg.message == WM_QUIT)
            {
                g_quit = true;
                break;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (g_quit)
            break;

        run_timers();
        if (done())
            break;

        if (outermost && g_close_requested && g_hwnd)
        {
            close_window();
            continue;
        }

        if (frame_due())
            render_frame();

        if (outermost && !g_pending.empty())
        {
            std::vector<std::function<void()>> pending;
            pending.swap(g_pending);
            for (auto &action : pending)
                action();
            keep_active(0.5); // what the handlers changed, and the input that arrived meanwhile
            continue;
        }

        wait_for_work();
    }
}

/// The user's own input, and the window's focus and size: what keeps frames coming for a second, to
/// cover hover delays, a press and a tooltip. Anything else Windows sends draws nothing.
static bool is_input(UINT msg)
{
    return (msg >= WM_MOUSEFIRST && msg <= WM_MOUSELAST) || msg == WM_MOUSELEAVE || (msg >= WM_KEYFIRST && msg <= WM_KEYLAST) ||
           (msg >= WM_IME_STARTCOMPOSITION && msg <= WM_IME_KEYLAST) || (msg >= WM_IME_SETCONTEXT && msg <= WM_IME_KEYUP) ||
           msg == WM_SETFOCUS || msg == WM_KILLFOCUS || msg == WM_ACTIVATE || msg == WM_SIZE || msg == WM_DPICHANGED;
}

static void update_sync_interval()
{
    DWM_TIMING_INFO timing = {sizeof(timing)};
    g_sync_interval = 1;
    if (SUCCEEDED(DwmGetCompositionTimingInfo(nullptr, &timing)) && timing.rateRefresh.uiDenominator)
    {
        const double hz = static_cast<double>(timing.rateRefresh.uiNumerator) / timing.rateRefresh.uiDenominator;
        g_sync_interval = static_cast<UINT>(ImClamp(static_cast<int>(hz / 60.0 + 0.5), 1, 4));
    }
}

static LRESULT WINAPI window_proc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (is_input(msg))
        keep_active(1.0);
    if (msg == WM_DISPLAYCHANGE || msg == WM_DPICHANGED)
        update_sync_interval();

    if (ImGui::GetCurrentContext() && ImGui_ImplWin32_WndProcHandler(hwnd, msg, wParam, lParam))
        return true;

    switch (msg)
    {
    case WM_SIZE:
        if (wParam != SIZE_MINIMIZED)
        {
            g_resize_w = LOWORD(lParam);
            g_resize_h = HIWORD(lParam);
        }
        return 0;
    case WM_DPICHANGED:
    {
        // Keep the client area as many units across at the new scale, where Windows suggests.
        const UINT dpi = HIWORD(wParam);
        const RECT *suggested = reinterpret_cast<const RECT *>(lParam);
        RECT rect = {0, 0, static_cast<LONG>(g_client_units.x * dpi / 96.0f + 0.5f),
                     static_cast<LONG>(g_client_units.y * dpi / 96.0f + 0.5f)};
        AdjustWindowRectExForDpi(&rect, static_cast<DWORD>(GetWindowLongPtrW(hwnd, GWL_STYLE)), FALSE, 0, dpi);
        SetWindowPos(hwnd, nullptr, suggested->left, suggested->top, rect.right - rect.left, rect.bottom - rect.top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        g_pending_dpi = dpi;
        return 0;
    }
    case WM_PAINT:
    {
        PAINTSTRUCT ps;
        BeginPaint(hwnd, &ps);
        EndPaint(hwnd, &ps);
        request_frames(1);
        return 0;
    }
    case WM_ERASEBKGND:
        if (g_presented)
            return 1; // Direct3D covers it; erasing would flash the background
        break;
    case WM_SYSCOMMAND:
        if ((wParam & 0xfff0) == SC_KEYMENU) // no Alt menu
            return 0;
        break;
    case WM_CLOSE:
        // An alert blocks the window, close button included, as a modal dialog does.
        if (g_alerts_open == 0)
            g_close_requested = true;
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static bool create_window()
{
    const HINSTANCE instance = GetModuleHandleW(nullptr);
    const HMONITOR monitor = MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
    g_scale = ImGui_ImplWin32_GetDpiScaleForMonitor(monitor);
    const UINT dpi = static_cast<UINT>(g_scale * 96.0f + 0.5f);

    WNDCLASSEXW wc = {sizeof(wc)};
    wc.style = CS_CLASSDC;
    wc.lpfnWndProc = window_proc;
    wc.hInstance = instance;
    wc.hIcon = static_cast<HICON>(LoadImageA(instance, "APP_ICON", IMAGE_ICON, GetSystemMetricsForDpi(SM_CXICON, dpi),
                                             GetSystemMetricsForDpi(SM_CYICON, dpi), 0));
    wc.hIconSm = static_cast<HICON>(LoadImageA(instance, "APP_ICON", IMAGE_ICON, GetSystemMetricsForDpi(SM_CXSMICON, dpi),
                                               GetSystemMetricsForDpi(SM_CYSMICON, dpi), 0));
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = CreateSolidBrush(RGB(0x1C, 0x1C, 0x1C));
    wc.lpszClassName = L"GCMTrainer";
    RegisterClassExW(&wc);

    // A fixed size, but not known yet: the window is made hidden, on the primary monitor, and
    // size_window_to_content() sizes and places it before it is shown.
    const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    RECT rect = {0, 0, static_cast<LONG>(g_client_units.x * g_scale + 0.5f),
                 static_cast<LONG>(g_client_units.y * g_scale + 0.5f)};
    AdjustWindowRectExForDpi(&rect, style, FALSE, 0, dpi);
    MONITORINFO info = {sizeof(info)};
    GetMonitorInfoW(monitor, &info);

    g_hwnd = CreateWindowExW(0, wc.lpszClassName, L"", style, info.rcWork.left, info.rcWork.top, rect.right - rect.left,
                             rect.bottom - rect.top, nullptr, nullptr, instance, nullptr);
    if (!g_hwnd)
        return false;

    // A dark title bar, and on Windows 11 one the colour of the window.
    const BOOL dark = TRUE;
    DwmSetWindowAttribute(g_hwnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark, sizeof(dark));
    const COLORREF caption = RGB(0x1C, 0x1C, 0x1C), caption_text = RGB(0xE8, 0xE8, 0xE8);
    DwmSetWindowAttribute(g_hwnd, 35 /* DWMWA_CAPTION_COLOR */, &caption, sizeof(caption));
    DwmSetWindowAttribute(g_hwnd, 36 /* DWMWA_TEXT_COLOR */, &caption_text, sizeof(caption_text));
    return true;
}

/// Sizes the window to its layout and centres it on its monitor's work area. Text is measured with the
/// font, so the layout is worked out in a frame of its own, drawn to nothing; called before the window
/// is shown.
static void size_window_to_content()
{
    ImGui_ImplDX11_NewFrame();
    ImGui_ImplWin32_NewFrame();
    ImGui::NewFrame();
    g_client_units = compute_layout().size;
    ImGui::EndFrame();

    const DWORD style = static_cast<DWORD>(GetWindowLongPtrW(g_hwnd, GWL_STYLE));
    const UINT dpi = static_cast<UINT>(g_scale * 96.0f + 0.5f);
    RECT rect = {0, 0, static_cast<LONG>(g_client_units.x * g_scale + 0.5f),
                 static_cast<LONG>(g_client_units.y * g_scale + 0.5f)};
    AdjustWindowRectExForDpi(&rect, style, FALSE, 0, dpi);
    const int w = rect.right - rect.left, h = rect.bottom - rect.top;

    MONITORINFO info = {sizeof(info)};
    GetMonitorInfoW(MonitorFromWindow(g_hwnd, MONITOR_DEFAULTTOPRIMARY), &info);
    const RECT &work = info.rcWork;
    const int x = ImMax(static_cast<int>(work.left), static_cast<int>(work.left + ((work.right - work.left) - w) / 2));
    const int y = ImMax(static_cast<int>(work.top), static_cast<int>(work.top + ((work.bottom - work.top) - h) / 2));
    SetWindowPos(g_hwnd, nullptr, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
}

/// The embedded Noto Sans SC subset. ImGui draws a glyph the subset lacks as "?", which is why an
/// imgui build adds ASCII and the language names to it (see add_trainer()).
static void load_font()
{
    DWORD size = 0;
    const unsigned char *data = load_resource("FONT_TTF", size);
    ImFontConfig config;
    config.FontDataOwnedByAtlas = false; // the resource outlives the atlas
    std::snprintf(config.Name, sizeof(config.Name), "Noto Sans SC");
    ImGui::GetIO().Fonts->AddFontFromMemoryTTF(const_cast<unsigned char *>(data), static_cast<int>(size), font_line, &config);
}

int main(int argc, char **argv)
{
    (void)argc;
    (void)argv;

    // A Debug build's output, redirected to a file while an agent tests the trainer
    // (scripts/trainer_making/start_trainer.ps1), is written line by line rather than when the
    // buffer fills; a console shows it the same either way.
    std::cout << std::unitbuf;

    Trainer trainer;
    load_language();
    load_translations("TRANSLATION_JSON");
    SetConsoleCtrlHandler(console_control_handler, TRUE);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE); // WIC, the browse dialog

    ImGui_ImplWin32_EnableDpiAwareness();
    if (!create_window() || !create_device())
    {
        MessageBoxW(nullptr, L"The trainer window could not be created (Direct3D 11).", L"Trainer", MB_ICONERROR);
        return 1;
    }

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO &io = ImGui::GetIO();
    io.IniFilename = nullptr; // nothing written beside the trainer
    io.LogFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    load_font();
    apply_style(g_scale);
    ImGui_ImplWin32_Init(g_hwnd);
    ImGui_ImplDX11_Init(g_device, g_context);
    load_cover();

    g_trainer = &trainer;
    place_game_launcher(trainer);
    TrainerUI ui(&trainer);
    register_cheats(ui);

    update_window_title();
    update_sync_interval();
    size_window_to_content();
    ShowWindow(g_hwnd, SW_SHOWDEFAULT);
    UpdateWindow(g_hwnd);
    keep_active(1.0);
    request_frames();

    // What the game side says outside its answers: a payload's log and failures after an answer, a
    // cdp page's failures. A trainer with neither simply never has any.
    g_poll_due = g_events_due = now_seconds();
    event_loop([] { return false; }, true);

    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    if (g_cover)
        g_cover->Release();
    release_device();
    CoUninitialize();
    return 0;
}
