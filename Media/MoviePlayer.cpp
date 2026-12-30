#include "Media/MoviePlayer.h"

#include "Assets/AssetManager.h"
#include "Audio/AudioSystem.h"
#include "Core/Log.h"
#include "Media/MovieClock.h"
#include "Media/MoviePath.h"
#include "Media/MoviePresentMath.h"
#include "Media/MovieFrameTexture.h"
#include "Media/MoviePresentPipeline.h"
#include "Media/MovieSource.h"
#include "Render/Renderer.h"

#ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#    define NOMINMAX
#endif
#include <windows.h>

#include <chrono>
#include <deque>
#include <filesystem>
#include <utility>

namespace Dark
{

    namespace
    {

        using QueueState = MovieFrameQueue::State;

        constexpr uint32_t kVideoSlots          = MovieFrameQueue::kVideoSlots;
        constexpr double   kSeekDeadlineSeconds = 3.0;
        constexpr double   kOpenWaitSeconds     = 0.5;
        constexpr double   kStallSeconds        = 2.0;
        constexpr double   kFadeSeconds         = 0.25;
        constexpr double   kAudioPrerollSeconds = 0.080;
        constexpr uint32_t kVideoPreroll        = 3;
        constexpr double   kFeederSeconds       = 0.5;

    } // namespace

    double MoviePlayer::steadyNow()
    {
        return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }

    MoviePlayer::MoviePlayer() = default;

    MoviePlayer::~MoviePlayer()
    {
        close();
        m_present.reset();
    }

    void MoviePlayer::bind(void (*fill)(void* user, MovieHost& host), void* user)
    {
        m_fill = fill;
        m_user = user;
    }

    void MoviePlayer::pull()
    {
        Renderer*           renderer = nullptr;
        Audio::AudioSystem* audio    = nullptr;
        if (m_fill)
        {
            MovieHost host;
            m_fill(m_user, host);
            renderer = host.renderer;
            audio    = host.audio;
        }
        m_renderer = renderer;
        m_audio    = audio;
        // Decode reads the sink under the queue lock. Do not call the host while holding it.
        m_queue.setSink(audio);
    }

    float MoviePlayer::fadeOpacity() const
    {
        if (m_state != MoviePlayState::Ended)
            return 1.f;
        const double elapsed = steadyNow() - m_fadeStart;
        if (elapsed <= 0.0)
            return 1.f;
        if (elapsed >= kFadeSeconds)
            return 0.f;
        return static_cast<float>(1.0 - elapsed / kFadeSeconds);
    }

    bool MoviePlayer::blocksWorld() const
    {
        if (m_state == MoviePlayState::Playing || m_state == MoviePlayState::Paused || m_state == MoviePlayState::Seeking)
            return true;
        if (m_state == MoviePlayState::Ended)
            return fadeOpacity() > 0.f;
        return false;
    }

    bool MoviePlayer::takeBeganBlocking()
    {
        const bool blocking = blocksWorld();
        const bool began    = blocking && !m_wasBlocking;
        m_wasBlocking       = blocking;
        return began;
    }

    MoviePlayState MoviePlayer::state() const
    {
        return m_state;
    }

    bool MoviePlayer::hasAudio() const
    {
        // Decode clears this if the source loses its audio stream.
        return m_queue.with([](const QueueState& q) { return q.hasAudio; });
    }

    double MoviePlayer::duration() const
    {
        return m_duration;
    }

    uint32_t MoviePlayer::width() const
    {
        return m_width;
    }

    uint32_t MoviePlayer::height() const
    {
        return m_height;
    }

    MovieStats MoviePlayer::stats() const
    {
        MovieStats out;
        m_queue.with([&](const QueueState& q) {
            out.framesDecoded   = q.framesDecoded;
            out.decodeMsAvg     = q.decodeMsAvg;
            out.videoQueueDepth = q.videoDepth();
            out.audioQueueDepth = q.audioDepth();
        });
        std::lock_guard<std::mutex> lock(m_statsMutex);
        out.framesPresented    = m_presentStats.framesPresented;
        out.framesDropped      = m_presentStats.framesDropped;
        out.audioUnderruns     = m_presentStats.audioUnderruns;
        out.audioBuffersQueued = m_presentStats.audioBuffersQueued;
        out.clockSeconds       = m_presentStats.clockSeconds;
        out.lastPresentPts     = m_presentStats.lastPresentPts;
        return out;
    }

