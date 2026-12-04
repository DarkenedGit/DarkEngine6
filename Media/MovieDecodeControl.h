#pragma once

#include "Media/MovieSource.h"
#include "Media/MovieStatus.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>

namespace Dark
{

    struct MovieDecodeControlTestAccess;
    class MovieFrameQueue;

    // Commands from the present side to the decode worker, and what the worker reports back:
    // the open handshake, seek results, and play failures.
    // A generation names one open; 0 is none. A seek serial names one seek. A result for an
    // older generation or serial is dropped here, so the present side never sees it.
    // The lock is a leaf. After a change the decode worker may wait on, the frame queue is woken
    // with this lock released.
    class MovieDecodeControl
    {
        friend struct MovieDecodeControlTestAccess;

    public:
        static constexpr size_t   kCommandCap = 8;
        static constexpr uint32_t kSurfaces   = 3;

        enum class CommandKind : uint8_t
        {
            Open = 0,
            Seek,
            Shutdown,
        };

        struct Command
        {
            CommandKind  kind       = CommandKind::Open;
            uint64_t     generation = 0;
            uint64_t     epoch      = 0;
            uint64_t     seekSerial = 0;
            double       seconds    = 0.0;
            std::wstring absolutePath;
            int32_t      adapterLow  = 0;
            int32_t      adapterHigh = 0;
            void*        device      = nullptr;
        };

        enum class EventKind : uint8_t
        {
            SeekDone = 0,
            SeekFailed,
            PlayFailed,
        };

        struct Event
        {
            EventKind kind   = EventKind::PlayFailed;
            uint64_t  serial = 0;
            double    pts    = 0.0;
        };

        struct OpenResult
        {
            MovieStatus     status   = MovieStatus::Ok;
            uint32_t        videos   = 0;
            double          audioSec = 0.0;
            MovieSourceInfo info{};
            void*           nv12[kSurfaces]{};
            void*           fence = nullptr;
        };

        enum class OpenWait : uint8_t
        {
            Posted = 0,
            Shutdown,
            TimedOut,
        };

        explicit MovieDecodeControl(MovieFrameQueue& wake);
        MovieDecodeControl(const MovieDecodeControl&)            = delete;
        MovieDecodeControl& operator=(const MovieDecodeControl&) = delete;
        MovieDecodeControl(MovieDecodeControl&&)                 = delete;
        MovieDecodeControl& operator=(MovieDecodeControl&&)      = delete;

        // Present side.
        // Makes generation live and queues the open. Queued seeks are dropped.
        void startOpen(Command cmd);
        // The seek serial becomes cmd.seekSerial. A queued seek is replaced.
        void startSeek(Command cmd);
        // TimedOut also retires the generation, so a late result is dropped.
        OpenWait waitOpen(uint64_t generation, std::chrono::steady_clock::duration timeout, OpenResult& out);
        // The present side could not adopt the open. The reader closes and the generation retires.
        void dropReader();
        // Close: no live generation, a Shutdown command, and the worker exits.
        void requestShutdown();
        // After the worker has joined.
        void resetAfterJoin();
        std::deque<Event> takeEvents();

        // Decode worker.
        // Blocks for the next command. False on Shutdown or when shutting down with nothing queued.
        bool next(Command& out);
        // Posts the open result if generation is still live.
        bool publishOpen(uint64_t generation, OpenResult result);
        // Waits until the present side has taken the open result, or the open was abandoned.
        void waitOpenAck(uint64_t generation);
        // True if the open should not continue; clears a pending dropReader.
        bool takeAbandon(uint64_t generation);
        void clearDropReader();
        void postSeekResult(uint64_t generation, uint64_t serial, double pts, bool failed);
        void postPlayFailed();

        // Readable without the lock. Set under it.
        bool live(uint64_t generation) const;
        bool seekLive(uint64_t generation, uint64_t serial) const;
        bool stopped(uint64_t generation) const; // shutdown, dropReader, or not the live generation
        bool commandsPending() const;
        uint64_t seekSerial() const;
        bool shuttingDown() const;

    private:
        void push(Command cmd); // Caller holds m_mutex.
        void syncFlags();       // Caller holds m_mutex.

        MovieFrameQueue& m_wake;

        mutable std::mutex      m_mutex;
        std::condition_variable m_cv;
        std::deque<Command>     m_commands;
        std::deque<Event>       m_events;
        bool                    m_openPosted     = false;
        uint64_t                m_openGeneration = 0;
        OpenResult              m_open{};

        std::atomic<bool>     m_shutdown{false};
        std::atomic<bool>     m_dropReader{false};
        std::atomic<uint64_t> m_liveGeneration{0};
        std::atomic<uint64_t> m_seekSerial{0};
        std::atomic<size_t>   m_commandCount{0};
    };

} // namespace Dark
