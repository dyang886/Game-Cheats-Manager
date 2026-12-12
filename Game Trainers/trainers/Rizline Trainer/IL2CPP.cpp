// IL2CPP.cpp
// The payload injected into Rizline. Each export runs on a thread the trainer starts in the game and
// answers through gcm::Serve() (NativePayload.h): "OK", or the reason it refused.
//
// God Mode is a flag that hooks on both in-level controllers' GetJudge read: the method that takes
// every judgement - perfect, bad or miss - and moves the life bar. Set Result plays the chart the
// song list has selected, the way its Play button does, and ends the song as soon as it starts, with
// the counters a run with that many Bads and Misses would have left. From there the game's own end of
// a song takes over: the result screen, the merge into the best score, the save, achievements and
// stats. With Overwrite ticked, a hook on BestScore.Update puts the run in place of the chart's best
// score instead of merging it, so the record can go down as well as up. Set Result's first half runs
// on the main thread through gcm::RunCheat(), drained by a hook on GameManager.Update; its second half
// runs in a hook on the level's own Update. Game methods are
// called through il2cpp_runtime_invoke, so a managed exception comes back as text rather than
// unwinding through here.
//
// How the game judges, scores and fails a song, and where each rule below comes from, is in
// docs/game_specifics/rizline_internals.md.
#pragma warning(disable : 4996)

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>

#include "NativePayload.h"
#include "il2cpp/il2cpp.h"

using namespace IL2CPP;

/// Mirrors Trainer::CheatArgs in trainer.h, which copies it into the game byte for byte.
struct CheatArgs
{
    int32_t enable;
    int32_t bad;
    int32_t miss;
    int32_t overwrite;
};

namespace
{
// ================================================================================================
// Facts from the game's code that no name carries
// ================================================================================================

/// GetJudge adds each judgement's change to the life and caps the result at 1; below 0 the run
/// crashes. Starting a judgement from this much life, no change can take it below 0, and the cap
/// brings it back to full.
constexpr float kLifeHeadroom = 100.0f;
constexpr float kFullLife = 1.0f;

/// The Riz Time share of the complete rate: a run's rate is its combo score over the chart's, plus
/// this times the Riz Time notes hit over all of them. 1.2 is 120%, an all perfect.
constexpr float kRizTimeWeight = 0.2f;

/// What a Riz Time Max Perfect gives back to the life bar, divided by the chart's Riz Time notes.
constexpr float kMaxPerfectHeal = 1.3f;

/// A Bad costs this share of a Miss's damage.
constexpr float kBadDamage = 0.2f;

/// The life bar mode in which the song stops the moment the bar runs out; the game then marks the
/// level itself crashed as well.
constexpr int kStopOnCrash = 3;

/// The judgement distribution's bucket for a hit exactly on time: (0 + 0.095) / 0.01.
constexpr int kOnTimeBucket = 9;

/// InsideLevelResult.ToBestScore records a run only when the mods' scale on its rate is above this;
/// below it (a mod that lowers the score) the record it gives has score 0 and no marks.
constexpr float kRecordedScale = 0.99999f;

/// A plan the level never picked up is dropped after this long; Play starts a song in seconds.
constexpr ULONGLONG kPlanLifetimeMs = 60000;

constexpr const char *kOpenSongList = "Please open the song list first.";
constexpr const char *kTooManyMisses = "There are more misses than notes in this chart.";
constexpr const char *kAutoPlayOn = "Please turn off the Auto Play mod first.";
constexpr const char *kNotReady = "The song is not ready to play yet. Try again in a moment.";
constexpr const char *kSongNotStarted = "The song did not start, so no result was set.";

// ================================================================================================
// What the cheats read and write, resolved by name once
// ================================================================================================

/// The fields of one in-level controller that God Mode touches.
struct LifeFields
{
    int life = 0;    // _life: 0 to 1
    int crashed = 0; // _crashed: the run has failed
    int border = 0;  // _borderHealthBar: a mod that computes the life from the counts instead
};

/// NormalModeInLevelController's counters: what GetJudge keeps during a song and ControllerOver
/// turns into the result.
struct RunFields
{
    int levelParams = 0, levelInfo = 0;               // InLevelController's
    int ready = 0;                                    // _instantiateReady: the counts below are set
    int allCombo = 0, maxComboScore = 0, rizTime = 0; // notes, the ramp's total, Riz Time notes
    int comboScore = 0, nowCombo = 0, maxCombo = 0;
    int nowPercent = 0, notePercent = 0, rizPercent = 0;
    int miss = 0, rizMiss = 0, bad = 0, perfect = 0, maxPerfect = 0;
    int early = 0, late = 0, earlyDetail = 0, lateDetail = 0;
    int damage = 0, judgeCount = 0, lifeBarMode = 0, noBad = 0, borderTarget = 0, rateScale = 0;
};

struct Game
{
    // UnityEngine
    int cachedPtr = 0;                              // Object.m_CachedPtr: zero once destroyed
    const MethodInfo *isActiveAndEnabled = nullptr; // Behaviour.get_isActiveAndEnabled()