    void MoviePlayer::resetPresentStats()
    {
        std::lock_guard<std::mutex> lock(m_statsMutex);
        m_presentStats = {};
    }

    void MoviePlayer::setVolume(float volume)
    {
        if (volume < 0.f)
            volume = 0.f;
        if (volume > 1.f)
            volume = 1.f;
        m_volume = volume;
        pull();
        if (m_stream != 0 && m_audio)
            m_audio->setStreamVolume(m_stream, m_volume);
    }

    void MoviePlayer::setLoop(bool loop)
    {
        m_loop = loop;
    }

    void MoviePlayer::releaseNv12(Renderer* renderer, bool defer)
    {
        for (void*& held : m_nv12)
        {
            auto* resource = static_cast<ID3D12Resource*>(held);
            if (!resource)
                continue;
            if (defer && renderer)
                renderer->deferRelease(resource);
            resource->Release();
            held = nullptr;
        }
        if (m_decodeFence)
        {
            auto* fence = static_cast<ID3D12Fence*>(m_decodeFence);
            if (defer && renderer)
                renderer->deferRelease(fence);
            fence->Release();
            m_decodeFence = nullptr;
        }
    }

    bool MoviePlayer::adoptGpu(Renderer& renderer)
    {
        if (m_hardware)
        {
            if (!m_decodeFence)
                return false;
            for (void* resource : m_nv12)
            {
                if (!resource)
                    return false;
            }
        }

        const bool same = m_frames && m_frames->valid() && m_frames->width() == m_width && m_frames->height() == m_height && m_frames->isHardware() == m_hardware;
        if (!same)
        {
            m_frames.reset();
            m_frames = std::make_unique<MovieFrameTexture>();
            if (!m_frames->create(renderer, m_width, m_height, m_hardware))
            {
                m_frames.reset();
                return false;
            }
        }
        if (m_hardware)
        {
            for (uint32_t i = 0; i < kVideoSlots; ++i)
            {
                if (!m_frames->placeNv12(i, static_cast<ID3D12Resource*>(m_nv12[i])))
                    return false;
            }
        }
        if (!m_present)
            m_present = std::make_unique<MoviePresentPipeline>();
        if (!m_present->isValid() && !m_present->create(renderer.device()))
            return false;
        return m_present->isValid();
    }


    void MoviePlayer::enterFailed(const char* message)
    {
        if (m_state == MoviePlayState::Failed)
            return;
        const uint32_t      id    = m_stream;
        Audio::AudioSystem* audio = m_audio;
        m_stream                  = 0;
        m_audioMaster             = false;
        m_state                   = MoviePlayState::Failed;
        m_seekDeadline            = 0.0;
        m_queue.setStream(0, true);
        if (id != 0 && audio)
            audio->stopStream(id);
        if (message && message[0] != '\0')
            DE_LOG_ERROR(LogCategory::Media, "{}", message);
    }

    void MoviePlayer::openVoice()
    {
        Audio::AudioSystem* audio    = m_audio;
        m_stream                     = 0;
        m_audioMaster                = false;
        const bool hasAudio          = m_queue.with([](QueueState& q) {
            q.stream = 0;
            return q.hasAudio;
        });
        if (!hasAudio)
            return;
        if (!audio)
        {
            m_queue.setStream(0, true);
            if (!m_loggedWall)
            {
                DE_LOG_WARN(LogCategory::Media, "Movie: audio stream unavailable, using the wall clock");
                m_loggedWall = true;
            }
            return;
        }

        Audio::StreamDesc desc;
        desc.volume               = m_volume;
        desc.format.sampleRate    = m_sampleRate != 0 ? m_sampleRate : 48000u;
        desc.format.channels      = 2;
        desc.format.bitsPerSample = 16;
        const uint32_t id = audio->openStream(desc);
        if (id == 0)
        {
            m_queue.setStream(0, true);
            if (!m_loggedWall)
            {
                DE_LOG_WARN(LogCategory::Media, "Movie: audio stream unavailable, using the wall clock");
                m_loggedWall = true;
            }
            return;
        }
        audio->setStreamVolume(id, m_volume);
        const uint64_t base = audio->streamSamplesPlayed(id);
        m_stream            = id;
        m_segmentBase       = base;
        m_audioMaster       = true;
        // Decode may be waiting to submit preroll that arrived before the voice existed.
        m_queue.setStream(id, false);
    }

