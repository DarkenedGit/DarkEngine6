#pragma once

#include "Media/MovieDecodeControl.h"
#include "Media/MovieFrameQueue.h"

#include <cstdint>
#include <memory>
#include <thread>

namespace Dark
{

    struct MovieDecodePcmTestAccess;

    class MovieSource;

    // The decode thread. It owns the MovieSource; IMFSourceReader calls stay on this thread.
    // It takes commands from MovieDecodeControl and fills MovieFrameQueue. It never touches the
    // renderer and calls the audio system only with no lock held.
    class MovieDecodeWorker
    {
        friend struct MovieDecodePcmTestAccess;

    public:
        MovieDecodeWorker(MovieFrameQueue& queue, MovieDecodeControl& control);
        ~MovieDecodeWorker();

        MovieDecodeWorker(const MovieDecodeWorker&)            = delete;
        MovieDecodeWorker& operator=(const MovieDecodeWorker&) = delete;
        MovieDecodeWorker(MovieDecodeWorker&&)                 = delete;
        MovieDecodeWorker& operator=(MovieDecodeWorker&&)      = delete;

        // Present side. Starts the thread if it is not running.
        void start();
        // Present side, after MovieDecodeControl::requestShutdown. Waits out a read in progress.
        void join();
        bool running() const;
        // True only while this thread submits PCM. Written before the thread starts and after it joins.
        bool submitsPcm() const;

    private:
        enum class Pump : uint8_t
        {
            Continue = 0,
            Command,
            Stop,
            Fail,
            Idle,
        };

        void workerMain();
        void runOpen(const MovieDecodeControl::Command& cmd);
        void runSeek(const MovieDecodeControl::Command& cmd);
        void decodeLoop(uint64_t generation, uint64_t epoch);
        Pump pumpOne(uint64_t generation, uint64_t epoch, bool& preferVideo, uint32_t& videos, double& audioSec, bool reportFailure);
        bool publishOpen(uint64_t generation, MovieStatus status, uint32_t videos, double audioSec);
        void drainAudio();
        void closeSource();

        MovieFrameQueue&             m_queue;
        MovieDecodeControl&          m_control;
        std::unique_ptr<MovieSource> m_source;
        std::thread                  m_thread;
        bool                         m_submitsPcm = false;
    };

} // namespace Dark