    // NormalModeInLevelController / ChallengeInLevelController
    void *normalGetJudge = nullptr; // GetJudge(JudgeType, float)
    void *challengeGetJudge = nullptr;
    LifeFields normal, challenge;
    RunFields run;
    void *normalUpdate = nullptr;           // Update(): where a planned result is applied
    const MethodInfo *levelOver = nullptr;  // LevelOver(): the end of a song

    // InsideLevelParams / LevelMetadata: which chart a level is playing
    int paramsMetadata = 0;
    Il2CppClass *levelMetadata = nullptr;
    int metadataChart = 0; // LevelMetadata.chartInfo: the LevelDifference

    // InLevel.LevelInformation / InLevel.ProgressControl
    int infoProgress = 0, infoLevelOver = 0, infoCrashed = 0;
    int progressPlaying = 0, progressGameOver = 0;

    // The song list: LevelListControl.instance -> levelLoopList -> levelCardControl
    FieldInfo *listInstance = nullptr;
    int listLoop = 0, loopCard = 0;
    int cardLevel = 0, cardChartIndex = 0, cardOnPlay = 0; // the selected Level, its difficulty
    const MethodInfo *playLevel = nullptr;                 // LevelCardControl.PlayLevel(): Play

    // Level / List<LevelDifference> / LevelDifference / ChartInfo
    int levelCharts = 0;
    int listItems = 0, listSize = 0;
    int diffChart = 0, diffBest = 0;
    int chartId = 0, chartMaxHit = 0;

    // BestScore: a chart's record, and the result screen that merges a run into it
    int bestScore = 0, bestRate = 0, bestFullCombo = 0, bestClear = 0, bestHit = 0, bestBad = 0, bestMiss = 0;
    void *bestUpdate = nullptr;  // BestScore.Update(LevelDifference): the merge
    void *resultStart = nullptr; // LevelOverControl.Start(): the result screen records the run

    // Mods and the cursor
    const MethodInfo *getAutoPlay = nullptr; // static ModsControl.get_AutoPlay()
    const MethodInfo *setHide = nullptr;     // static HideMouse.set_Hide(bool)

    // The frame hook
    void *gameUpdate = nullptr; // GameManager.Update()
};

Game g;

/// Looks members up by name and keeps a list of every one it could not find, so a game update that
/// renames something is reported in full rather than one name per attempt.
class Resolver
{
public:
    Il2CppClass *type(const char *assembly, const char *ns, const char *name)
    {
        const Il2CppAssembly *found = API::il2cpp_domain_assembly_open(domain, assembly);
        Il2CppClass *klass = found ? API::il2cpp_class_from_name(API::il2cpp_assembly_get_image(found), ns, name) : nullptr;
        if (!klass)
            miss(name);
        return klass;
    }

    /// A field of the class or of a class it derives from.
    FieldInfo *field(Il2CppClass *klass, const char *name)
    {
        if (!klass)
            return nullptr;
        FieldInfo *found = API::il2cpp_class_get_field_from_name(klass, name);
        if (!found)
            miss(klass, name);
        return found;
    }

    int offset(Il2CppClass *klass, const char *name)
    {
        FieldInfo *found = field(klass, name);
        return found ? static_cast<int>(API::il2cpp_field_get_offset(found)) : 0;
    }

    const MethodInfo *method(Il2CppClass *klass, const char *name, int params)
    {
        if (!klass)
            return nullptr;
        void *iter = nullptr;
        while (const MethodInfo *candidate = API::il2cpp_class_get_methods(klass, &iter))
            if (strcmp(API::il2cpp_method_get_name(candidate), name) == 0 &&
                static_cast<int>(API::il2cpp_method_get_param_count(candidate)) == params)
                return candidate;
        miss(klass, name);
        return nullptr;
    }

    void *code(Il2CppClass *klass, const char *name, int params)
    {
        const MethodInfo *found = method(klass, name, params);
        return found ? reinterpret_cast<void *>(found->methodPointer) : nullptr;
    }

    /// The class of a field's declared type, e.g. List<LevelDifference> for Level.chartInfos.
    Il2CppClass *fieldClass(Il2CppClass *klass, const char *name)
    {
        FieldInfo *found = field(klass, name);
        return found ? API::il2cpp_type_get_class_or_element_class(API::il2cpp_field_get_type(found)) : nullptr;
    }

    const std::string &missing() const { return missing_; }

private:
    void miss(const char *name) { append(name); }
    void miss(Il2CppClass *klass, const char *member) { append(std::string(API::il2cpp_class_get_name(klass)) + "." + member); }
    void append(const std::string &name) { missing_ += missing_.empty() ? name : ", " + name; }