    void MoviePlayer::startPlayback()
    {
        m_havePresented = false;
        m_wallAnchor    = m_seekOrigin;
        m_wallAnchorAt  = steadyNow();
        m_pausedAccum   = 0.0;
        m_lastPicture   = m_wallAnchorAt;
        openVoice();
        m_state = MoviePlayState::Playing;
    }

    void MoviePlayer::finishSeek(double pts)
    {
        m_seekOrigin   = pts;
        m_wallAnchor   = pts;
        m_wallAnchorAt = steadyNow();
        m_pausedAccum  = 0.0;
        m_lastPicture  = m_wallAnchorAt;
        m_seekDeadline = 0.0;
        if (m_seekIntent == SeekIntent::Play)
        {
            openVoice();
            m_state = MoviePlayState::Playing;
        }
        else if (m_seekIntent == SeekIntent::Pause)
        {
            openVoice();
            if (m_stream != 0 && m_audio)
                m_audio->pauseStream(m_stream);
            m_pauseBegan = steadyNow();
            m_state      = MoviePlayState::Paused;
        }
        else
        {
            m_havePresented = false;
            m_state         = MoviePlayState::Ready;
        }
    }

    void MoviePlayer::beginSeek(double seconds, SeekIntent intent)
    {
        const uint32_t id = m_stream;
        m_stream          = 0;
        m_audioMaster     = false;
        m_seekIntent      = intent;
        ++m_seekSerial;
        const uint64_t epoch = ++m_epochSerial;
        m_feederArmed        = false;
        // New epoch first: decode refuses fills for the old one from here on.
        m_queue.beginEpoch(epoch);
        MovieDecodeControl::Command cmd;
        cmd.kind       = MovieDecodeControl::CommandKind::Seek;
        cmd.generation = m_liveGeneration;
        cmd.epoch      = epoch;
        cmd.seekSerial = m_seekSerial;
        cmd.seconds    = seconds;
        m_control.startSeek(std::move(cmd));
        m_state        = MoviePlayState::Seeking;
        m_seekDeadline = steadyNow() + kSeekDeadlineSeconds;
        if (id != 0 && m_audio)
            m_audio->stopStream(id);
    }

    void MoviePlayer::play()
    {
        pull();
        if (m_state == MoviePlayState::Ready)
            startPlayback();
        else if (m_state == MoviePlayState::Paused)
        {
            const double now = steadyNow();
            if (!m_audioMaster)
                m_pausedAccum += now - m_pauseBegan;
            if (m_stream != 0 && m_audio)
                m_audio->resumeStream(m_stream);
            m_lastPicture = now;
            m_state       = MoviePlayState::Playing;
        }
        else if (m_state == MoviePlayState::Ended)
            beginSeek(0.0, SeekIntent::Play);
        else if (m_state == MoviePlayState::Seeking)
            m_seekIntent = SeekIntent::Play;
    }

    void MoviePlayer::pause()
    {
        pull();
        if (m_state == MoviePlayState::Seeking)
        {
            m_seekIntent = SeekIntent::Pause;
            return;
        }
        if (m_state != MoviePlayState::Playing)
            return;
        m_pauseBegan = steadyNow();
        if (m_stream != 0 && m_audio)
            m_audio->pauseStream(m_stream);
        m_state = MoviePlayState::Paused;
    }

    void MoviePlayer::stop()
    {
        pull();
        if (m_state == MoviePlayState::Closed || m_state == MoviePlayState::Opening || m_state == MoviePlayState::Failed)
            return;
        beginSeek(0.0, SeekIntent::Ready);
    }

    void MoviePlayer::seek(double seconds)
    {
        pull();
        if (m_state == MoviePlayState::Closed || m_state == MoviePlayState::Opening || m_state == MoviePlayState::Failed)
            return;
        if (seconds < 0.0)
            seconds = 0.0;
        if (m_duration > 0.0 && seconds > m_duration)
            seconds = m_duration;

        SeekIntent intent = SeekIntent::Play;
        if (m_state == MoviePlayState::Seeking)
            intent = m_seekIntent;
        else if (m_state == MoviePlayState::Paused || m_state == MoviePlayState::Ended)
            intent = SeekIntent::Pause;
        else if (m_state == MoviePlayState::Ready)
            intent = SeekIntent::Ready;
        beginSeek(seconds, intent);
    }


