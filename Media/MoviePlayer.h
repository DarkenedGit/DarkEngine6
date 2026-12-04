#pragma once

#include "Media/MovieDecodeControl.h"
#include "Media/MovieDecodeWorker.h"
#include "Media/MovieFrameQueue.h"
#include "Media/MovieStatus.h"

#include <cstdint>
#include <memory>
#include <mutex>

namespace Dark
{

    class Renderer;
    class AssetManager;
    class MovieFrameTexture;
    class MoviePresentPipeline;

    namespace Audio
    {
        class AudioSystem;
    }

    // Filled by the host on each call. Pointers are not owned.
    struct MovieHost
    {
        Renderer*           renderer = nullptr;
        Audio::AudioSystem* audio    = nullptr;
        AssetManager*       assets   = nullptr;

        MovieHost()                            = default;
        MovieHost(const MovieHost&)            = delete;
        MovieHost& operator=(const MovieHost&) = delete;
        MovieHost(MovieHost&&)                 = delete;
        MovieHost& operator=(MovieHost&&)      = delete;
    };

    struct MovieStats
    {
        uint64_t framesDecoded      = 0;
        uint64_t framesPresented    = 0;
        uint64_t framesDropped      = 0;
        uint32_t audioUnderruns     = 0;
        uint32_t videoQueueDepth    = 0;
        uint32_t audioQueueDepth    = 0;
        uint32_t audioBuffersQueued = 0;
        double   clockSeconds       = 0.0;
        double   lastPresentPts     = 0.0;
        float    decodeMsAvg        = 0.0f;
    };

    // One movie, present side. MovieDecodeWorker owns IMFSourceReader on its thread and fills
    // MovieFrameQueue; MovieDecodeControl carries commands and results between the two.
    // Every public call is main thread. Does not own the host.
    class MoviePlayer
    {
    public:
        MoviePlayer();
        ~MoviePlayer();

        MoviePlayer(const MoviePlayer&)            = delete;
        MoviePlayer& operator=(const MoviePlayer&) = delete;
        MoviePlayer(MoviePlayer&&)                 = delete;
        MoviePlayer& operator=(MoviePlayer&&)      = delete;

        void bind(void (*fill)(void* user, MovieHost& host), void* user);

        MovieStatus open(const char* virtualPath);
        void        close();

        void play();
        void pause();
        void stop();
        void seek(double seconds);
        void setLoop(bool loop);
        void setVolume(float volume);

        // dt is ignored. The clock is the stream voice until that voice drains, then steady_clock.
        void tick(float dt);

        // Caller has already tonemapped. This pass does not. opacity scales the picture (1 = full).
        void draw(Renderer& renderer, float opacity = 1.f);

        bool           blocksWorld() const;
        // True once when blocksWorld() becomes true since the previous call.
        // Sandbox samples this after tick and again after runtime commands.
        bool           takeBeganBlocking();
        MoviePlayState state() const;
        MovieStats     stats() const;
        bool           hasAudio() const;
        double         duration() const;
        uint32_t       width() const;
        uint32_t       height() const;

    private:
        enum class SeekIntent : uint8_t
        {
            Play = 0,
            Pause,
            Ready,
        };

        // Present-side counters. Written by the main thread, read by stats().
        struct PresentStats
        {
            uint64_t framesPresented    = 0;
            uint64_t framesDropped      = 0;
            uint32_t audioUnderruns     = 0;
            uint32_t audioBuffersQueued = 0;
            double   clockSeconds       = 0.0;
            double   lastPresentPts     = 0.0;
        };

        void pull();
        void consumeEvents();
        void beginSeek(double seconds, SeekIntent intent);
        void finishSeek(double pts);
        void startPlayback();
        void openVoice();
        void enterFailed(const char* message);
        void presentFrame(double targetPts);
        void reclaimSlots(Renderer& renderer);
        void submitAudio();
        void releaseNv12(Renderer* renderer, bool defer);
        bool adoptGpu(Renderer& renderer);
        float fadeOpacity() const;
        void noteUnderrun(double now);
        void resetPresentStats();

        static double steadyNow();

        void (*m_fill)(void* user, MovieHost& host) = nullptr;
        void*  m_user                                = nullptr;
        Renderer*           m_renderer              = nullptr;
        Audio::AudioSystem* m_audio                 = nullptr;

        MoviePlayState m_state      = MoviePlayState::Closed;
        SeekIntent     m_seekIntent = SeekIntent::Play;
        bool           m_loop       = false;
        float          m_volume     = 1.f;

        bool     m_wasBlocking        = false;
        bool     m_havePresented      = false;
        bool     m_presentedSlotValid = false;
        uint32_t m_presentedSlot      = 0;
        bool     m_hardware      = false;
        bool     m_flip180       = false;
        bool     m_audioMaster   = false;
        bool     m_loggedWall    = false;
        bool     m_feederArmed   = false;
        bool     m_feederAsserted = false;
        uint32_t m_width         = 0;
        uint32_t m_height        = 0;
        uint32_t m_colorMode     = 1;
        uint32_t m_sampleRate    = 48000;
        uint32_t m_stream        = 0; // Main copy. The queue holds the one decode submits to.
        double   m_duration      = 0.0;
        double   m_frameDuration = 1.0 / 30.0;
        double   m_seekOrigin    = 0.0;
        uint64_t m_segmentBase   = 0;
        double   m_wallAnchor    = 0.0;
        double   m_wallAnchorAt  = 0.0;
        double   m_pausedAccum   = 0.0;
        double   m_pauseBegan    = 0.0;
        double   m_lastAudio     = 0.0;
        double   m_lastPicture   = 0.0;
        double   m_fadeStart     = 0.0;
        double   m_seekDeadline  = 0.0;
        double   m_feederStart   = 0.0;

        std::unique_ptr<MovieFrameTexture>   m_frames;
        std::unique_ptr<MoviePresentPipeline> m_present;

        void* m_nv12[3]{};
        void* m_decodeFence = nullptr;

        uint64_t m_generationSerial = 0;
        uint64_t m_liveGeneration   = 0; // Main copy of the generation this player opened.
        uint64_t m_epochSerial      = 0;
        uint64_t m_seekSerial       = 0;

        // Declared in this order: the worker refers to both and is destroyed first.
        MovieFrameQueue    m_queue;
        MovieDecodeControl m_control{ m_queue };
        MovieDecodeWorker  m_worker{ m_queue, m_control };

        // Leaf lock for m_presentStats. Never held with the queue or control lock.
        mutable std::mutex m_statsMutex;
        PresentStats       m_presentStats{};
    };

} // namespace Dark