    std::string missing_;
};

LifeFields ResolveLife(Resolver &r, Il2CppClass *controller)
{
    LifeFields f;
    f.life = r.offset(controller, "_life");
    f.crashed = r.offset(controller, "_crashed");
    f.border = r.offset(controller, "_borderHealthBar");
    return f;
}

RunFields ResolveRun(Resolver &r, Il2CppClass *c)
{
    RunFields f;
    f.levelParams = r.offset(c, "LevelParams");
    f.levelInfo = r.offset(c, "LevelInformation");
    f.ready = r.offset(c, "_instantiateReady");
    f.allCombo = r.offset(c, "_allComboNum");
    f.maxComboScore = r.offset(c, "_maxComboScore");
    f.rizTime = r.offset(c, "_challengeTimeComboNum");
    f.comboScore = r.offset(c, "_comboScore");
    f.nowCombo = r.offset(c, "_nowCombo");
    f.maxCombo = r.offset(c, "_maxCombo");
    f.nowPercent = r.offset(c, "_nowPercent");
    f.notePercent = r.offset(c, "_nowNotePercent");
    f.rizPercent = r.offset(c, "_nowChallengeTimeNotePercent");
    f.miss = r.offset(c, "_miss");
    f.rizMiss = r.offset(c, "_challengeTimeMiss");
    f.bad = r.offset(c, "_bad");
    f.perfect = r.offset(c, "_perfect");
    f.maxPerfect = r.offset(c, "_maxPerfect");
    f.early = r.offset(c, "_early");
    f.late = r.offset(c, "_late");
    f.earlyDetail = r.offset(c, "_earlyIngame");
    f.lateDetail = r.offset(c, "_lateIngame");
    f.damage = r.offset(c, "_damage");
    f.judgeCount = r.offset(c, "_judgeCount");
    f.lifeBarMode = r.offset(c, "_lifeBarMode");
    f.noBad = r.offset(c, "_noBad");
    f.borderTarget = r.offset(c, "_borderTarget");
    f.rateScale = r.offset(c, "_completeRateScale");
    return f;
}

bool Resolve(std::string &error)
{
    Resolver r;
    const char *unity = "UnityEngine.CoreModule";
    const char *game = "Assembly-CSharp";

    Il2CppClass *object = r.type(unity, "UnityEngine", "Object");
    Il2CppClass *behaviour = r.type(unity, "UnityEngine", "Behaviour");
    g.cachedPtr = r.offset(object, "m_CachedPtr");
    g.isActiveAndEnabled = r.method(behaviour, "get_isActiveAndEnabled", 0);

    Il2CppClass *normal = r.type(game, "", "NormalModeInLevelController");
    Il2CppClass *challenge = r.type(game, "", "ChallengeInLevelController");
    g.normalGetJudge = r.code(normal, "GetJudge", 2);
    g.challengeGetJudge = r.code(challenge, "GetJudge", 2);
    g.normal = ResolveLife(r, normal);
    g.challenge = ResolveLife(r, challenge);
    g.run = ResolveRun(r, normal);
    g.normalUpdate = r.code(normal, "Update", 0);
    g.levelOver = r.method(normal, "LevelOver", 0);

    Il2CppClass *params = r.type(game, "", "InsideLevelParams");
    g.paramsMetadata = r.offset(params, "metadata");
    g.levelMetadata = r.type(game, "", "LevelMetadata");
    g.metadataChart = r.offset(g.levelMetadata, "chartInfo");

    Il2CppClass *info = r.type(game, "InLevel", "LevelInformation");
    Il2CppClass *progress = r.type(game, "InLevel", "ProgressControl");
    g.infoProgress = r.offset(info, "progressControl");
    g.infoLevelOver = r.offset(info, "levelOver");
    g.infoCrashed = r.offset(info, "crashed");
    g.progressPlaying = r.offset(progress, "isPlaying");
    g.progressGameOver = r.offset(progress, "_gameOver");

    Il2CppClass *list = r.type(game, "", "LevelListControl");
    Il2CppClass *loop = r.type(game, "", "LevelLoopList");
    Il2CppClass *card = r.type(game, "", "LevelCardControl");
    g.listInstance = r.field(list, "instance");
    g.listLoop = r.offset(list, "levelLoopList");
    g.loopCard = r.offset(loop, "levelCardControl");
    g.cardLevel = r.offset(card, "level");
    g.cardChartIndex = r.offset(card, "currentChartIndex");
    g.cardOnPlay = r.offset(card, "onPlay");
    g.playLevel = r.method(card, "PlayLevel", 0);

    Il2CppClass *level = r.type(game, "", "Level");
    Il2CppClass *charts = r.fieldClass(level, "chartInfos");
    Il2CppClass *difference = r.type(game, "", "LevelDifference");
    Il2CppClass *chart = r.type(game, "", "ChartInfo");
    g.levelCharts = r.offset(level, "chartInfos");
    g.listItems = r.offset(charts, "_items");
    g.listSize = r.offset(charts, "_size");
    g.diffChart = r.offset(difference, "chartInfo");
    g.diffBest = r.offset(difference, "bestScore");
    g.chartId = r.offset(chart, "id");
    g.chartMaxHit = r.offset(chart, "maxHit");

    Il2CppClass *best = r.type(game, "", "BestScore");
    g.bestScore = r.offset(best, "score");
    g.bestRate = r.offset(best, "completeRate");
    g.bestFullCombo = r.offset(best, "isFullCombo");
    g.bestClear = r.offset(best, "isClear");
    g.bestHit = r.offset(best, "hit");
    g.bestBad = r.offset(best, "bad");
    g.bestMiss = r.offset(best, "miss");
    g.bestUpdate = r.code(best, "Update", 1);
    g.resultStart = r.code(r.type(game, "", "LevelOverControl"), "Start", 0);

    g.getAutoPlay = r.method(r.type(game, "", "ModsControl"), "get_AutoPlay", 0);
    g.setHide = r.method(r.type(game, "", "HideMouse"), "set_Hide", 1);

    Il2CppClass *gameManager = r.type(game, "", "GameManager");
    g.gameUpdate = r.code(gameManager, "Update", 0);

    if (!r.missing().empty())
    {
        error = "Not found in this version of the game: " + r.missing();
        return false;
    }
    return true;
}

// ================================================================================================
// Reaching into objects
// ================================================================================================

template <class T>
T &At(void *object, int offset)
{
    return *reinterpret_cast<T *>(static_cast<char *>(object) + offset);
}

/// A Unity object whose native side still exists. A destroyed one keeps its managed shell, which C#
/// compares equal to null.
bool Alive(void *object)
{
    return object && At<void *>(object, g.cachedPtr) != nullptr;
}

std::string Utf8(Il2CppString *text)
{
    if (!text)
        return {};
    const Il2CppChar *chars = API::il2cpp_string_chars(text);
    const int length = API::il2cpp_string_length(text);
    const int size = WideCharToMultiByte(CP_UTF8, 0, reinterpret_cast<const wchar_t *>(chars), length, nullptr, 0, nullptr, nullptr);
    std::string out(size, '\0');
    WideCharToMultiByte(CP_UTF8, 0, reinterpret_cast<const wchar_t *>(chars), length, out.data(), size, nullptr, nullptr);
    return out;
}

/// Calls a game method through the runtime, so a managed exception comes back as its type and
/// message instead of unwinding through this DLL.
bool Invoke(const MethodInfo *method, void *self, void **params, std::string &error, Il2CppObject **result = nullptr)
{
    Il2CppException *exception = nullptr;
    Il2CppObject *value = API::il2cpp_runtime_invoke(method, self, params, &exception);
    if (exception)
    {
        char text[1024] = {};
        API::il2cpp_format_exception(exception, text, sizeof(text));
        error = text;
        return false;
    }
    if (result)
        *result = value;
    return true;
}

/// A method returning bool, called on self (null for a static one).
bool InvokeBool(const MethodInfo *method, void *self, bool &value, std::string &error)
{
    Il2CppObject *boxed = nullptr;
    if (!Invoke(method, self, nullptr, error, &boxed))
        return false;
    value = boxed && *static_cast<bool *>(API::il2cpp_object_unbox(boxed));
    return true;
}

/// The id of a ChartInfo, e.g. "chart.RuleTheWorld.VauBoy.0.IN".
std::string ChartId(void *chart)
{
    return chart ? Utf8(At<Il2CppString *>(chart, g.chartId)) : std::string();
}

// ================================================================================================
// God Mode
// ================================================================================================

std::atomic<bool> g_god{false};

/// Around one GetJudge call while God Mode is on: the run is not crashed, the life cannot reach 0,
/// and the border health bar mod - which sets the life from the counts rather than adding to it - is
/// off for the call. Afterwards the mod is back and the life is full. The judgement itself counts as
/// it would: a miss is still a miss, for the combo, the counts and the score.
class LifeGuard
{
public:
    LifeGuard(void *controller, const LifeFields &fields) : controller(controller), fields(fields)
    {
        border = At<int32_t>(controller, fields.border);
        At<int32_t>(controller, fields.border) = 0;
        At<bool>(controller, fields.crashed) = false;
        At<float>(controller, fields.life) = kLifeHeadroom;
    }