    void MoviePlayer::consumeEvents()
    {
        using EventKind                                   = MovieDecodeControl::EventKind;
        const std::deque<MovieDecodeControl::Event> events = m_control.takeEvents();
        for (const MovieDecodeControl::Event& event : events)
        {
            if (event.kind == EventKind::SeekDone)
            {
                if (event.serial == m_seekSerial && m_state == MoviePlayState::Seeking)
                    finishSeek(event.pts);
            }
            else if (event.kind == EventKind::SeekFailed)
            {
                if (event.serial == m_seekSerial && m_state == MoviePlayState::Seeking)
                    enterFailed(nullptr);
            }
            else if (event.kind == EventKind::PlayFailed)
            {
                if (m_state != MoviePlayState::Closed && m_state != MoviePlayState::Opening)
                    enterFailed(nullptr);
            }
        }
    }

    void MoviePlayer::submitAudio()
    {
        if ((m_state != MoviePlayState::Playing && m_state != MoviePlayState::Paused) || m_stream == 0 || !m_audio)
            return;

        for (int n = 0; n < 8; ++n)
        {
            MovieFrameQueue::AudioPacket packet;
            const bool                   took = m_queue.with([&](QueueState& q) {
                q.dropStaleAudio();
                if (q.audio.empty())
                    return false;
                packet = std::move(q.audio.front());
                q.audio.pop_front();
                return true;
            });
            if (!took)
                break;
            m_queue.notify();
            if (packet.pcm.size() < 2)
                continue;
            const uint32_t frames = static_cast<uint32_t>(packet.pcm.size() / 2u);
            if (!m_audio->submitStreamPcm(m_stream, packet.pcm.data(), frames))
            {
                m_queue.with([&](QueueState& q) { q.audio.push_front(std::move(packet)); });
                m_queue.notify();
                return;
            }
            if (packet.end)
                m_queue.with([](QueueState& q) { q.eosSubmitted = true; });
            m_queue.notify();
        }
    }

    void MoviePlayer::noteUnderrun(double now)
    {
        if (m_state != MoviePlayState::Playing || !m_audioMaster || m_stream == 0 || !m_audio)
        {
            m_feederArmed = false;
            return;
        }
        const uint32_t queued       = m_audio->streamBuffersQueued(m_stream);
        bool           cpuQueued    = false;
        bool           eosSubmitted = false;
        m_queue.with([&](const QueueState& q) {
            eosSubmitted = q.eosSubmitted;
            cpuQueued    = q.audioQueuedPcm();
        });
        {
            std::lock_guard<std::mutex> lock(m_statsMutex);
            m_presentStats.audioBuffersQueued = queued;
        }
        if (eosSubmitted)
        {
            m_feederArmed = false;
            return;
        }
        if (queued != 0)
        {
            m_feederArmed = false;
            return;
        }
        if (!cpuQueued)
        {
            m_feederArmed     = false;
            uint32_t underruns = 0;
            {
                std::lock_guard<std::mutex> lock(m_statsMutex);
                underruns = ++m_presentStats.audioUnderruns;
            }
            if (underruns == 1 || (underruns % 64u) == 0)
                DE_LOG_WARN(LogCategory::Media, "Movie: audio underrun");
            return;
        }
        if (!m_feederArmed)
        {
            m_feederArmed = true;
            m_feederStart = now;
            return;
        }
        if ((now - m_feederStart) >= kFeederSeconds && !m_feederAsserted)
        {
            m_feederAsserted = true;
            DE_ASSERT(false);
        }
    }

    void MoviePlayer::reclaimSlots(Renderer& renderer)
    {
        ID3D12Fence* fence = renderer.texUpdateFence();
        if (!fence)
            return;
        const uint64_t done = fence->GetCompletedValue();
        if (done == UINT64_MAX)
        {
            enterFailed("Movie: device removed");
            return;
        }
        m_queue.reclaim(done);
    }

