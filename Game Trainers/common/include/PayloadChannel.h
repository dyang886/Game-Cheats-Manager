// PayloadChannel.h
// How a trainer and its payload in the game talk, defined once for both sides: TrainerBase.h on the
// trainer's, MonoBridge.cpp and NativePayload.h on the payload's.
//
// A call. The trainer runs one of the payload's exports on a thread it starts in the game, and the
// thread's parameter is a block it allocated there for this call alone. The block opens with a Call:
// the trainer writes the call's origin in, the export writes its answer into reply before it
// returns, and the trainer reads the answer once the thread has returned. Whatever the export takes
// as arguments follows the Call in the same block.
//
// An answer is "OK", "OK:<data>" when there is something to show - a reading, a list - or the reason
// the call was refused, which reaches the user as it is.
//
// Events. Everything else the payload has to say, whenever it says it and from whatever thread, goes
// into a ring of events in shared memory, which the trainer reads every tenth of a second:
//
//   Log       a line for the trainer's console.
//   Failure   something went wrong after the answer was given: a cheat the game ran later, once it
//             resumed, refused; or the per-frame upkeep of a held cheat failed. origin is the origin
//             of the call it belongs to, or 0 when it belongs to no single call.
//
// The trainer creates the ring before it loads a payload, named after the game's process id, and a
// payload opens it the first time it writes. A ring that is full drops the event.
#pragma once

#include <Windows.h>
#include <cstdint>
#include <cstring>
#include <string>

namespace PayloadChannel
{
// ------------------------------------------------------------------------------------------------
// Calls
// ------------------------------------------------------------------------------------------------

constexpr size_t kReplyCapacity = 64 * 1024;

/// The opening of every call's block.
struct Call
{
    uint64_t origin;            // what the trainer made the call for; a later Failure names it
    char reply[kReplyCapacity]; // the answer, NUL-terminated
};

/// Writes an answer into call. One too long for it is replaced by the reason it does not fit, since a
/// cut answer - half a list - would pass for a whole one.
inline void SetReply(Call &call, const char *answer, size_t length)
{
    if (length >= kReplyCapacity)
    {
        const std::string reason = "The answer is " + std::to_string(length) + " bytes, more than the " +
                                   std::to_string(kReplyCapacity - 1) + " a call can carry.";
        strncpy_s(call.reply, reason.c_str(), _TRUNCATE);
        return;
    }
    std::memcpy(call.reply, answer, length);
    call.reply[length] = '\0';
}

// ------------------------------------------------------------------------------------------------
// Events
// ------------------------------------------------------------------------------------------------

enum EventKind : uint32_t
{
    Padding = 0, // fills the end of the ring where the next record would not fit
    Log = 1,
    Failure = 2,
};

constexpr uint32_t kRingSize = 1u << 20; // bytes of records; a power of two, so it divides 2^32
constexpr uint32_t kHeaderSize = 64;
constexpr uint32_t kRecordAlign = 16;

/// The start of the shared memory. head and tail count bytes ever written and ever read, so the
/// ring holds head - tail bytes; a record never wraps, and starts where its count modulo kRingSize
/// says. Only the payload moves head, only the trainer moves tail.
struct RingHeader
{
    volatile LONG head;
    volatile LONG tail;
};

/// Each record: this, then length bytes of UTF-8 text, then padding to kRecordAlign.
struct RecordHeader
{
    uint32_t kind;
    uint32_t length;
    uint64_t origin;
};

static_assert(sizeof(RecordHeader) == kRecordAlign, "a padding record must fit any gap");

inline uint32_t RecordSize(uint32_t length)
{
    return (sizeof(RecordHeader) + length + kRecordAlign - 1) & ~(kRecordAlign - 1);
}

inline std::string RingName(DWORD gameProcessId)
{
    return "GCMPayloadEvents_" + std::to_string(gameProcessId);
}

/// The payload's side: appends events. Safe from any thread; one per payload module.
class EventWriter
{
public:
    void write(EventKind kind, uint64_t origin, const std::string &text)
    {
        // A quarter of the ring at most, so one runaway line cannot crowd out a failure.
        const uint32_t length = static_cast<uint32_t>(text.size() < kRingSize / 4 ? text.size() : kRingSize / 4);
        const uint32_t size = RecordSize(length);

        AcquireSRWLockExclusive(&lock);
        if (view || open())
        {
            auto *ring = static_cast<RingHeader *>(view);
            char *data = static_cast<char *>(view) + kHeaderSize;

            uint32_t head = static_cast<uint32_t>(ring->head);
            const uint32_t tail = static_cast<uint32_t>(ReadAcquire(&ring->tail));
            uint32_t position = head % kRingSize;
            const uint32_t gap = position + size > kRingSize ? kRingSize - position : 0;

            if ((head - tail) + gap + size <= kRingSize)
            {
                if (gap)
                {
                    const RecordHeader padding{Padding, gap - static_cast<uint32_t>(sizeof(RecordHeader)), 0};
                    std::memcpy(data + position, &padding, sizeof(padding));
                    head += gap;
                    position = 0;
                }
                const RecordHeader record{kind, length, origin};
                std::memcpy(data + position, &record, sizeof(record));
                std::memcpy(data + position + sizeof(record), text.data(), length);
                WriteRelease(&ring->head, static_cast<LONG>(head + size));
            }
        }
        ReleaseSRWLockExclusive(&lock);
    }

private:
    SRWLOCK lock = SRWLOCK_INIT;
    HANDLE mapping = nullptr;
    void *view = nullptr;

