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
//           "Restart Level"                              // info tooltip; needs INFO_ICON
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
//       // so they lock while it is on - as the toggle's own input does. A sub-toggle can start on.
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
//       // A watch reads instead of writes. While it is ticked, its boxes show what the handler
//       // reads back, read again every half second. A reading's text is a translations.json key
//       // and its tone colours it. With no readout names there is one box, beside the label:
//       ui.watch(
//           "Detect Doppelganger",
//           [](Trainer &t, Readings &readings, std::string &message)
//           { return t.readCustomer(readings[0], message); }
//       );
//
//       // Named readouts each get a row of their own under the watch, their boxes lined up, and
//       // are filled in the order they are named.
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
//       ui.column(2);    // everything after this goes to the second column
//       ui.separator();  // blank row
//   }
//
// An option or a sub-row input can also carry a lookup table instead of tooltip text, which writes
// the row the user picks into that input:
//
//   ui.apply(
//       "Add Plant to Garden", IntInput("0", "0", "39"),
//       handler,
//       InfoTable("Plant List", {"ID", "Name"}, {60, 200}, &Trainer::plantList)
//   );
//
// A label is the option's key everywhere: the widget text, the translations.json entry and the
// handler's identity, so there is no second name-keyed list to keep in step.
//
// What a value means belongs in trainer.h; the option list only reports what the widgets say.
//
// A cdp trainer reaches the game over a DevTools port the game only opens when the trainer starts
// it, so its first column opens with a Launch Game row, and with the game's path and a browse button
// before it when the launch needs one. Nothing in the option list asks for it.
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
// unticked. A state the game can simply be in - nothing to read yet - is a reading, not a failure.
// A lookup table's rows fail the same way, with "Failed to load the list." and no table.
//
// Every base hands a reason back the same way: a cheat that fails returns false with the reason in
// message when the game side refused, or with message empty and the reason on stderr when the call
// itself could not be made. Where the game side answers from differs by runtime:
//
//   mono     invokeCheat() calls a static method of GCMInjection in Mono.cs, which returns its
//   il2cpp   answer - "OK", "OK:<data>" or the reason - as does an export of IL2CPP.cpp or UE.cpp.
//   ue       Both answer through the call itself; see PayloadChannel.h. A cheat that throws is a
//            refusal with the exception's type and message.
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
#pragma once

#include <FL/Fl.H>
#include <FL/Fl_Box.H>
#include <FL/Fl_Button.H>
#include <FL/Fl_Check_Button.H>
#include <FL/Fl_Flex.H>
#include <FL/Fl_Input.H>
#include <FL/Fl_JPEG_Image.H>
#include <FL/Fl_PNG_Image.H>
#include <FL/Fl_Radio_Round_Button.H>
#include <FL/Fl_Table.H>
#include <FL/Fl_Window.H>
#include <FL/fl_ask.H>
#include <FL/fl_draw.H>
#include <algorithm>
#include <atomic>
#include <cstdlib>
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
#include <FL/platform.H>
#include <commdlg.h>
#include <shlobj.h>
#include <nlohmann/json.hpp>

// ============================================================
// What a trainer declares
// ============================================================

/// Where a column's options sit when they do not fill its height.
enum class ColumnAlign
{
    Top,
    Center,
};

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
#ifndef TRAINER_APP_WIDTH
#define TRAINER_APP_WIDTH 800
#endif
#ifndef TRAINER_APP_HEIGHT
#define TRAINER_APP_HEIGHT 600
#endif
#ifndef TRAINER_APP_COLUMN_GAPS
#define TRAINER_APP_COLUMN_GAPS 80
#endif
#ifndef TRAINER_APP_COLUMN_ALIGN
#define TRAINER_APP_COLUMN_ALIGN ColumnAlign::Center
#endif
#ifndef TRAINER_APP_ROW_GAP
#define TRAINER_APP_ROW_GAP 8
#endif
#endif

#if !defined(TRAINER_APP_NAME) || !defined(TRAINER_APP_GAME_VERSION) ||   \
    !defined(TRAINER_APP_TRAINER_VERSION) || !defined(TRAINER_APP_WIDTH) || \
    !defined(TRAINER_APP_HEIGHT) || !defined(TRAINER_APP_COLUMN_GAPS) ||   \
    !defined(TRAINER_APP_COLUMN_ALIGN) || !defined(TRAINER_APP_ROW_GAP)
#error "TrainerApp.h expects the trainer to be built through add_trainer() in its CMakeLists.txt"
#endif

struct TrainerAppInfo
{
    /// The trainer's folder name: also the executable name and the title's translations.json key.
    const char *name;
    const char *gameVersion;
    const char *trainerVersion;

    int width;
    int height;

    /// Applies to every column; per-column alignment would only look broken.
    ColumnAlign align;

    /// Vertical space between one option row and the next.
    int rowGap;
};

static const TrainerAppInfo trainer_app{
    TRAINER_APP_NAME,
    TRAINER_APP_GAME_VERSION,
    TRAINER_APP_TRAINER_VERSION,
    TRAINER_APP_WIDTH,
    TRAINER_APP_HEIGHT,
    TRAINER_APP_COLUMN_ALIGN,
    TRAINER_APP_ROW_GAP,
};

/// One gap per column, so the length is the column count. The first is the space after the cover
/// image; each of the rest precedes the column it belongs to.
static const int trainer_app_column_gaps[] = {TRAINER_APP_COLUMN_GAPS};
static constexpr int trainer_app_column_count =
    static_cast<int>(sizeof(trainer_app_column_gaps) / sizeof(trainer_app_column_gaps[0]));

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

/// A numeric input on an option. Typed values are clamped to [min, max] before a handler runs.
struct Input
{
    const char *value = nullptr;
    const char *min = nullptr;
    const char *max = nullptr;
    int type = FL_INT_INPUT;
};

inline Input IntInput(const char *value, const char *min, const char *max)
{
    return Input{value, min, max, FL_INT_INPUT};
}

inline Input FloatInput(const char *value, const char *min, const char *max)
{
    return Input{value, min, max, FL_FLOAT_INPUT};
}

/// A sub-option's input. Safe to read before the widget exists or while empty, so handlers need no
/// guarding.
class SubInput
{
public:
    SubInput() = default;
    explicit SubInput(Fl_Input *widget) : widget_(widget) {}

    int i() const { return filled() ? std::stoi(widget_->value()) : 0; }
    float f() const { return filled() ? std::stof(widget_->value()) : 0.0f; }
    std::string str() const { return filled() ? widget_->value() : std::string(); }

private:
    bool filled() const { return widget_ && widget_->value() && widget_->value()[0]; }
    Fl_Input *widget_ = nullptr;
};

/// The same for a sub-option's checkbox.
class SubToggle
{
public:
    SubToggle() = default;
    explicit SubToggle(Fl_Check_Button *widget) : widget_(widget) {}

    bool on() const { return widget_ && widget_->value() != 0; }

private:
    Fl_Check_Button *widget_ = nullptr;
};

/// Fills rows with one row per line as '>'-separated fields. Returns false to fail, as a handler
/// does: the reason in message, or on std::cerr.
using RowSource = bool (Trainer::*)(std::string &rows, std::string &message);