    void MoviePlayer::presentFrame(double targetPts)
    {
        if (!m_renderer || !m_frames || !m_frames->valid())
            return;

        MovieFrameQueue::Taken taken = m_queue.take(targetPts, m_frameDuration, m_havePresented);
        if (taken.dropped != 0)
        {
            std::lock_guard<std::mutex> lock(m_statsMutex);
            m_presentStats.framesDropped += taken.dropped;
        }
        if (taken.index < 0)
        {
            if (taken.ahead)
                m_lastPicture = steadyNow();
            return;
        }
        const int present = taken.index;

        if (taken.hardware)
        {
            const uint64_t completed = m_decodeFence ? static_cast<ID3D12Fence*>(m_decodeFence)->GetCompletedValue() : 0;
            if (completed == UINT64_MAX)
            {
                enterFailed("Movie: device removed");
                return;
            }
            if (completed < taken.decodeFence)
            {
                if (m_queue.requeue(present, taken.epoch))
                {
                    std::lock_guard<std::mutex> lock(m_statsMutex);
                    ++m_presentStats.framesDropped;
                }
                return;
            }
            const uint32_t surface   = taken.surface;
            const bool     converted = m_frames->convertNv12(m_frames->nv12PlaneCpu(surface, 0), m_frames->nv12PlaneCpu(surface, 1), m_colorMode, m_flip180 ? 1u : 0u, true);
            if (!converted)
            {
                m_queue.release(present, taken.epoch);
                enterFailed("Movie: NV12 convert failed");
                return;
            }
            const uint64_t signaled = m_renderer->texUpdateFenceValue();
            if (m_queue.markConverting(present, taken.epoch, signaled))
            {
                std::lock_guard<std::mutex> lock(m_statsMutex);
                ++m_presentStats.framesPresented;
                m_presentStats.lastPresentPts = taken.pts;
            }
            m_havePresented      = true;
            m_presentedSlot      = m_renderer->frameIndex();
            m_presentedSlotValid = m_presentedSlot < MovieFrameTexture::kSlotCount;
            m_lastPicture        = steadyNow();
            return;
        }

        const uint64_t bytes = static_cast<uint64_t>(m_width) * static_cast<uint64_t>(m_height) * 4u;
        if (taken.bgra.size() != bytes || bytes > 0xffffffffu || !m_frames->upload(taken.bgra.data(), static_cast<uint32_t>(bytes)))
        {
            m_queue.release(present, taken.epoch);
            enterFailed("Movie: BGRA upload failed");
            return;
        }
        m_queue.release(present, taken.epoch);
        {
            std::lock_guard<std::mutex> lock(m_statsMutex);
            ++m_presentStats.framesPresented;
            m_presentStats.lastPresentPts = taken.pts;
        }
        m_havePresented      = true;
        m_presentedSlot      = m_renderer->frameIndex();
        m_presentedSlotValid = m_presentedSlot < MovieFrameTexture::kSlotCount;
        m_lastPicture        = steadyNow();
    }