    /// Tried again on the next write when the trainer has not created the ring yet.
    bool open()
    {
        mapping = OpenFileMappingA(FILE_MAP_ALL_ACCESS, FALSE, RingName(GetCurrentProcessId()).c_str());
        view = mapping ? MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, 0) : nullptr;
        if (!view && mapping)
        {
            CloseHandle(mapping);
            mapping = nullptr;
        }
        return view != nullptr;
    }
};

/// The trainer's side: creates the ring and takes the events out.
class EventReader
{
public:
    ~EventReader() { close(); }

    /// Creates the ring for the game, or opens the one a payload from an earlier run of the trainer
    /// still holds, skipping what that run left unread. False, with the error in GetLastError().
    bool open(DWORD gameProcessId)
    {
        close();
        mapping = CreateFileMappingA(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, kHeaderSize + kRingSize,
                                     RingName(gameProcessId).c_str());
        view = mapping ? MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, 0) : nullptr;
        if (!view)
        {
            const DWORD error = GetLastError();
            close();
            SetLastError(error);
            return false;
        }
        auto *ring = static_cast<RingHeader *>(view);
        WriteRelease(&ring->tail, ReadAcquire(&ring->head));
        return true;
    }

    void close()
    {
        if (view)
            UnmapViewOfFile(view);
        if (mapping)
            CloseHandle(mapping);
        view = nullptr;
        mapping = nullptr;
    }

    bool isOpen() const { return view != nullptr; }

    /// Hands each event written since the last call to deliver(kind, origin, text), oldest first.
    template <class Deliver>
    void read(Deliver &&deliver)
    {
        if (!view)
            return;

        auto *ring = static_cast<RingHeader *>(view);
        const char *data = static_cast<const char *>(view) + kHeaderSize;
        const uint32_t head = static_cast<uint32_t>(ReadAcquire(&ring->head));
        uint32_t tail = static_cast<uint32_t>(ring->tail);

        while (tail != head)
        {
            const uint32_t position = tail % kRingSize;
            RecordHeader record;
            std::memcpy(&record, data + position, sizeof(record));
            const uint32_t size = RecordSize(record.length);

            // Nothing a working writer leaves; skip to the end rather than read garbage.
            if (record.length > kRingSize || position + size > kRingSize || size > head - tail)
            {
                tail = head;
                break;
            }
            if (record.kind != Padding)
                deliver(static_cast<EventKind>(record.kind), record.origin,
                        std::string(data + position + sizeof(record), record.length));
            tail += size;
        }
        WriteRelease(&ring->tail, static_cast<LONG>(tail));
    }

private:
    HANDLE mapping = nullptr;
    void *view = nullptr;
};
} // namespace PayloadChannel