    ~LifeGuard()
    {
        At<int32_t>(controller, fields.border) = border;
        At<bool>(controller, fields.crashed) = false;
        At<float>(controller, fields.life) = kFullLife;
    }

    LifeGuard(const LifeGuard &) = delete;
    LifeGuard &operator=(const LifeGuard &) = delete;

private:
    void *controller;
    const LifeFields &fields;
    int32_t border = 0;
};

// ================================================================================================
// Set Result
// ================================================================================================

/// A result waiting for the level its Play started. Only the main thread touches it.
struct Plan
{
    bool pending = false;
    int bad = 0, miss = 0;
    bool overwrite = false; // the run replaces the chart's best score rather than merging into it
    std::string chart;      // the ChartInfo id the level must be playing
    ULONGLONG madeAt = 0;
    uint64_t origin = 0; // the click it answers, for a failure after the answer
};

Plan g_plan;

/// The level whose song Set Result has ended, by its InsideLevelParams. Its notes still scroll
/// until the result screen loads; their judgements are dropped so the run stays as set. The result
/// screen clears it, so a Retry from there plays as normal.
void *g_endedLevel = nullptr;

/// The chart whose best score the result screen is to overwrite with the ended run, rather than
/// merge it into; empty for none. Set with g_endedLevel and cleared with it.
std::string g_overwriteChart;

/// The song list's card: what the list shows as selected. Null when the song list is not the screen
/// in front.
void *SongCard()
{
    void *list = nullptr;
    API::il2cpp_field_static_get_value(g.listInstance, &list);
    if (!Alive(list))
        return nullptr;

    bool active = false;
    std::string error;
    if (!InvokeBool(g.isActiveAndEnabled, list, active, error) || !active)
        return nullptr;

    void *loop = At<void *>(list, g.listLoop);
    void *card = Alive(loop) ? At<void *>(loop, g.loopCard) : nullptr;
    return Alive(card) ? card : nullptr;
}

/// The ChartInfo the card has selected, or null.
void *SelectedChart(void *card)
{
    void *level = At<void *>(card, g.cardLevel);
    void *charts = level ? At<void *>(level, g.levelCharts) : nullptr;
    if (!charts)
        return nullptr;
    const int index = At<int32_t>(card, g.cardChartIndex);
    Il2CppArray *items = At<Il2CppArray *>(charts, g.listItems);
    if (!items || index < 0 || index >= At<int32_t>(charts, g.listSize))
        return nullptr;
    void *difference = reinterpret_cast<void **>(reinterpret_cast<char *>(items) + sizeof(Il2CppArray))[index];
    return difference ? At<void *>(difference, g.diffChart) : nullptr;
}

/// On the song list: presses Play for the selected chart, as the Play button does, and leaves the
/// plan for the level to pick up when its song starts. The Play button's own conditions apply - a
/// song already starting, the list still moving, the preview not loaded - and are refused with a
/// reason rather than ignored.
std::string StartResult(int bad, int miss, bool overwrite, uint64_t origin)
{
    void *card = SongCard();
    if (!card)
        return kOpenSongList;
    void *chart = SelectedChart(card);
    if (!chart)
        return kOpenSongList;
    if (miss > At<int32_t>(chart, g.chartMaxHit))
        return kTooManyMisses;

    std::string error;
    bool autoPlay = false;
    if (!InvokeBool(g.getAutoPlay, nullptr, autoPlay, error))
        return error;
    if (autoPlay) // an auto-played song goes back to the song list and records nothing
        return kAutoPlayOn;
    if (At<bool>(card, g.cardOnPlay))
        return kNotReady;

    const std::string id = ChartId(chart);
    g_plan = Plan{true, bad, miss, overwrite, id, GetTickCount64(), origin};
    if (!Invoke(g.playLevel, card, nullptr, error))
    {
        g_plan.pending = false;
        return error;
    }
    if (!At<bool>(card, g.cardOnPlay))
    {
        g_plan.pending = false;
        return kNotReady;
    }

    gcm::Log() << "[+] Playing " << id << " to end it with " << bad << " Bad, " << miss << " Miss"
               << (overwrite ? ", overwriting its best score" : "");
    return gcm::kOk;
}

/// The combo score of an unbroken run of this many hits. GetJudge raises the combo by 1 while it is
/// 4 or less, by 2 up to 10, by 3 up to 19 and by 4 from there, and adds the same to the score.
int RampScore(int hits)
{
    int combo = 0;
    for (int i = 0; i < hits; ++i)
        combo += combo <= 4 ? 1 : combo <= 10 ? 2 : combo <= 19 ? 3 : 4;
    return combo;
}

/// What a run of the plan leaves in the level's counters, by the game's own judging rules. Every
/// note is hit exactly on time but the misses; every Riz Time note hit is a Max Perfect. The Misses
/// and Bads fall evenly through the song, each one breaking the combo, and the misses land on Riz
/// Time notes in proportion to them. The run fails only if the life bar runs out with every Riz
/// Time heal arriving when it is needed - or, under the border health bar mod, if the final rate is
/// under its line, which is where the mod's bar is lowest.
struct Run
{
    int miss = 0, rizMiss = 0, bad = 0, perfect = 0, maxPerfect = 0;
    int comboScore = 0, nowCombo = 0, maxCombo = 0;
    float notePercent = 0, rizPercent = 0, nowPercent = 0;
    float life = 0;
    bool crashed = false;
};

Run PlanRun(void *c, int bad, int miss)
{
    const RunFields &f = g.run;
    const int notes = At<int32_t>(c, f.allCombo);
    const int rizNotes = At<int32_t>(c, f.rizTime);
    const int ordinary = notes - rizNotes;

    Run run;
    run.miss = std::clamp(miss, 0, notes);
    run.bad = At<bool>(c, f.noBad) ? 0 : (std::max)(bad, 0); // with No Bad, the game ignores them

    const int proportional = rizNotes > 0 ? static_cast<int>(std::lround(static_cast<double>(run.miss) * rizNotes / notes)) : 0;
    run.rizMiss = std::clamp(proportional, (std::max)(0, run.miss - ordinary), (std::min)(rizNotes, run.miss));
    run.maxPerfect = rizNotes - run.rizMiss;
    run.perfect = ordinary - (run.miss - run.rizMiss);

    // The hits, split by the breaks into runs as even as they can be.
    const int hits = run.perfect + run.maxPerfect;
    const int runs = run.miss + run.bad + 1;
    const int shortRun = hits / runs, longRuns = hits % runs;
    run.comboScore = longRuns * RampScore(shortRun + 1) + (runs - longRuns) * RampScore(shortRun);
    run.maxCombo = RampScore(longRuns ? shortRun + 1 : shortRun);
    run.nowCombo = RampScore(shortRun);

    const int maxComboScore = At<int32_t>(c, f.maxComboScore);
    run.notePercent = maxComboScore > 0 ? static_cast<float>(run.comboScore) / static_cast<float>(maxComboScore) : 0.0f;
    run.rizPercent = rizNotes > 0 ? static_cast<float>(run.maxPerfect) / static_cast<float>(rizNotes) : 0.0f;
    run.nowPercent = (run.rizPercent * kRizTimeWeight + run.notePercent) * At<float>(c, f.rateScale);

    if (At<int32_t>(c, g.normal.border) != 0)
    {
        const float target = At<float>(c, f.borderTarget);
        const float rizKept = rizNotes > 0 ? 1.0f - static_cast<float>(run.rizMiss) / static_cast<float>(rizNotes) : 1.0f;
        const float life = (rizKept * kRizTimeWeight + run.notePercent - target) / (1.2f - target);
        run.crashed = life < 0.0f;
        run.life = std::clamp(life, 0.0f, kFullLife);
    }
    else
    {
        const float damage = At<float>(c, f.damage) * (static_cast<float>(run.miss) + kBadDamage * static_cast<float>(run.bad));
        const float heal = rizNotes > 0 ? kMaxPerfectHeal * static_cast<float>(run.maxPerfect) / static_cast<float>(rizNotes) : 0.0f;
        run.crashed = damage > kFullLife + heal;
        run.life = run.crashed ? 0.0f : std::clamp(kFullLife + heal - damage, 0.0f, kFullLife);
    }
    if (g_god) // God Mode: the bar never runs out, in a set run as in a played one
    {
        run.crashed = false;
        run.life = kFullLife;
    }
    return run;
}

/// Writes the run into the level's counters and ends its song the way ProgressControl does when the
/// music runs out: the level marked over, the progress marked finished so it does not end the song
/// a second time, LevelOver, and the cursor shown again. The level then shows its Clear, All Perfect
/// or Failed animation and loads the result screen, which reads these counters back through
/// ControllerOver.
std::string EndSong(void *c, void *info, void *progress, int bad, int miss)
{
    const RunFields &f = g.run;
    const Run run = PlanRun(c, bad, miss);

    At<int32_t>(c, f.miss) = run.miss;
    At<int32_t>(c, f.rizMiss) = run.rizMiss;
    At<int32_t>(c, f.bad) = run.bad;
    At<int32_t>(c, f.perfect) = run.perfect;
    At<int32_t>(c, f.maxPerfect) = run.maxPerfect;
    At<int32_t>(c, f.early) = 0;
    At<int32_t>(c, f.late) = 0;
    At<int32_t>(c, f.earlyDetail) = run.bad; // GetJudge counts a Bad as early
    At<int32_t>(c, f.lateDetail) = 0;
    At<int32_t>(c, f.comboScore) = run.comboScore;
    At<int32_t>(c, f.nowCombo) = run.nowCombo;
    At<int32_t>(c, f.maxCombo) = run.maxCombo;
    At<float>(c, f.notePercent) = run.notePercent;
    At<float>(c, f.rizPercent) = run.rizPercent;
    At<float>(c, f.nowPercent) = run.nowPercent;
    At<float>(c, g.normal.life) = run.life;
    At<bool>(c, g.normal.crashed) = run.crashed;

    if (Il2CppArray *distribution = At<Il2CppArray *>(c, f.judgeCount))
    {
        const int buckets = static_cast<int>(API::il2cpp_array_length(distribution));
        int32_t *counts = reinterpret_cast<int32_t *>(reinterpret_cast<char *>(distribution) + sizeof(Il2CppArray));
        std::fill(counts, counts + buckets, 0);
        if (kOnTimeBucket < buckets)
            counts[kOnTimeBucket] = run.perfect + run.maxPerfect;
    }

    At<bool>(info, g.infoLevelOver) = true;
    if (run.crashed && At<int32_t>(c, f.lifeBarMode) == kStopOnCrash)
        At<bool>(info, g.infoCrashed) = true;
    At<bool>(progress, g.progressGameOver) = true;
    g_endedLevel = At<void *>(c, f.levelParams);

    std::string error;
    if (!Invoke(g.levelOver, c, nullptr, error))
        return error;
    bool hide = false;
    void *hideParams[] = {&hide};
    if (!Invoke(g.setHide, nullptr, hideParams, error))
        return error;

    gcm::Log() << "[+] Song ended with " << run.perfect << " Perfect, " << run.maxPerfect << " Max Perfect, " << run.bad
               << " Bad, " << run.miss << " Miss (" << run.rizMiss << " in Riz Time), combo score " << run.comboScore
               << ", rate " << run.nowPercent * 100.0f << "%" << (run.crashed ? ", failed" : "");
    return gcm::kOk;
}

/// From the level's Update, every frame while a plan waits: once the song is playing and the level
/// has counted its notes, the plan becomes the run, if this level is playing the chart it was made
/// for. A plan for another chart is dropped, so a song started by hand is never touched.
void PickUpPlan(void *c)
{
    const RunFields &f = g.run;
    if (!At<bool>(c, f.ready) || At<int32_t>(c, f.allCombo) <= 0)
        return;
    void *info = At<void *>(c, f.levelInfo);
    void *progress = Alive(info) ? At<void *>(info, g.infoProgress) : nullptr;
    if (!Alive(progress) || !At<bool>(progress, g.progressPlaying) || At<bool>(info, g.infoLevelOver))
        return;

    void *params = At<void *>(c, f.levelParams);
    void *metadata = params ? At<void *>(params, g.paramsMetadata) : nullptr;
    void *difference = nullptr;
    if (metadata && API::il2cpp_object_get_class(static_cast<Il2CppObject *>(metadata)) == g.levelMetadata)
        difference = At<void *>(metadata, g.metadataChart);
    const std::string id = ChartId(difference ? At<void *>(difference, g.diffChart) : nullptr);

    const Plan plan = g_plan;
    g_plan.pending = false;
    if (id != plan.chart)
    {
        gcm::Log() << "[!] Set Result was for " << plan.chart << ", but " << (id.empty() ? "another level" : id) << " started; nothing was set.";
        return;
    }

    const std::string outcome = EndSong(c, info, progress, plan.bad, plan.miss);
    if (gcm::IsRefusal(outcome))
    {
        gcm::ReportFailure(plan.origin, outcome);
        return;
    }
    // A run under a mod that lowers the score records nothing; overwriting with it would erase the
    // record, so it is merged as the game merges it.
    if (plan.overwrite && At<float>(c, f.rateScale) > kRecordedScale)
        g_overwriteChart = plan.chart;
    else if (plan.overwrite)
        gcm::Log() << "[!] A mod lowers this run's score, so the game records nothing and the best score stays.";
}

// ================================================================================================
// Hooks
// ================================================================================================

typedef void (*GetJudge_t)(void *self, int32_t judgeType, float deltaTime, const MethodInfo *method);
GetJudge_t g_originalNormalGetJudge = nullptr;
GetJudge_t g_originalChallengeGetJudge = nullptr;

void Detour_NormalGetJudge(void *self, int32_t judgeType, float deltaTime, const MethodInfo *method)
{
    if (self && g_endedLevel && At<void *>(self, g.run.levelParams) == g_endedLevel)
        return; // the song Set Result ended: its result is already in the counters
    if (!g_god || !self)
        return g_originalNormalGetJudge(self, judgeType, deltaTime, method);
    LifeGuard guard(self, g.normal);
    g_originalNormalGetJudge(self, judgeType, deltaTime, method);
}

void Detour_ChallengeGetJudge(void *self, int32_t judgeType, float deltaTime, const MethodInfo *method)
{
    if (!g_god || !self)
        return g_originalChallengeGetJudge(self, judgeType, deltaTime, method);
    LifeGuard guard(self, g.challenge);
    g_originalChallengeGetJudge(self, judgeType, deltaTime, method);
}

typedef void (*Update_t)(void *self, const MethodInfo *method);
Update_t g_originalGameUpdate = nullptr;
Update_t g_originalNormalUpdate = nullptr;

/// One-off actions run here, on the main thread, after the original Update; and a plan whose song
/// never started is given up and reported.
void Detour_GameUpdate(void *self, const MethodInfo *method)
{
    g_originalGameUpdate(self, method);
    gcm::RunQueued();
    if (g_plan.pending && GetTickCount64() - g_plan.madeAt > kPlanLifetimeMs)
    {
        g_plan.pending = false;
        gcm::ReportFailure(g_plan.origin, kSongNotStarted);
    }
}

void Detour_NormalUpdate(void *self, const MethodInfo *method)
{
    g_originalNormalUpdate(self, method);
    if (!self)
        return;
    if (g_endedLevel && At<void *>(self, g.run.levelParams) != g_endedLevel)
    {
        // Another level is playing, so the ended one never reached its result screen.
        g_endedLevel = nullptr;
        g_overwriteChart.clear();
    }
    if (g_plan.pending)
        PickUpPlan(self);
}

typedef bool (*BestUpdate_t)(void *self, void *difference, const MethodInfo *method);
BestUpdate_t g_originalBestUpdate = nullptr;

/// The result screen merging a run (self) into its chart's best score. For the run Set Result ended
/// with Overwrite ticked, the record then takes every value of the run - score, rate, marks and
/// counts - and the merge reports a change, so the screen saves it. A chart's first record is the run
/// already.
bool Detour_BestScoreUpdate(void *self, void *difference, const MethodInfo *method)
{
    const bool changed = g_originalBestUpdate(self, difference, method);
    if (g_overwriteChart.empty() || !self || !difference)
        return changed;
    const std::string id = ChartId(At<void *>(difference, g.diffChart));
    if (id != g_overwriteChart)
        return changed;
    g_overwriteChart.clear();

    void *record = At<void *>(difference, g.diffBest);
    if (!record || record == self)
        return changed;
    At<int32_t>(record, g.bestScore) = At<int32_t>(self, g.bestScore);
    At<float>(record, g.bestRate) = At<float>(self, g.bestRate);
    At<bool>(record, g.bestFullCombo) = At<bool>(self, g.bestFullCombo);
    At<bool>(record, g.bestClear) = At<bool>(self, g.bestClear);
    At<int32_t>(record, g.bestHit) = At<int32_t>(self, g.bestHit);
    At<int32_t>(record, g.bestBad) = At<int32_t>(self, g.bestBad);
    At<int32_t>(record, g.bestMiss) = At<int32_t>(self, g.bestMiss);
    gcm::Log() << "[+] Best score of " << id << " overwritten: " << At<int32_t>(record, g.bestScore) << ", "
               << At<float>(record, g.bestRate) << "%, " << At<int32_t>(record, g.bestHit) << " Hit, "
               << At<int32_t>(record, g.bestBad) << " Bad, " << At<int32_t>(record, g.bestMiss) << " Miss";
    return true;
}

Update_t g_originalResultStart = nullptr;

/// The result screen: it reads the run, records it and checks achievements in Start. After that the
/// level Set Result ended is gone, so nothing of it is kept for the next song.
void Detour_ResultStart(void *self, const MethodInfo *method)
{
    g_originalResultStart(self, method);
    g_endedLevel = nullptr;
    g_overwriteChart.clear();
}

bool Hook(void *target, void *detour, void **original, bool &installed, const char *name, std::string &error)
{
    if (installed)
        return true;

    MH_STATUS status = MH_CreateHook(target, detour, original);
    if (status == MH_OK)
        status = MH_EnableHook(target);
    if (status != MH_OK)
    {
        error = std::string("Failed to hook ") + name + ": " + MH_StatusToString(status);
        return false;
    }

    installed = true;
    return true;
}

// ================================================================================================
// Setup
// ================================================================================================

std::mutex g_setupLock;
bool g_ready = false;
bool g_gameUpdateHooked = false, g_normalUpdateHooked = false, g_normalHooked = false, g_challengeHooked = false;
bool g_bestUpdateHooked = false, g_resultStartHooked = false;

/// Resolves everything and installs the hooks, once. It runs on an export's thread, attached to the
/// runtime while it resolves since looking a class up can initialise it.
bool EnsureReady(std::string &error)
{
    std::lock_guard<std::mutex> lock(g_setupLock);
    if (g_ready)
        return true;

    MEMORY memory;
    if (!IL2CPP::Initialize(memory))
    {
        error = "Failed to reach the game's IL2CPP runtime.";
        return false;
    }

    Il2CppThread *thread = API::il2cpp_thread_attach(domain);
    const bool resolved = Resolve(error);
    if (thread)
        API::il2cpp_thread_detach(thread);
    if (!resolved)
        return false;

    const MH_STATUS status = MH_Initialize();
    if (status != MH_OK && status != MH_ERROR_ALREADY_INITIALIZED)
    {
        error = std::string("Failed to initialize MinHook: ") + MH_StatusToString(status);
        return false;
    }

    if (!Hook(g.gameUpdate, reinterpret_cast<void *>(&Detour_GameUpdate),
              reinterpret_cast<void **>(&g_originalGameUpdate), g_gameUpdateHooked, "GameManager.Update", error) ||
        !Hook(g.normalUpdate, reinterpret_cast<void *>(&Detour_NormalUpdate),
              reinterpret_cast<void **>(&g_originalNormalUpdate), g_normalUpdateHooked, "NormalModeInLevelController.Update", error) ||
        !Hook(g.normalGetJudge, reinterpret_cast<void *>(&Detour_NormalGetJudge),
              reinterpret_cast<void **>(&g_originalNormalGetJudge), g_normalHooked, "NormalModeInLevelController.GetJudge", error) ||
        !Hook(g.challengeGetJudge, reinterpret_cast<void *>(&Detour_ChallengeGetJudge),
              reinterpret_cast<void **>(&g_originalChallengeGetJudge), g_challengeHooked, "ChallengeInLevelController.GetJudge", error) ||
        !Hook(g.bestUpdate, reinterpret_cast<void *>(&Detour_BestScoreUpdate),
              reinterpret_cast<void **>(&g_originalBestUpdate), g_bestUpdateHooked, "BestScore.Update", error) ||
        !Hook(g.resultStart, reinterpret_cast<void *>(&Detour_ResultStart),
              reinterpret_cast<void **>(&g_originalResultStart), g_resultStartHooked, "LevelOverControl.Start", error))
        return false;

    g_ready = true;
    gcm::Log() << "[+] Ready.";
    return true;
}

/// The shape of every export: make sure the hooks are in, then answer with what body says.
template <class Body>
DWORD Answer(LPVOID call, Body body)
{
    return gcm::Serve<CheatArgs>(call, [&](const CheatArgs &args) -> std::string
    {
        std::string error;
        if (!EnsureReady(error))
            return error;
        return body(args);
    });
}
} // namespace

// ================================================================================================
// Exports (called by the trainer on remote threads; see NativePayload.h)
// ================================================================================================

extern "C" __declspec(dllexport) DWORD WINAPI GodMode(LPVOID call)
{
    return Answer(call, [](const CheatArgs &a) -> std::string
                  {
                      g_god = a.enable != 0;
                      gcm::Log() << "[+] God Mode " << (a.enable ? "on" : "off");
                      return gcm::kOk; });
}

extern "C" __declspec(dllexport) DWORD WINAPI SetResult(LPVOID call)
{
    return Answer(call, [](const CheatArgs &a)
                  {
                      const int bad = a.bad, miss = a.miss;
                      const bool overwrite = a.overwrite != 0;
                      const uint64_t origin = gcm::CallOrigin();
                      return gcm::RunCheat([bad, miss, overwrite, origin] { return StartResult(bad, miss, overwrite, origin); }); });
}