    void MoviePlayer::tick(float dt)
    {
        (void)dt;
        pull();
        consumeEvents();
        if (m_state == MoviePlayState::Failed || m_state == MoviePlayState::Closed || m_state == MoviePlayState::Opening)
            return;

        const double now = steadyNow();
        if (m_state == MoviePlayState::Seeking && m_seekDeadline > 0.0 && now >= m_seekDeadline)
        {
            enterFailed("Movie: seek timed out");
            return;
        }
        if (!m_renderer || !m_renderer->isValid())
        {
            if (m_state == MoviePlayState::Playing || m_state == MoviePlayState::Paused || m_state == MoviePlayState::Seeking)
                enterFailed("Movie: device lost");
            return;
        }

        reclaimSlots(*m_renderer);
        if (m_state == MoviePlayState::Failed)
            return;

        if (m_audioMaster && m_stream != 0 && m_audio && m_audio->streamActive(m_stream))
            m_lastAudio = movieAudioSeconds(m_audio->streamSamplesPlayed(m_stream), m_segmentBase, m_sampleRate, m_seekOrigin);

        if ((m_state == MoviePlayState::Playing || m_state == MoviePlayState::Paused) && m_audioMaster && m_stream != 0 && m_audio && !m_audio->streamActive(m_stream))
        {
            m_wallAnchor   = m_lastAudio;
            m_wallAnchorAt = now;
            m_pausedAccum  = 0.0;
            m_audioMaster  = false;
            m_stream       = 0;
            m_queue.setStream(0, true);
            if (m_state == MoviePlayState::Paused)
                m_pauseBegan = now;
            if (!m_loggedWall)
            {
                DE_LOG_WARN(LogCategory::Media, "Movie: audio stream unavailable, using the wall clock");
                m_loggedWall = true;
            }
        }

        if (!m_worker.submitsPcm())
            submitAudio();
        noteUnderrun(now);

        bool audioDrained = false;
        {
            bool audioEos     = false;
            bool eosSubmitted = false;
            bool audioQueued  = false;
            m_queue.with([&](const QueueState& q) {
                audioEos     = q.audioEos;
                eosSubmitted = q.eosSubmitted;
                audioQueued  = q.audioQueued();
            });
            uint32_t buffers = 0;
            if (m_stream != 0 && m_audio)
                buffers = m_audio->streamBuffersQueued(m_stream);
            audioDrained = movieAudioDrained(audioEos, audioQueued, eosSubmitted, buffers);
            // The voice stays open, so SamplesPlayed stops. Anchor once, then follow the wall clock.
            if (audioDrained && m_audioMaster && m_stream != 0 && m_audio && m_audio->streamActive(m_stream)
                && (m_state == MoviePlayState::Playing || m_state == MoviePlayState::Paused))
            {
                m_wallAnchor   = m_lastAudio;
                m_wallAnchorAt = now;
                m_pausedAccum  = 0.0;
                m_audioMaster  = false;
                if (m_state == MoviePlayState::Paused)
                    m_pauseBegan = now;
            }
        }

        const bool useSamples = m_audioMaster && m_stream != 0 && m_audio && !audioDrained;
        double     audioSec   = m_lastAudio;
        if (useSamples)
            audioSec = movieAudioSeconds(m_audio->streamSamplesPlayed(m_stream), m_segmentBase, m_sampleRate, m_seekOrigin);
        double wallSec = m_wallAnchor + (now - m_wallAnchorAt) - m_pausedAccum;
        if (m_state == MoviePlayState::Paused)
            wallSec -= now - m_pauseBegan;

        MovieClockInput clockIn;
        clockIn.audioMaster   = useSamples;
        clockIn.audioDrained  = audioDrained;
        clockIn.audioSeconds  = audioSec;
        clockIn.wallSeconds   = wallSec;
        clockIn.frameDuration = m_frameDuration > 0.0 ? m_frameDuration : (1.0 / 30.0);
        const double target   = evaluateMovieClock(clockIn).targetPts;
        const double clockSec = useSamples ? audioSec : wallSec;

        if (m_state == MoviePlayState::Playing)
            presentFrame(target);

        bool videoEos = false;
        if (m_state == MoviePlayState::Playing)
        {
            bool audioEos     = false;
            bool eosSubmitted = false;
            bool pendingVideo = false;
            bool audioQueued  = false;
            bool hasAudio     = false;
            m_queue.with([&](const QueueState& q) {
                videoEos     = q.videoEos;
                audioEos     = q.audioEos;
                eosSubmitted = q.eosSubmitted;
                pendingVideo = q.queuedVideo();
                audioQueued  = q.audioQueued();
                hasAudio     = q.hasAudio;
            });
            uint32_t buffers = 0;
            if (m_stream != 0 && m_audio)
                buffers = m_audio->streamBuffersQueued(m_stream);
            const bool drained = !hasAudio || !m_audioMaster || movieAudioDrained(audioEos, audioQueued, eosSubmitted, buffers);
            if (videoEos && !pendingVideo && drained)
            {
                if (m_loop)
                    beginSeek(0.0, SeekIntent::Play);
                else
                {
                    m_fadeStart = steadyNow();
                    m_state     = MoviePlayState::Ended;
                }
            }
        }

        if (m_state == MoviePlayState::Playing && !videoEos && (steadyNow() - m_lastPicture) >= kStallSeconds)
        {
            enterFailed("Movie: no frame for 2s");
            return;
        }

        std::lock_guard<std::mutex> lock(m_statsMutex);
        m_presentStats.clockSeconds = clockSec;
    }

