// NativePayload.h
// The part of a C++ payload that is the same in every game: its IL2CPP.cpp, UE.cpp or Native.cpp
// includes this, and holds only the cheats. GodotBridge.cpp includes it too, to answer for a script.
// What travels where is PayloadChannel.h.
//
//   gcm::Serve<Args>(call, body)   the shape of every export: body gets the arguments, and what it
//                                  returns is the answer - "" or "OK", "OK:<data>", or the reason.
//
//   gcm::RunCheat(cheat)           from an export: runs cheat on the game's main thread; see
//                                  CheatQueue for the one rule it follows.
//   gcm::ReadFromGame(snap, read)  the same for a call that answers with data.
//   gcm::RunQueued()               from a hook on a method the game runs on its main thread every
//                                  frame, for the whole session: runs what the two above queued.
//
//   gcm::Log() << ...              a line for the trainer's console; gcm::Log(text) as well.
//   gcm::ReportFrameFailure(why)   a held cheat's per-frame upkeep failed.
//
// A held cheat is an export that records what was asked and answers; the frame applies it. A one-off
// action goes through RunCheat. A payload whose actions belong to something narrower than the
// session - a level, a board - keeps a CheatQueue of its own, drained by that thing's update and
// dropped when it goes.
#pragma once

#include <Windows.h>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <deque>
#include <exception>
#include <functional>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <type_traits>
#include <vector>

#include "PayloadChannel.h"

namespace gcm
{
/// Success. Anything else that does not start with "OK:" is a refusal, shown to the user.
inline constexpr const char *kOk = "OK";

/// A read the game cannot serve yet. A translations.json key.
inline constexpr const char *kGameNotResponding = "The game is not responding. Switch back to the game and try again.";

/// The longest a game that is running frames takes to pick a cheat up: several frames, even at a
/// low frame rate. A cheat still waiting after that is in a game that has stopped running them.
inline constexpr std::chrono::milliseconds kPickUpTime{300};

inline bool IsRefusal(const std::string &answer)
{
    return !answer.empty() && answer != kOk && answer.rfind("OK:", 0) != 0;
}

// ------------------------------------------------------------------------------------------------
// Talking to the trainer
// ------------------------------------------------------------------------------------------------

inline PayloadChannel::EventWriter &Events()
{
    static PayloadChannel::EventWriter writer;
    return writer;
}

inline void Log(const std::string &line)
{
    Events().write(PayloadChannel::Log, 0, line);
}

/// A line built with <<, sent as the statement ends: gcm::Log() << "[+] Stars set to " << value;
class LogLine
{
public:
    LogLine() = default;
    LogLine(const LogLine &) = delete;
    ~LogLine() { Log(text.str()); }

    template <class T>
    LogLine &operator<<(const T &value)
    {
        text << value;
        return *this;
    }

private:
    std::ostringstream text;
};

inline LogLine Log()
{
    return {};
}

/// Tells the trainer that what the call made with origin asked for failed after its answer.
inline void ReportFailure(uint64_t origin, const std::string &reason)
{
    Log("[!] " + reason);
    Events().write(PayloadChannel::Failure, origin, reason);
}

/// A held cheat's upkeep that fails has no call to answer, so the trainer is told through a failure
/// of no call - once for each different failure, not every frame it happens again.
inline void ReportFrameFailure(const std::string &reason)
{
    static std::mutex mutex;
    static std::vector<std::string> reported;
    {
        std::lock_guard<std::mutex> lock(mutex);
        for (const std::string &seen : reported)
            if (seen == reason)
                return;
        reported.push_back(reason);
    }
    ReportFailure(0, reason);
}

/// The origin of the call this thread is serving; 0 on any other thread.
inline thread_local uint64_t t_callOrigin = 0;

inline uint64_t CallOrigin()
{
    return t_callOrigin;
}

/// The shape of every export: body(args) - or body() when there are none - returns the answer.
/// Args is the struct trainer.h passes, copied in byte for byte; a thrown std::exception is a
/// refusal with its message.
///
///     extern "C" __declspec(dllexport) DWORD WINAPI SetHealth(LPVOID call)
///     {
///         return gcm::Serve<CheatArgs>(call, [](const CheatArgs &a) { ... return gcm::kOk; });
///     }
template <class Args = void, class Body>
DWORD Serve(LPVOID raw, Body &&body)
{
    auto *call = static_cast<PayloadChannel::Call *>(raw);
    if (!call)
        return 1;

    t_callOrigin = call->origin;
    std::string answer;
    try
    {
        if constexpr (std::is_void_v<Args>)
        {
            answer = body();
        }
        else
        {
            static_assert(std::is_trivially_copyable_v<Args>, "the arguments are copied in byte for byte");
            Args args{};
            std::memcpy(&args, reinterpret_cast<const char *>(call) + sizeof(PayloadChannel::Call), sizeof(Args));
            answer = body(args);
        }
    }
    catch (const std::exception &e)
    {
        answer = e.what();
    }
    t_callOrigin = 0;

    if (answer.empty())
        answer = kOk;
    if (IsRefusal(answer))
        Log("[!] " + answer);
    PayloadChannel::SetReply(*call, answer.c_str(), answer.size());
    return 0;
}

// ------------------------------------------------------------------------------------------------
// Running cheats on the game's main thread
// ------------------------------------------------------------------------------------------------

/// What a ReadFromGame() read gave the last time it ran.
class Snapshot
{
public:
    void Set(const std::string &answer)
    {
        std::lock_guard<std::mutex> lock(mutex);
        value = answer;
    }