/// The "i" affordance beside an option. A plain string is tooltip text; InfoTable() instead opens a
/// lookup window, and the row the user picks is written into that option's own input. Both need
/// INFO_ICON in the manifest.
struct Info
{
    Info() = default;
    Info(const char *tooltip) : text(tooltip) {} // implicit, so a bare string still reads as an info

    const char *text = nullptr;

    const char *titleKey = nullptr;
    std::vector<std::string> columns;
    std::vector<int> widths;
    RowSource rows = nullptr;

    bool isTable() const { return rows != nullptr; }
};

/// titleKey names the window and is a translations.json key. rows is the Trainer member that reads
/// the rows, each field of which is run through t(); picking a row writes its first field into the
/// input. widths are the columns' pixel widths, one per column.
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
static HANDLE font_handle = nullptr;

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
static std::vector<std::pair<Fl_Widget *, std::string>> translatable_widgets;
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

/// Gives a widget's label (or, for an info hover, its tooltip) the translation of key, now and on
/// every language change.
static void tr(Fl_Widget *widget, const std::string &key)
{
    translatable_widgets.emplace_back(widget, key);
}

/// key's text in the current language; key itself when it has none.
static const char *t(const std::string &key)
{
    auto lang_it = translations.find(language);
    if (lang_it != translations.end())
    {
        auto trans_it = lang_it->second.find(key);
        if (trans_it != lang_it->second.end())
            return trans_it->second.c_str();
    }
    return key.c_str();
}

/// Relabels every tr() widget in lang and remembers the choice. A label inside a row is sized to
/// its text, which is why the columns are fitted again after this.
static void change_language(const std::string &lang)
{
    auto lang_translations = translations.find(lang);
    for (const auto &[child, key] : translatable_widgets)
    {
        if (lang_translations == translations.end())
            break;
        auto label_it = lang_translations->second.find(key);
        if (label_it == lang_translations->second.end())
            continue;

        if (child->tooltip())
        {
            child->tooltip(label_it->second.c_str());
            continue;
        }

        child->copy_label(label_it->second.c_str());
        child->labelsize(font_size);
        child->labelfont(FL_FREE_FONT);
        child->labelcolor(FL_WHITE);

        if (Fl_Button *button = dynamic_cast<Fl_Button *>(child))
        {
            button->labelcolor(FL_BLACK);
            continue;
        }

        if (Fl_Flex *parent_flex = dynamic_cast<Fl_Flex *>(child->parent()))
        {
            // measure_label() uses the label's own font; fl_width() would use whatever the
            // graphics state was last left in, and this runs from a callback, not draw().
            int label_w = 0, label_h = 0;
            child->measure_label(label_w, label_h);
            parent_flex->fixed(child, label_w);
        }
    }

    language = lang;
    save_language();
}

// ============================================================
// Option rows
// ============================================================

constexpr int UI_LEFT_MARGIN = 20;
constexpr int UI_BUTTON_WIDTH = 50;
constexpr int UI_TOGGLE_WIDTH = 16;
constexpr int UI_TOGGLE_SPACER_WIDTH = 24;
constexpr int UI_INPUT_WIDTH = 200;
constexpr int UI_INFO_WIDTH = 20;
constexpr int UI_OPTION_GAP = 10;
constexpr int UI_OPTION_HEIGHT = static_cast<int>(font_size * 1.5);
constexpr int UI_TABLE_SCROLLBAR_SIZE = 16;

/// What a toggle's callback works from.
struct ToggleData
{
    Trainer *trainer;
    std::string optionName;
    Fl_Check_Button *button;
    Fl_Input *input;
    std::vector<Fl_Widget *> subRows = {}; // indented rows under the toggle, locked while it is on
    std::vector<ToggleData *> rivals = {}; // toggles that cannot be on with this one (ui.exclusive)
    uint64_t origin = 0;                   // the origin of its last click (see "Failures after the answer")
};

/// What an Apply button's callback works from.
struct ApplyData
{
    Trainer *trainer;
    std::string optionName;
    Fl_Input *input;
};

/// Every option toggle, watches included, in creation order.
static std::vector<Fl_Check_Button *> option_toggles;

static Fl_Window *g_main_window = nullptr;

/// True only while turn_off_all_toggles() is running, as the window closes.
static bool trainer_closing = false;

/// How many alerts are open. A failure that arrives meanwhile waits for them to close.
static int g_alerts_open = 0;