    void MoviePlayer::draw(Renderer& renderer, float opacityScale)
    {
        const bool show = m_havePresented && (m_state == MoviePlayState::Playing || m_state == MoviePlayState::Paused || m_state == MoviePlayState::Seeking
            || (m_state == MoviePlayState::Ended && fadeOpacity() > 0.f));
        if (!show || !m_present || !m_present->isValid() || !m_frames || !m_frames->valid())
            return;
        if (opacityScale < 0.f)
            opacityScale = 0.f;
        if (opacityScale > 1.f)
            opacityScale = 1.f;
        const float opacity = (m_state == MoviePlayState::Ended ? fadeOpacity() : 1.f) * opacityScale;
        if (opacity <= 0.f)
            return;

        MoviePresentMath::MovieLetterbox box{};
        if (!MoviePresentMath::letterbox(renderer.width(), renderer.height(), m_width, m_height, box))
            return;
        if (!m_presentedSlotValid || m_presentedSlot >= MovieFrameTexture::kSlotCount)
            return;
        if (m_frames->state(m_presentedSlot) != D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE)
            return;
        const D3D12_GPU_DESCRIPTOR_HANDLE srv = m_frames->srvGpu(m_presentedSlot);
        if (srv.ptr == 0)
            return;

        renderer.bindColorTargetOnly();
        const float rect[4] = { box.x0, box.y0, box.x1, box.y1 };
        m_present->draw(renderer.commandList(), renderer.descriptorRing(), srv, rect, opacity);
    }


    MovieStatus MoviePlayer::open(const char* virtualPath)
    {
        pull();
        if (m_state != MoviePlayState::Closed)
        {
            DE_LOG_WARN(LogCategory::Media, "Movie: open busy");
            return MovieStatus::Busy;
        }
        if (!m_renderer || !m_renderer->isValid() || !m_renderer->device())
        {
            DE_LOG_ERROR(LogCategory::Media, "Movie: device lost");
            return MovieStatus::DeviceLost;
        }
        AssetManager* assets = nullptr;
        {
            MovieHost host;
            if (m_fill)
                m_fill(m_user, host);
            assets = host.assets;
        }
        if (!assets)
        {
            DE_LOG_ERROR(LogCategory::Media, "Movie: device lost");
            return MovieStatus::DeviceLost;
        }

        const MovieStatus pathStatus = moviePathStatus(*assets, virtualPath);
        if (pathStatus != MovieStatus::Ok)
            return pathStatus;

        const std::filesystem::path resolved = assets->resolve(virtualPath ? virtualPath : "");
        if (resolved.empty())
        {
            DE_LOG_ERROR(LogCategory::Media, "Movie: empty path");
            return MovieStatus::DecodeError;
        }

        const LUID                  luid = m_renderer->adapterLuid();
        MovieDecodeControl::Command cmd;
        cmd.kind         = MovieDecodeControl::CommandKind::Open;
        cmd.absolutePath = resolved.wstring();
        cmd.adapterLow   = static_cast<int32_t>(luid.LowPart);
        cmd.adapterHigh  = static_cast<int32_t>(luid.HighPart);
        cmd.device       = m_renderer->device();

        m_worker.start();
        uint64_t generation = ++m_generationSerial;
        if (generation == 0)
            generation = ++m_generationSerial;
        m_liveGeneration     = generation;
        const uint64_t epoch = ++m_epochSerial;
        cmd.generation       = generation;
        cmd.epoch            = epoch;
        m_seekOrigin         = 0.0;
        m_queue.beginEpoch(epoch);
        m_queue.with([](QueueState& q) {
            q.framesDecoded = 0;
            q.decodeMsAvg   = 0.0f;
        });
        resetPresentStats();
        m_state = MoviePlayState::Opening;
        m_control.startOpen(std::move(cmd));

        // 500 ms bounds the worker status. Texture create runs after the wait.
        MovieDecodeControl::OpenResult result;
        const MovieDecodeControl::OpenWait wait = m_control.waitOpen(
            generation, std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(kOpenWaitSeconds)), result);
        if (wait == MovieDecodeControl::OpenWait::Shutdown)
        {
            m_state = MoviePlayState::Closed;
            return MovieStatus::DecodeError;
        }
        if (wait == MovieDecodeControl::OpenWait::TimedOut)
        {
            m_liveGeneration = 0;
            m_queue.with([](QueueState& q) { q.clearQueued(); });
            m_queue.notify();
            m_state = MoviePlayState::Closed;
            DE_LOG_ERROR(LogCategory::Media, "Movie: open timed out");
            return MovieStatus::DecodeError;
        }