    std::string Get()
    {
        std::lock_guard<std::mutex> lock(mutex);
        return value;
    }

private:
    std::mutex mutex;
    std::string value; // "OK:<data>", or empty before the first read
};

/// Cheats waiting for the thread that drains the queue - the game's main thread - and the exports
/// waiting on them.
///
/// The one rule: while the game runs frames, an export waits for its cheat and answers how it went.
/// A game that pauses while out of focus - which it is whenever the trainer is clicked - runs
/// nothing until it resumes, so a cheat not picked up within kPickUpTime is answered OK at once and
/// runs when the game resumes. If it refuses then, the trainer is told through a failure naming the
/// call, and shows it as it would have on the click.
class CheatQueue
{
public:
    /// From an export.
    std::string Run(std::function<std::string()> cheat)
    {
        auto request = std::make_shared<Request>(std::move(cheat), CallOrigin(), true);
        std::string outcome;
        if (!Submit(request, outcome))
        {
            Log("The game is not running frames; the cheat runs once it resumes.");
            return kOk;
        }
        return outcome.empty() ? kOk : outcome;
    }

    /// From an export: answers with what read returns ("OK:<data>" or a refusal). A game that is
    /// not running frames cannot be read now, so the answer is what the same read gave the last time
    /// it ran. The read still runs once the game resumes, so a read that has never run is there
    /// after switching to the game and back.
    std::string Read(Snapshot &snapshot, std::function<std::string()> reader)
    {
        auto request = std::make_shared<Request>(
            [&snapshot, reader = std::move(reader)]
            {
                std::string answer = reader();
                if (!IsRefusal(answer))
                    snapshot.Set(answer);
                return answer;
            },
            CallOrigin(), false); // nothing to take back if a late read fails
        std::string outcome;
        if (Submit(request, outcome) && IsRefusal(outcome))
            return outcome;

        const std::string last = snapshot.Get();
        return last.empty() ? kGameNotResponding : last;
    }

    /// From the thread the queue belongs to: runs everything queued so far.
    void RunQueued()
    {
        for (;;)
        {
            std::shared_ptr<Request> request;
            bool answered = false;
            {
                std::lock_guard<std::mutex> lock(mutex);
                if (queue.empty())
                    return;
                request = queue.front();
                queue.pop_front();
                answered = request->state == State::Answered;
                if (!answered)
                    request->state = State::Running;
            }
            changed.notify_all();

            std::string outcome;
            try
            {
                outcome = request->cheat();
            }
            catch (const std::exception &e)
            {
                outcome = e.what();
            }

            if (answered)
            {
                if (IsRefusal(outcome))
                    FinishLate(*request, outcome);
                continue;
            }

            {
                std::lock_guard<std::mutex> lock(mutex);
                request->outcome = std::move(outcome);
                request->state = State::Done;
            }
            changed.notify_all();
        }
    }

    /// Gives up everything queued, with reason as its refusal: answered now to an export still
    /// waiting, as a failure to one already answered. For a queue whose thread is going away - the
    /// level or board it belongs to has ended.
    void DropQueued(const std::string &reason)
    {
        std::deque<std::shared_ptr<Request>> dropped;
        {
            std::lock_guard<std::mutex> lock(mutex);
            dropped.swap(queue);
            for (auto &request : dropped)
            {
                if (request->state == State::Queued)
                {
                    request->outcome = reason;
                    request->state = State::Done;
                }
            }
        }
        changed.notify_all();

        for (auto &request : dropped)
            if (request->state == State::Answered)
                FinishLate(*request, reason);
    }

private:
    enum class State
    {
        Queued,
        Running,
        Done,
        Answered, // answered OK without waiting, so whatever happens to it is reported
    };

    struct Request
    {
        Request(std::function<std::string()> cheat, uint64_t origin, bool reportLate)
            : cheat(std::move(cheat)), origin(origin), reportLate(reportLate)
        {
        }

        std::function<std::string()> cheat;
        uint64_t origin;
        bool reportLate;
        State state = State::Queued;
        std::string outcome;
    };

    std::mutex mutex;
    std::condition_variable changed;
    std::deque<std::shared_ptr<Request>> queue;

    /// True once the cheat has run, with what it returned in outcome. False when the game did not
    /// pick it up within kPickUpTime: it stays queued, answered for.
    bool Submit(const std::shared_ptr<Request> &request, std::string &outcome)
    {
        std::unique_lock<std::mutex> lock(mutex);
        queue.push_back(request);
        if (!changed.wait_for(lock, kPickUpTime, [&] { return request->state != State::Queued; }))
        {
            request->state = State::Answered;
            return false;
        }
        changed.wait(lock, [&] { return request->state == State::Done; });
        outcome = request->outcome;
        return true;
    }

    static void FinishLate(const Request &request, const std::string &outcome)
    {
        if (request.reportLate)
            ReportFailure(request.origin, outcome);
        else
            Log("[!] Refused once the game resumed: " + outcome);
    }
};

/// The queue drained every frame by the payload's frame hook (RunQueued).
inline CheatQueue &MainThread()
{
    static CheatQueue queue;
    return queue;
}

inline std::string RunCheat(std::function<std::string()> cheat)
{
    return MainThread().Run(std::move(cheat));
}

inline std::string ReadFromGame(Snapshot &snapshot, std::function<std::string()> reader)
{
    return MainThread().Read(snapshot, std::move(reader));
}

inline void RunQueued()
{
    MainThread().RunQueued();
}
} // namespace gcm