/// fl_alert that stays quiet while the trainer is shutting down.
static void trainer_alert(const std::string &message)
{
    if (trainer_closing)
        return;
    ++g_alerts_open;
    fl_alert("%s", message.c_str());
    --g_alerts_open;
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
/// wrote or threw is the reason its alert gives, and nothing escapes into FLTK's event loop.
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

/// Shows a toggle on or off: ticked, with its input and the rows under it locked while it is on,
/// since they are what its handler read.
static void show_toggle_state(ToggleData *data, bool on)
{
    data->button->value(on ? 1 : 0);
    if (data->input)
        data->input->readonly(on ? 1 : 0);
    for (Fl_Widget *row : data->subRows)
        on ? row->deactivate() : row->activate();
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
    if (toggle->origin == failure.origin && (toggle->button->value() != 0) == click.enabling)
        show_toggle_state(toggle, !click.enabling);
    return failure_message("Failed to activate / deactivate.", failure.text, "");
}

/// The game may be in front when a failure arrives, and Windows does not let the trainer take the
/// focus from it, so the alert opens behind it. The taskbar button flashes until the trainer is up.
static void flash_if_in_background()
{
    const HWND window = g_main_window ? fl_xid(g_main_window) : nullptr;
    if (!window || GetForegroundWindow() == window)
        return;

    FLASHWINFO flash{sizeof(flash), window, FLASHW_ALL | FLASHW_TIMERNOFG, 0, 0};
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

/// Puts every toggle back to off, its input editable and the rows under it unlocked. No callback
/// runs: the instance the cheats lived in is gone, and the base has already let go of it.
static void reset_options()
{
    for (Fl_Check_Button *toggle : option_toggles)
        show_toggle_state(static_cast<ToggleData *>(toggle->user_data()), false);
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
// Dispatch
// ============================================================

static std::unordered_map<std::string, ToggleHandler> g_toggle_handlers;
static std::unordered_map<std::string, ApplyHandler> g_apply_handlers;

static void toggle_callback(Fl_Widget *, void *data)
{
    ToggleData *toggleData = static_cast<ToggleData *>(data);
    Trainer *trainer = toggleData->trainer;
    Fl_Check_Button *button = toggleData->button;
    const bool isEnabled = button->value() != 0;

    const unsigned instance = g_game_instance;
    std::string details;
    if (!game_running(trainer, details))
    {
        trainer_alert(failure_message("Please run the game first.", "", details));
        button->value(0);
        return;
    }

    // A game that restarted since the last look has just had every option reset, this one too. Its
    // cheat went with the old instance, so switching off is done; switching on goes ahead.
    if (g_game_instance != instance)
    {
        if (!isEnabled)
            return;
        button->value(1);
    }

    // A rival is switched off the way the user would, through its own callback. One that will not
    // go off has already said why, and still holds what this one needs, so this one stays off.
    if (isEnabled)
    {
        for (ToggleData *rival : toggleData->rivals)
        {
            if (!rival->button->value())
                continue;

            rival->button->value(0);
            rival->button->do_callback();
            if (rival->button->value())
            {
                button->value(0);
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
            return handler->second(*trainer, isEnabled, Value(toggleData->input ? toggleData->input->value() : nullptr), message);
        },
        details);
    set_call_origin(trainer, 0);

    if (!status)
    {
        trainer_alert(failure_message("Failed to activate / deactivate.", message, details));
        button->value(isEnabled ? 0 : 1);
        return;
    }

    // What the handler just read stays as it read it until the toggle is off again.
    show_toggle_state(toggleData, isEnabled);
}

static void apply_callback(Fl_Widget *, void *data)
{
    ApplyData *applyData = static_cast<ApplyData *>(data);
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
            return handler->second(*trainer, Value(applyData->input ? applyData->input->value() : nullptr), message);
        },
        details);
    set_call_origin(trainer, 0);

    if (!status)
        trainer_alert(failure_message("Failed to activate.", message, details));
}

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

/// Starts input at def and, whenever it is edited, puts an empty value back to def and a value
/// outside [min, max] to the nearer end.
static void clamp_input(Fl_Input *input, const std::string &def, const std::string &min, const std::string &max)
{
    using Limits = std::tuple<std::string, std::string, std::string>;
    input->value(def.c_str());
    input->callback(
        [](Fl_Widget *widget, void *data)
        {
            Fl_Input *field = static_cast<Fl_Input *>(widget);
            const auto &[def, min, max] = *static_cast<Limits *>(data);
            const std::string value = field->value();

            if (value.empty())
                field->value(def.c_str());
            else if (less_numeric(value, min))
                field->value(min.c_str());
            else if (less_numeric(max, value))
                field->value(max.c_str());
        },
        new Limits(def, min, max));
}

/// The input an option row carries when its Input names one; null when it names none.
static Fl_Input *place_option_input(Fl_Flex *row, const Input &input)
{
    if (!input.value || !input.min || !input.max)
        return nullptr;

    Fl_Input *field = new Fl_Input(0, 0, 0, 0);
    row->fixed(field, UI_INPUT_WIDTH);
    field->type(input.type);
    clamp_input(field, input.value, input.min, input.max);
    return field;
}

/// Moves an info affordance into the row being built, after whatever is already in it.
static void place_affordance(Fl_Flex *row, Fl_Widget *affordance)
{
    if (!affordance)
        return;
    row->fixed(affordance, UI_INFO_WIDTH);
    row->add(affordance);
}

/// The row of a toggle option: spacer, checkbox, label[, input][, info].
static Fl_Check_Button *place_toggle_widget(Fl_Flex *column, Trainer *trainer, const std::string &label,
                                            const Input &input, Fl_Input **out_input, Fl_Widget *affordance)
{
    Fl_Flex *row = new Fl_Flex(0, 0, 0, 0, Fl_Flex::HORIZONTAL);
    row->gap(UI_OPTION_GAP);

    Fl_Box *spacer = new Fl_Box(0, 0, 0, 0);
    row->fixed(spacer, UI_TOGGLE_SPACER_WIDTH);

    Fl_Check_Button *check_button = new Fl_Check_Button(0, 0, 0, 0);
    row->fixed(check_button, UI_TOGGLE_WIDTH);

    Fl_Box *text = new Fl_Box(0, 0, 0, 0);
    tr(text, label);

    Fl_Input *field = place_option_input(row, input);
    if (out_input)
        *out_input = field;
    place_affordance(row, affordance);

    check_button->callback(toggle_callback, new ToggleData{trainer, label, check_button, field});
    option_toggles.push_back(check_button);

    row->end();
    column->fixed(row, UI_OPTION_HEIGHT);
    return check_button;
}

/// The row of an apply option: Apply button, label[, input][, info].
static void place_apply_widget(Fl_Flex *column, Trainer *trainer, const std::string &label,
                               const Input &input, Fl_Input **out_input, Fl_Widget *affordance)
{
    Fl_Flex *row = new Fl_Flex(0, 0, 0, 0, Fl_Flex::HORIZONTAL);
    row->gap(UI_OPTION_GAP);

    Fl_Button *apply_button = new Fl_Button(0, 0, 0, 0);
    row->fixed(apply_button, UI_BUTTON_WIDTH);
    tr(apply_button, "Apply");

    Fl_Box *text = new Fl_Box(0, 0, 0, 0);
    tr(text, label);

    Fl_Input *field = place_option_input(row, input);
    if (out_input)
        *out_input = field;
    place_affordance(row, affordance);

    apply_button->callback(apply_callback, new ApplyData{trainer, label, field});

    row->end();
    column->fixed(row, UI_OPTION_HEIGHT);
}

/// A sub-row's checkbox, indented one Apply button's width under the option above.
static Fl_Check_Button *place_indented_toggle_widget(Fl_Flex *column, const std::string &label)
{
    Fl_Flex *row = new Fl_Flex(0, 0, 0, 0, Fl_Flex::HORIZONTAL);
    row->gap(UI_OPTION_GAP);

    Fl_Box *indent = new Fl_Box(0, 0, 0, 0);
    row->fixed(indent, UI_BUTTON_WIDTH);

    Fl_Box *spacer = new Fl_Box(0, 0, 0, 0);
    row->fixed(spacer, UI_TOGGLE_SPACER_WIDTH);

    Fl_Check_Button *check_button = new Fl_Check_Button(0, 0, 0, 0);
    row->fixed(check_button, UI_TOGGLE_WIDTH);

    Fl_Box *text = new Fl_Box(0, 0, 0, 0);
    tr(text, label);

    row->end();
    column->fixed(row, UI_OPTION_HEIGHT);
    return check_button;
}

/// A sub-row's Apply button, indented likewise. The caller wires its callback.
static Fl_Button *place_indented_apply_widget(Fl_Flex *column, const std::string &label)
{
    Fl_Flex *row = new Fl_Flex(0, 0, 0, 0, Fl_Flex::HORIZONTAL);
    row->gap(UI_OPTION_GAP);

    Fl_Box *indent = new Fl_Box(0, 0, 0, 0);
    row->fixed(indent, UI_BUTTON_WIDTH);

    Fl_Button *apply_button = new Fl_Button(0, 0, 0, 0);
    row->fixed(apply_button, UI_BUTTON_WIDTH);
    tr(apply_button, "Apply");

    Fl_Box *text = new Fl_Box(0, 0, 0, 0);
    tr(text, label);

    row->end();
    column->fixed(row, UI_OPTION_HEIGHT);
    return apply_button;
}

/// A sub-row's input, indented likewise: input[, info], label.
static Fl_Input *place_indented_input_widget(Fl_Flex *column, const std::string &label, const Input &input,
                                             Fl_Widget *affordance)
{
    Fl_Flex *row = new Fl_Flex(0, 0, 0, 0, Fl_Flex::HORIZONTAL);
    row->gap(UI_OPTION_GAP);

    Fl_Box *indent = new Fl_Box(0, 0, 0, 0);
    row->fixed(indent, UI_BUTTON_WIDTH);

    Fl_Input *field = new Fl_Input(0, 0, 0, 0);
    row->fixed(field, UI_BUTTON_WIDTH);
    field->type(input.type);
    clamp_input(field, input.value, input.min, input.max);

    place_affordance(row, affordance);

    Fl_Box *text = new Fl_Box(0, 0, 0, 0);
    tr(text, label);

    row->end();
    column->fixed(row, UI_OPTION_HEIGHT);
    return field;
}

// ============================================================
// Info: tooltips and lookup tables
// ============================================================

/// The lookup window's table. Clicking a row writes its first field into the input; double-clicking
/// also closes the window.
class ItemTable : public Fl_Table
{
private:
    std::vector<std::vector<std::string>> items;
    int selected_row = -1;
    Fl_Input *input;
    std::vector<std::string> columnTitles;

protected:
    void draw_cell(TableContext context, int row, int col, int x, int y, int w, int h) override
    {
        switch (context)
        {
        case CONTEXT_STARTPAGE:
            fl_font(FL_FREE_FONT, font_size);
            return;
        case CONTEXT_COL_HEADER:
            fl_push_clip(x, y, w, h);
            fl_color(FL_FREE_COLOR);
            fl_rectf(x, y, w, h);
            fl_color(FL_WHITE);
            if (col >= 0 && col < (int)columnTitles.size())
                fl_draw(t(columnTitles[col]), x + 4, y, w, h, FL_ALIGN_LEFT);
            fl_pop_clip();
            return;
        case CONTEXT_CELL:
            fl_push_clip(x, y, w, h);
            fl_color(row == selected_row ? fl_lighter(FL_FREE_COLOR) : FL_FREE_COLOR);
            fl_rectf(x, y, w, h);
            fl_color(FL_WHITE);
            if (row < (int)items.size() && col < (int)items[row].size())
                fl_draw(items[row][col].c_str(), x + 4, y, w, h, FL_ALIGN_LEFT);
            fl_pop_clip();
            return;
        default:
            return;
        }
    }

    bool find_cell_at(int mouse_x, int mouse_y, int &row, int &col)
    {
        int table_w = w() - scrollbar_size();

        int mx = mouse_x - x();
        int my = mouse_y - y() + vscrollbar->value();

        if (mx < 0 || mx >= table_w)
            return false;

        int y_offset = col_header_height();
        row = -1;
        for (int r = 0; r < rows(); r++)
        {
            int rh = row_height(r);
            if (my >= y_offset && my < y_offset + rh)
            {
                row = r;
                break;
            }
            y_offset += rh;
        }
        if (row < 0 || row >= (int)items.size())
            return false;

        int x_offset = 0;
        col = -1;
        for (int c = 0; c < cols(); c++)
        {
            int cw = col_width(c);
            if (mx >= x_offset && mx < x_offset + cw)
            {
                col = c;
                break;
            }
            x_offset += cw;
        }
        return col >= 0 && col < cols();
    }

    void pick(int row)
    {
        selected_row = row;
        if (input && row < (int)items.size() && !items[row].empty())
            input->value(items[row][0].c_str());
    }

    int handle(int event) override
    {
        int ret = Fl_Table::handle(event);
        int row, col;

        if (event == FL_PUSH && Fl::event_button() == FL_LEFT_MOUSE)
        {
            if (find_cell_at(Fl::event_x(), Fl::event_y(), row, col))
                pick(row);
            else
                selected_row = -1;
            redraw();
            return 1;
        }
        if (event == FL_RELEASE && Fl::event_button() == FL_LEFT_MOUSE && Fl::event_clicks() > 0 &&
            find_cell_at(Fl::event_x(), Fl::event_y(), row, col))
        {
            pick(row);
            if (Fl_Window *win = top_window())
                win->hide();
            redraw();
            return 1;
        }
        return ret;
    }

public:
    ItemTable(int x, int y, int w, int h, Fl_Input *inp, const std::vector<std::string> &titles,
              const std::vector<int> &widths)
        : Fl_Table(x, y, w, h), input(inp), columnTitles(titles)
    {
        cols(static_cast<int>(titles.size()));
        col_header(1);
        for (int i = 0; i < (int)widths.size() && i < cols(); ++i)
            col_width(i, widths[i]);
        row_header(0);
        box(FL_NO_BOX);
        scrollbar_size(UI_TABLE_SCROLLBAR_SIZE);
        end();
    }

    void setItems(const std::vector<std::vector<std::string>> &item_list)
    {
        items = item_list;
        rows(static_cast<int>(item_list.size()));
        selected_row = -1;
        redraw();
    }
};

/// One lookup table: the input it writes into, how to fill it, and its window once opened.
struct InfoTableData
{
    Trainer *trainer;
    Fl_Input **input; // filled in once the row it belongs to exists
    std::string titleKey;
    std::vector<std::string> columns;
    std::vector<int> widths;
    RowSource rows;
    Fl_Window *window = nullptr;
};

/// Every lookup table, so their windows close with the trainer's.
static std::vector<InfoTableData *> g_info_tables;

/// Opens the table centred on the trainer, or raises it when it is already open. Its rows are read
/// from the game on every open; when they cannot be, the alert says why and no table opens.
static void info_table_callback(Fl_Widget *widget, void *data)
{
    InfoTableData *table_data = static_cast<InfoTableData *>(data);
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

    if (table_data->window && table_data->window->shown())
    {
        table_data->window->show();
        return;
    }

    int list_w = UI_TABLE_SCROLLBAR_SIZE;
    for (int width : table_data->widths)
        list_w += width;
    const int list_h = 500;

    Fl_Window *trainer_window = widget->window();
    const int list_x = trainer_window->x() + (trainer_window->w() - list_w) / 2;
    const int list_y = trainer_window->y() + (trainer_window->h() - list_h) / 2;

    // A window left over from an earlier open goes, since a new one is built in its place.
    if (table_data->window)
        Fl::delete_widget(table_data->window);

    Fl_Group *previous = Fl_Group::current();
    Fl_Group::current(nullptr);
    table_data->window = new Fl_Window(list_x, list_y, list_w, list_h, t(table_data->titleKey));
    table_data->window->icon((char *)LoadIconA(GetModuleHandle(NULL), "APP_ICON"));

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

    Fl_Input *input = table_data->input ? *table_data->input : nullptr;
    ItemTable *table = new ItemTable(0, 0, list_w, list_h, input, table_data->columns, table_data->widths);
    table->setItems(items);
    table->color(FL_FREE_COLOR);

    table_data->window->end();
    Fl_Group::current(previous);
    table_data->window->show();
}

/// The "i" that opens a lookup table writing into *input.
static Fl_Button *create_info_button(Trainer *trainer, Fl_Input **input, const Info &info, Fl_PNG_Image *image)
{
    Fl_Button *button = new Fl_Button(0, 0, 0, 0);
    button->box(FL_NO_BOX);
    button->image(image);

    InfoTableData *data = new InfoTableData{trainer, input, info.titleKey, info.columns, info.widths, info.rows};
    g_info_tables.push_back(data);
    button->callback(info_table_callback, data);
    return button;
}

/// The "i" that shows text on hover; the text is a translations.json key.
static Fl_Box *create_info_hover(const std::string &text, Fl_PNG_Image *image)
{
    Fl_Box *hover = new Fl_Box(0, 0, 0, 0);
    hover->box(FL_NO_BOX);
    hover->image(image);
    hover->tooltip(text.c_str());
    tr(hover, text);
    return hover;
}

// ============================================================
// Watches
// ============================================================

/// A watch's widgets and handler. It lives as long as the window, since the poll timer holds it.
struct WatchData
{
    Trainer *trainer;
    Fl_Check_Button *button;
    std::vector<Fl_Box *> boxes;  // one per reading
    std::vector<Fl_Box *> labels; // the named readouts' labels, kept one width so the boxes line up
    WatchHandler handler;
};

static std::vector<WatchData *> g_watches;

/// How long a ticked watch waits before reading again.
static constexpr double watch_interval = 0.5;

/// The box a reading is shown in. It joins the current group, as the option rows do.
static Fl_Box *make_readout_box()
{
    Fl_Box *box = new Fl_Box(0, 0, 0, 0);
    box->box(FL_THIN_DOWN_BOX);
    box->color(FL_FREE_COLOR);
    box->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE | FL_ALIGN_CLIP);
    box->labelfont(FL_FREE_FONT);
    box->labelsize(font_size);
    return box;
}

/// change_language() sizes every label to its own text, which would leave a watch's readout boxes
/// ragged; this widens each of its labels to the longest, so the boxes after them line up.
static void align_watch_labels()
{
    for (WatchData *watch : g_watches)
    {
        int widest = 0;
        for (Fl_Box *label : watch->labels)
        {
            int w = 0, h = 0;
            label->measure_label(w, h);
            widest = w > widest ? w : widest;
        }
        for (Fl_Box *label : watch->labels)
            static_cast<Fl_Flex *>(label->parent())->fixed(label, widest);
    }
}

static Fl_Color tone_color(Tone tone)
{
    switch (tone)
    {
    case Tone::Good:
        return fl_rgb_color(0x4C, 0xD9, 0x64);
    case Tone::Bad:
        return fl_rgb_color(0xFF, 0x4D, 0x4D);
    default:
        return FL_WHITE;
    }
}

/// Fills the boxes in order; a box with no reading, or an empty one, is cleared.
static void show_readings(WatchData *watch, const Readings &readings)
{
    for (size_t i = 0; i < watch->boxes.size(); ++i)
    {
        const Reading reading = i < readings.size() ? readings[i] : Reading{};
        Fl_Box *box = watch->boxes[i];
        box->copy_label(reading.text.empty() ? "" : t(reading.text));
        box->labelcolor(tone_color(reading.tone));
        box->redraw();
    }
}

/// The handler with its readings sized to the boxes, so it can fill them by index.
static bool call_watch(WatchData *watch, Readings &readings, std::string &message)
{
    readings.assign(watch->boxes.size(), Reading{});
    return watch->handler(*watch->trainer, readings, message);
}

static void watch_poll(void *data)
{
    WatchData *watch = static_cast<WatchData *>(data);

    // Unticked - by the user, or by a game instance that is gone.
    std::string details;
    if (!game_running(watch->trainer, details) || !watch->button->value())
    {
        show_readings(watch, {});
        return;
    }

    Readings readings;
    std::string message;
    if (!run_captured([&] { return call_watch(watch, readings, message); }, details))
    {
        // Unticked through its own callback, so the rows under it unlock as they would for the user.
        watch->button->value(0);
        watch->button->do_callback();
        trainer_alert(failure_message("Failed to activate / deactivate.", message, details));
        return;
    }

    show_readings(watch, readings);
    Fl::repeat_timeout(watch_interval, watch_poll, data);
}

/// The watch's toggle handler. The first read happens on the click, so it fails exactly as a toggle
/// would; the timer takes over from there.
static bool watch_switch(WatchData *watch, bool enable, std::string &message)
{
    Fl::remove_timeout(watch_poll, watch);
    show_readings(watch, {});

    if (!enable)
        return true;

    Readings readings;
    if (!call_watch(watch, readings, message))
        return false;

    show_readings(watch, readings);
    Fl::add_timeout(watch_interval, watch_poll, watch);
    return true;
}

// ============================================================
// Column widths
// ============================================================

static Fl_Flex *g_columns_flex = nullptr;
static std::vector<Fl_Flex *> g_columns;

/// What a row needs across: its children laid end to end with the gaps between them, inside its
/// margins. A fixed child's width is its fixed size; one left flexible - a label whose key has no
/// translation - counts as its text.
static int natural_width(Fl_Flex *row)
{
    int left = 0, top = 0, right = 0, bottom = 0;
    row->margin(&left, &top, &right, &bottom);

    int width = left + right;
    int shown = 0;
    for (int i = 0; i < row->children(); ++i)
    {
        Fl_Widget *child = row->child(i);
        if (!child->visible())
            continue;

        int w = child->w();
        if (!row->fixed(child))
        {
            int h = 0;
            child->measure_label(w, h);
        }
        width += w;
        ++shown;
    }
    return width + (shown > 1 ? (shown - 1) * row->gap() : 0);
}

/// Sizes every column to its widest row and leaves the rest of the window's width after the last
/// one, so each COLUMN_GAPS value is exactly the space before its column, whatever the window's
/// width. Labels are sized to their text, so this runs again whenever the language changes.
static void fit_columns()
{
    if (!g_columns_flex)
        return;

    for (Fl_Flex *column : g_columns)
    {
        int widest = 0;
        for (int i = 0; i < column->children(); ++i)
            if (Fl_Flex *row = dynamic_cast<Fl_Flex *>(column->child(i)))
            {
                const int w = natural_width(row);
                widest = w > widest ? w : widest;
            }
        g_columns_flex->fixed(column, widest);
    }

    g_columns_flex->layout();
    g_columns_flex->redraw();
}

// ============================================================
// The option list
// ============================================================

/// Declares the options, in the order they appear down the window. Handed to register_cheats().
class TrainerUI
{
public:
    TrainerUI(Trainer *trainer, std::vector<Fl_Flex *> columns)
        : trainer_(trainer), columns_(std::move(columns))
    {
    }

    /// Sends everything declared after this into column n, counting from 1. Out-of-range is clamped
    /// rather than fatal, so a mistake misplaces options instead of refusing to start.
    void column(int n)
    {
        const int count = static_cast<int>(columns_.size());
        current_ = (n < 1) ? 0 : (n > count ? count - 1 : n - 1);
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

    /// A checkbox that reads rather than writes: while it is ticked the handler is polled, and its
    /// reading is shown in a box where a toggle's input would sit. It is a toggle in every other way,
    /// so the trainer unticks it with the rest when the game closes and the rows under it lock.
    void watch(const char *label, WatchHandler handler, Info info = {})
    {
        watch(label, std::vector<const char *>{}, std::move(handler), std::move(info));
    }

    /// As above, with one row per named readout under the watch instead of a box beside it. Each
    /// name is a translations.json key, and the handler fills the readings in the same order.
    void watch(const char *label, std::vector<const char *> readouts, WatchHandler handler, Info info = {})
    {
        place(label, Input{}, std::move(info), /*isToggle=*/true);

        Fl_Check_Button *button = lastToggle_->button;
        WatchData *watch = new WatchData{trainer_, button, {}, {}, std::move(handler)};
        Fl_Group *previous = Fl_Group::current();

        if (readouts.empty())
        {
            // The row reads spacer, checkbox, label[, info]; the box goes straight after the label.
            Fl_Flex *row = static_cast<Fl_Flex *>(button->parent());
            Fl_Group::current(nullptr);
            Fl_Box *box = make_readout_box();
            row->insert(*box, row->find(button) + 2);
            row->fixed(box, UI_INPUT_WIDTH);
            watch->boxes.push_back(box);
        }

        // Indented as far as the other sub-rows' first widget. Not tied to the watch's checkbox the
        // way sub-rows are: they only show, so locking them while it is ticked would grey them out.
        for (const char *name : readouts)
        {
            Fl_Flex *target = active();
            Fl_Group::current(target);

            Fl_Flex *row = new Fl_Flex(0, 0, 0, 0, Fl_Flex::HORIZONTAL);
            row->gap(UI_OPTION_GAP);

            Fl_Box *indent = new Fl_Box(0, 0, 0, 0);
            row->fixed(indent, UI_BUTTON_WIDTH);

            Fl_Box *text = new Fl_Box(0, 0, 0, 0);
            text->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
            tr(text, name);

            Fl_Box *box = make_readout_box();
            row->fixed(box, UI_INPUT_WIDTH);

            row->end();
            target->fixed(row, UI_OPTION_HEIGHT);

            watch->labels.push_back(text);
            watch->boxes.push_back(box);
        }

        Fl_Group::current(previous);
        g_watches.push_back(watch);
        g_toggle_handlers[label] = [watch](Trainer &, bool enable, const Value &, std::string &message)
        { return watch_switch(watch, enable, message); };
    }

    /// A checkbox indented under the option above, with no handler of its own - that option's
    /// handler reads it when it fires. It starts ticked when on is set.
    SubToggle subToggle(const char *label, bool on = false)
    {
        Fl_Flex *target = active();
        Fl_Group *previous = Fl_Group::current();
        Fl_Group::current(target);
        Fl_Check_Button *box = place_indented_toggle_widget(target, label);
        Fl_Group::current(previous);
        box->value(on ? 1 : 0);
        lockWithToggle(box->parent());
        return SubToggle{box};
    }

    /// An Apply button indented under the option above, for a second action on the same subject.
    void subApply(const char *label, ApplyHandler handler)
    {
        Fl_Flex *target = active();
        Fl_Group *previous = Fl_Group::current();
        Fl_Group::current(target);
        Fl_Button *button = place_indented_apply_widget(target, label);
        button->callback(apply_callback, new ApplyData{trainer_, label, nullptr});
        Fl_Group::current(previous);
        g_apply_handlers[label] = std::move(handler);
    }

    /// As subToggle, for a value rather than a flag. A lookup table on it writes into this input.
    SubInput subInput(const char *label, Input input, Info info = {})
    {
        Fl_Flex *target = active();
        Fl_Group *previous = Fl_Group::current();
        Fl_Group::current(target);
        Fl_Input **field = new Fl_Input *(nullptr);
        Fl_Widget *affordance = makeAffordance(info, field);
        *field = place_indented_input_widget(target, label, input, affordance);
        Fl_Group::current(previous);
        lockWithToggle((*field)->parent());
        return SubInput{*field};
    }

    /// Toggles, already declared, that cannot be on together - cheats that patch the same code.
    /// Switching one on first switches the others off, each through its own handler.
    void exclusive(std::initializer_list<const char *> labels)
    {
        std::vector<ToggleData *> group;
        for (const char *label : labels)
        {
            for (Fl_Check_Button *toggle : option_toggles)
            {
                ToggleData *data = static_cast<ToggleData *>(toggle->user_data());
                if (data->optionName == label)
                    group.push_back(data);
            }
        }

        for (ToggleData *data : group)
            for (ToggleData *other : group)
                if (other != data)
                    data->rivals.push_back(other);
    }

    /// Blank row, for grouping unrelated options.
    void separator(int height = 5)
    {
        Fl_Flex *target = active();
        Fl_Group *previous = Fl_Group::current();
        Fl_Group::current(target);
        Fl_Box *gap = new Fl_Box(0, 0, 0, 0);
        target->fixed(gap, height);
        Fl_Group::current(previous);
    }

private:
    Fl_Flex *active() const { return columns_[current_]; }

    /// Ties a sub-row to the toggle it sits under, so toggle_callback locks it while that toggle is
    /// on. Under an apply option there is nothing to tie it to, and it stays editable.
    void lockWithToggle(Fl_Widget *row)
    {
        if (lastToggle_ && row)
            lastToggle_->subRows.push_back(row);
    }

    /// The "i" for info, or null for none. A table writes into *field, which the caller fills once
    /// the input exists - the slot outlives this call for that reason.
    Fl_Widget *makeAffordance(const Info &info, Fl_Input **field)
    {
        if (info.isTable())
            return create_info_button(trainer_, field, info, info_image());
        if (info.text)
            return create_info_hover(info.text, info_image());
        return nullptr;
    }

    void place(const char *label, Input input, Info info, bool isToggle)
    {
        Fl_Flex *target = active();

        // The rows are built with a bare `new`, so they join the *current* group rather than the
        // flex they are handed.
        Fl_Group *previous = Fl_Group::current();
        Fl_Group::current(target);

        Fl_Input **field = new Fl_Input *(nullptr);
        Fl_Widget *affordance = makeAffordance(info, field);

        lastToggle_ = nullptr;
        if (isToggle)
        {
            Fl_Check_Button *button = place_toggle_widget(target, trainer_, label, input, field, affordance);
            lastToggle_ = static_cast<ToggleData *>(button->user_data());
        }
        else
            place_apply_widget(target, trainer_, label, input, field, affordance);

        Fl_Group::current(previous);
    }

    /// Loaded on first use, so a trainer with no info needs no INFO_ICON in its resources.
    static Fl_PNG_Image *info_image()
    {
        static Fl_PNG_Image *image = nullptr;
        if (!image)
        {
            DWORD size = 0;
            const unsigned char *data = load_resource("INFO_IMG", size);
            if (data && size > 0)
            {
                image = new Fl_PNG_Image(nullptr, data, (int)size);
                image->scale(20, 20, 1, 0);
            }
        }
        return image;
    }

    Trainer *trainer_ = nullptr;
    std::vector<Fl_Flex *> columns_;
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

    for (Fl_Check_Button *check_button : option_toggles)
    {
        if (!check_button->value())
            continue;

        check_button->value(0);
        check_button->do_callback();
    }

    trainer_closing = false;
}

/// FLTK draws an FL_ALIGN_INSIDE label unclipped but redraw_label() only invalidates the widget's
/// own box, so overflow keeps the colour it last had. Invalidate what the text actually covers.
static void invalidate_label(Fl_Widget *widget)
{
    Fl_Window *window = widget->window();
    if (!window)
        return;

    int label_w = 0, label_h = 0;
    widget->measure_label(label_w, label_h);

    const int w = (label_w > widget->w() ? label_w : widget->w()) + 2;
    const int h = (label_h > widget->h() ? label_h : widget->h()) + 2;
    window->damage(FL_DAMAGE_ALL, widget->x(), widget->y(), w, h);
}

/// The status readout under the cover image.
struct ProcessStatus
{
    Trainer *trainer;
    Fl_Box *exe;
    Fl_Box *id;
};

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

/// Every 0.1 s: prints what a payload logged, and shows a failure - a payload's, or one a cdp page
/// reported - the moment it arrives.
template <class T>
static void take_payload_events(void *data)
{
    Fl::repeat_timeout(0.1, take_payload_events<T>, data); // first, as an alert below waits for the user

    for (auto &event : static_cast<T *>(data)->takePayloadEvents())
    {
        if (event.failure)
            g_late_failures.push_back({event.origin, std::move(event.text)});
        else
            std::cout << event.text << "\n";
    }
    show_late_failures();
}

/// Once a second: the game's process name, green while it runs and red once it is gone, and its id.
static void poll_process(void *data)
{
    if (g_console_closing)
    {
        g_main_window->do_callback();
        return;
    }

    ProcessStatus *status = static_cast<ProcessStatus *>(data);
    Trainer *trainer = status->trainer;
    std::string details; // a reason is for a click's alert; the status line shows the state
    const bool running = game_running(trainer, details);

    std::string exe;
    const std::wstring exeW = trainer->getProcessName();
    if (!exeW.empty())
    {
        int size_needed = WideCharToMultiByte(CP_UTF8, 0, exeW.c_str(), -1, nullptr, 0, nullptr, nullptr);
        if (size_needed > 0)
        {
            exe.resize(size_needed - 1);
            WideCharToMultiByte(CP_UTF8, 0, exeW.c_str(), -1, &exe[0], size_needed, nullptr, nullptr);
        }
    }
    const DWORD processId = trainer->getProcessId();

    status->exe->copy_label(exe.c_str());
    status->exe->labelcolor(running ? FL_DARK_GREEN : FL_RED);
    status->exe->labelsize(font_size);

    status->id->copy_label(processId ? std::to_string(processId).c_str() : "N/A");
    status->id->labelcolor(FL_WHITE);
    status->id->labelsize(font_size);

    invalidate_label(status->exe);
    invalidate_label(status->id);

    Fl::repeat_timeout(1.0, poll_process, data);
}

// ============================================================
// Game launch (cdp)
// ============================================================

// Templates, so that only a trainer whose class can launch the game compiles them - and only a cdp
// trainer links comdlg32 for the browse dialog.

template <class T>
struct GameLauncher
{
    T *trainer;
    Fl_Input *path; // null when the launch needs no path
};

template <class T>
static void browse_game_callback(Fl_Widget *, void *data)
{
    // The dialog runs a message loop of its own, which would let a second click open another.
    static bool open = false;
    if (open)
        return;
    open = true;

    GameLauncher<T> *launcher = static_cast<GameLauncher<T> *>(data);

    wchar_t path[MAX_PATH] = {};
    MultiByteToWideChar(CP_UTF8, 0, launcher->path->value(), -1, path, MAX_PATH);
    wchar_t title[256] = {};
    MultiByteToWideChar(CP_UTF8, 0, t("Select Game Executable"), -1, title, 256);

    OPENFILENAMEW ofn = {};
    ofn.lStructSize = sizeof(ofn);
    ofn.lpstrFilter = L"Executables (*.exe)\0*.exe\0All Files\0*.*\0";
    ofn.lpstrFile = path;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrTitle = title;
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;

    if (GetOpenFileNameW(&ofn))
    {
        char utf8[MAX_PATH * 3] = {};
        WideCharToMultiByte(CP_UTF8, 0, path, -1, utf8, sizeof(utf8), nullptr, nullptr);
        launcher->path->value(utf8);
        launcher->trainer->gamePath = utf8;
        launcher->trainer->saveSettings();
    }

    open = false;
}

template <class T>
static void launch_game_callback(Fl_Widget *, void *data)
{
    GameLauncher<T> *launcher = static_cast<GameLauncher<T> *>(data);
    T *trainer = launcher->trainer;

    if (launcher->path)
    {
        trainer->gamePath = launcher->path->value();
        if (trainer->gamePath.empty())
        {
            trainer_alert(t("Please set the game path first."));
            return;
        }
    }

    std::string details;
    if (!run_captured([trainer] { return trainer->launchGame(); }, details))
        trainer_alert(failure_message("Failed to launch game.", "", details));
}

/// For a trainer that launches the game, the row that does, at the top of column; for any other,
/// nothing. The path is shown read-only: the browse button is the way to change it, and saves it.
template <class T>
static void place_game_launcher(Fl_Flex *column, T &trainer)
{
    if constexpr (requires(T &game) { game.launchGame(); })
    {
        Fl_Flex *row = new Fl_Flex(0, 0, 0, 0, Fl_Flex::HORIZONTAL);
        row->gap(5);

        GameLauncher<T> *launcher = new GameLauncher<T>{&trainer, nullptr};

        if (trainer.needsGamePath())
        {
            Fl_Box *text = new Fl_Box(0, 0, 0, 0);
            tr(text, "Game Path:");

            Fl_Input *path = new Fl_Input(0, 0, 0, 0);
            row->fixed(path, UI_INPUT_WIDTH);
            path->value(trainer.gamePath.c_str());
            path->textfont(FL_FREE_FONT);
            path->textsize(font_size);
            path->readonly(1);
            launcher->path = path;

            Fl_Button *browse = new Fl_Button(0, 0, 0, 0, "...");
            row->fixed(browse, 30);
            browse->labelfont(FL_FREE_FONT);
            browse->labelsize(font_size);
            browse->callback(browse_game_callback<T>, launcher);
        }

        Fl_Button *launch = new Fl_Button(0, 0, 0, 0);
        row->fixed(launch, 120);
        tr(launch, "Launch Game");
        launch->callback(launch_game_callback<T>, launcher);

        row->end();
        column->fixed(row, UI_OPTION_HEIGHT);

        Fl_Box *gap = new Fl_Box(0, 0, 0, 0);
        column->fixed(gap, 5);
    }
}

// ============================================================
// Window
// ============================================================

static void update_window_title()
{
    if (!g_main_window)
        return;

    std::string title = std::string(t(trainer_app.name)) + " | Game ver." + trainer_app.gameVersion +
                        " | Trainer ver." + trainer_app.trainerVersion;
    g_main_window->copy_label(title.c_str());
}

/// Everything that depends on the language: the labels, the widths sized to them, the title.
static void apply_language(const std::string &lang)
{
    change_language(lang);
    align_watch_labels();
    fit_columns();
    update_window_title();
    g_main_window->redraw();
}

/// A language button; its user data is the language code.
static void language_callback(Fl_Widget *, void *lang)
{
    apply_language(static_cast<const char *>(lang));
}

static Fl_Radio_Round_Button *make_language_button(const char *text, const char *lang)
{
    Fl_Radio_Round_Button *button = new Fl_Radio_Round_Button(0, 0, 0, 0, text);
    if (language == lang)
        button->set();
    button->labelfont(FL_FREE_FONT);
    button->labelsize(font_size);
    button->labelcolor(FL_WHITE);
    button->callback(language_callback, (void *)lang);
    return button;
}

static void main_window_close_callback(Fl_Widget *w, void *)
{
    turn_off_all_toggles();
    // An open lookup window would otherwise keep the trainer running with its main window gone.
    for (InfoTableData *table : g_info_tables)
        if (table->window)
            Fl::delete_widget(table->window);
    if (font_handle)
        RemoveFontMemResourceEx(font_handle);
    Fl::delete_widget(w);
}

int main(int argc, char **argv)
{
    Trainer trainer;
    load_language();
    load_translations("TRANSLATION_JSON");

    int win_w = trainer_app.width;
    int win_h = trainer_app.height;
    int win_x = (Fl::w() - win_w) / 2;
    int win_y = (Fl::h() - win_h) / 2;

    g_main_window = new Fl_Window(win_x, win_y, win_w, win_h);
    Fl::scheme("gtk+");
    Fl::set_color(FL_FREE_COLOR, 0x1c1c1c00);
    g_main_window->color(FL_FREE_COLOR);
    g_main_window->icon((char *)LoadIconA(GetModuleHandle(NULL), "APP_ICON"));
    g_main_window->callback(main_window_close_callback);
    SetConsoleCtrlHandler(console_control_handler, TRUE);

    DWORD font_mem_size = 0;
    DWORD num_fonts = 0;
    const unsigned char *font_data = load_resource("FONT_TTF", font_mem_size);
    font_handle = AddFontMemResourceEx((void *)font_data, font_mem_size, nullptr, &num_fonts);
    Fl::set_font(FL_FREE_FONT, "Noto Sans SC");
    fl_font(FL_FREE_FONT, font_size);

    // ------------------------------------------------------------------
    // Top Row: Language Selection
    // ------------------------------------------------------------------
    int lang_flex_height = 30;
    int lang_flex_width = 200;

    Fl_Flex *lang_flex = new Fl_Flex(g_main_window->w() - lang_flex_width, 0, lang_flex_width, lang_flex_height,
                                     Fl_Flex::HORIZONTAL);
    lang_flex->color(FL_BLACK);
    make_language_button("English", "en_US");
    make_language_button("简体中文", "zh_CN");
    lang_flex->end();

    // ------------------------------------------------------------------
    // Left Column: Image and Process Status
    // ------------------------------------------------------------------
    std::pair<int, int> imageSize = std::make_pair(200, 300);

    DWORD img_size = 0;
    const unsigned char *img_data = load_resource("LOGO_IMG", img_size);
    if (img_data && img_size > 0)
    {
        Fl_JPEG_Image *game_img = new Fl_JPEG_Image(nullptr, img_data, (int)img_size);
        game_img->scale(imageSize.first, imageSize.second, 1, 0);
        Fl_Box *img_box = new Fl_Box(UI_LEFT_MARGIN, lang_flex_height, imageSize.first, imageSize.second);
        img_box->image(game_img);
    }

    Fl_Box *process_name = new Fl_Box(UI_LEFT_MARGIN, lang_flex_height + imageSize.second + 10, imageSize.first, font_size);
    process_name->align(FL_ALIGN_TOP_LEFT | FL_ALIGN_INSIDE);
    tr(process_name, "Process Name:");

    Fl_Box *process_exe = new Fl_Box(UI_LEFT_MARGIN, lang_flex_height + imageSize.second + font_size + 20, imageSize.first, font_size);
    process_exe->align(FL_ALIGN_TOP_LEFT | FL_ALIGN_INSIDE);

    Fl_Flex *process_id_flex = new Fl_Flex(UI_LEFT_MARGIN, lang_flex_height + imageSize.second + font_size + 55, imageSize.first, font_size, Fl_Flex::HORIZONTAL);
    process_id_flex->gap(5);

    Fl_Box *process_id_label = new Fl_Box(0, 0, 0, 0);
    process_id_label->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
    tr(process_id_label, "Process ID:");

    Fl_Box *process_id = new Fl_Box(0, 0, 0, 0);
    process_id->align(FL_ALIGN_TOP_LEFT | FL_ALIGN_INSIDE);

    process_id_flex->end();

    Fl::add_timeout(0, poll_process, new ProcessStatus{&trainer, process_exe, process_id});

    // What the game side says outside its answers: a payload's log and failures after an answer, a
    // cdp page's failures. A trainer with neither simply never has any.
    Fl::add_timeout(0, take_payload_events<Trainer>, &trainer);

    // ------------------------------------------------------------------
    // Right Column: Options
    // ------------------------------------------------------------------
    int options_x = imageSize.first + UI_LEFT_MARGIN;
    int options_y = lang_flex_height;
    int options_w = g_main_window->w() - options_x;
    int options_h = g_main_window->h() - lang_flex_height;
    // Fl_Flex has one uniform gap, but the manifest gives each column its own - so gap(0) and an
    // explicit box per gap. The columns themselves are sized by fit_columns() once their rows exist.
    Fl_Flex *columns_flex = new Fl_Flex(options_x, options_y, options_w, options_h, Fl_Flex::HORIZONTAL);
    columns_flex->margin(0, 20, 20, 20);
    columns_flex->gap(0);
    g_columns_flex = columns_flex;

    std::vector<Fl_Flex *> columns;

    for (int i = 0; i < trainer_app_column_count; ++i)
    {
        // Constructing an Fl_Group leaves it current, so set the target group explicitly.
        Fl_Group::current(columns_flex);
        Fl_Box *gap = new Fl_Box(0, 0, 0, 0);
        columns_flex->fixed(gap, trainer_app_column_gaps[i]);

        Fl_Flex *column = new Fl_Flex(0, 0, 0, 0, Fl_Flex::VERTICAL);
        column->gap(trainer_app.rowGap);

        Fl_Group::current(column);
        if (i == 0)
            place_game_launcher(column, trainer); // above the options, however they are aligned

        // Centred pads both ends, top-aligned only the tail - so this box precedes the options.
        if (trainer_app.align == ColumnAlign::Center)
            new Fl_Box(0, 0, 0, 0);
        column->end();

        columns.push_back(column);
    }

    TrainerUI ui(&trainer, columns);
    register_cheats(ui);

    // Closing waits until the options exist, so the trailing box lands last.
    for (Fl_Flex *column : columns)
    {
        Fl_Group::current(column);
        new Fl_Box(0, 0, 0, 0);
        column->end();
    }

    // The only flexible child left once the columns are fitted: it takes the width they leave.
    Fl_Group::current(columns_flex);
    new Fl_Box(0, 0, 0, 0);
    columns_flex->end();
    g_columns = columns;

    g_main_window->end();
    apply_language(language);
    g_main_window->show(argc, argv);
    return Fl::run();
}