        const MovieStatus     status   = result.status;
        const MovieSourceInfo info     = result.info;
        const uint32_t        videos   = result.videos;
        const double          audioSec = result.audioSec;
        if (status == MovieStatus::Ok)
        {
            // The worker keeps the reader open past the ack, and only this thread can make it
            // abandon the open, so these are still alive here.
            for (uint32_t i = 0; i < kVideoSlots; ++i)
            {
                auto* resource = static_cast<ID3D12Resource*>(result.nv12[i]);
                if (resource)
                    resource->AddRef();
                m_nv12[i] = resource;
            }
            auto* fence = static_cast<ID3D12Fence*>(result.fence);
            if (fence)
                fence->AddRef();
            m_decodeFence = fence;
            m_hardware           = info.hardware;
            // runOpen already published hasAudio. After the ack, only the decode thread changes it.
            m_flip180            = info.flip180;
            m_width              = info.width;
            m_height             = info.height;
            m_colorMode          = info.colorMode;
            m_sampleRate         = info.sampleRate != 0 ? info.sampleRate : 48000u;
            m_duration           = info.durationSec;
            m_frameDuration      = info.frameDuration > 0.0 ? info.frameDuration : (1.0 / 30.0);
            m_loggedWall         = false;
            m_havePresented      = false;
            m_presentedSlotValid = false;
            m_seekOrigin         = 0.0;
        }

        if (status != MovieStatus::Ok)
        {
            m_state = MoviePlayState::Closed;
            return status;
        }

        Renderer* renderer = m_renderer;
        if (!renderer || !adoptGpu(*renderer))
        {
            DE_LOG_ERROR(LogCategory::Media, "Movie: device lost");
            m_frames.reset();
            releaseNv12(nullptr, false);
            m_liveGeneration = 0;
            m_control.dropReader();
            m_state = MoviePlayState::Closed;
            m_queue.with([](QueueState& q) {
                q.framesDecoded = 0;
                q.decodeMsAvg   = 0.0f;
            });
            resetPresentStats();
            return MovieStatus::DeviceLost;
        }

        m_state = MoviePlayState::Ready;
        const char* pathText = virtualPath ? virtualPath : "";
        const char* hwText   = info.hardware ? "hardware" : "software";
        const char* matrix   = info.bt709 ? "bt709" : "bt601";
        const char* range    = info.fullRange ? "full" : "limited";
        if (info.hasAudio)
        {
            DE_LOG_INFO(LogCategory::Media, "Movie: '{}' {} {} {} {} {}x{} {}/{} fps {} Hz {} ch {:.3f}s", pathText, info.codec, hwText, matrix, range, info.width, info.height,
                info.fpsNum, info.fpsDen, info.sampleRate, info.audioChannels, info.durationSec);
        }
        else
        {
            DE_LOG_INFO(LogCategory::Media, "Movie: '{}' {} {} {} {} {}x{} {}/{} fps silent {:.3f}s", pathText, info.codec, hwText, matrix, range, info.width, info.height, info.fpsNum,
                info.fpsDen, info.durationSec);
        }
        const bool shortPreroll = videos < kVideoPreroll || (info.hasAudio && audioSec < kAudioPrerollSeconds);
        if (shortPreroll)
            DE_LOG_WARN(LogCategory::Media, "Movie: short preroll, {} video frames, {:.0f} ms audio", videos, audioSec * 1000.0);
        return MovieStatus::Ok;
    }

    void MoviePlayer::close()
    {
        pull();
        if (!m_worker.running() && m_state == MoviePlayState::Closed && !m_nv12[0] && !m_decodeFence && !m_frames)
            return;

        if (m_worker.running())
        {
            m_control.requestShutdown();
            m_worker.join();
            m_control.resetAfterJoin();
        }
        m_liveGeneration = 0;

        const uint32_t id = m_stream;
        m_stream          = 0;
        m_audioMaster     = false;
        if (id != 0 && m_audio)
            m_audio->stopStream(id);

        Renderer* renderer = m_renderer;
        releaseNv12(renderer, true);
        m_frames.reset();

        m_queue.reset();
        resetPresentStats();
        m_state              = MoviePlayState::Closed;
        m_havePresented      = false;
        m_presentedSlotValid = false;
        m_hardware           = false;
        m_width              = 0;
        m_height             = 0;
        m_duration           = 0.0;
        m_seekDeadline       = 0.0;
    }

} // namespace Dark
