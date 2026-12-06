#include "Media/MovieDecodeWorker.h"

#include "Audio/AudioSystem.h"
#include "Core/Log.h"
#include "Media/MovieSource.h"

#ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#    define NOMINMAX
#endif
#include <Windows.h>
#include <objbase.h>

#include <chrono>
#include <utility>

namespace Dark
{

    namespace
    {

        using State       = MovieFrameQueue::State;
        using AudioPacket = MovieFrameQueue::AudioPacket;
        using Command     = MovieDecodeControl::Command;
        using CommandKind = MovieDecodeControl::CommandKind;

        constexpr uint32_t kVideoSlots           = MovieFrameQueue::kVideoSlots;
        constexpr size_t   kAudioCap             = MovieFrameQueue::kAudioCap;
        constexpr bool     kDecodeSubmitsPcm     = true;
        // Shorter than one 20 ms packet. Wakes a full XAudio ring without a voice callback.
        constexpr int      kAudioCapWaitMs       = 10;
        constexpr int      kSeekDiscardFrames    = 120;
        constexpr double   kSeekDiscardSeconds   = 2.0;
        constexpr double   kPrerollBudgetSeconds = 0.4;
        constexpr double   kAudioPrerollSeconds  = 0.080;
        constexpr uint32_t kVideoPreroll         = 3;

        using SetThreadDescriptionFn = HRESULT(WINAPI*)(HANDLE, PCWSTR);

        void nameDecodeThread()
        {
            const HMODULE kernel = GetModuleHandleW(L"kernel32.dll");
            if (!kernel)
                return;
            auto setDesc = reinterpret_cast<SetThreadDescriptionFn>(reinterpret_cast<void (*)()>(GetProcAddress(kernel, "SetThreadDescription")));
            if (setDesc)
                setDesc(GetCurrentThread(), L"MovieDecode");
        }

        bool streamsDone(const State& q)
        {
            const bool audioFinished = !q.hasAudio || q.audioEos || q.streamDropped;
            return q.videoEos && audioFinished;
        }

        bool audioReadable(const State& q)
        {
            return q.hasAudio && !q.audioEos && !q.streamDropped && q.audio.size() < kAudioCap;
        }

        // A voice that will not take PCM for this epoch: its packets are dropped so decode does not wait on them.
        void dropAbandoned(State& q)
        {
            if (!q.streamDropped)
                return;
            for (auto it = q.audio.begin(); it != q.audio.end();)
            {
                if (it->epoch == q.epoch)
                    it = q.audio.erase(it);
                else
                    ++it;
            }
        }

        bool pushAudio(State& q, MovieAudioView& audio, uint64_t epoch, bool end)
        {
            const size_t count  = audio.packets.size();
            size_t       last   = count;
            bool         pushed = false;
            while (last > 0 && audio.packets[last - 1].empty())
                --last;
            for (size_t i = 0; i < last; ++i)
            {
                if (audio.packets[i].empty())
                    continue;
                AudioPacket packet;
                packet.pcm   = std::move(audio.packets[i]);
                packet.epoch = epoch;
                packet.end   = end && (i + 1 == last);
                q.audio.push_back(std::move(packet));
                pushed = true;
            }
            return pushed;
        }

    } // namespace

    MovieDecodeWorker::MovieDecodeWorker(MovieFrameQueue& queue, MovieDecodeControl& control) : m_queue(queue), m_control(control)
    {
    }

    MovieDecodeWorker::~MovieDecodeWorker()
    {
        if (m_thread.joinable())
        {
            m_control.requestShutdown();
            join();
        }
    }

    void MovieDecodeWorker::start()
    {
        if (m_thread.joinable())
            return;
        m_submitsPcm = kDecodeSubmitsPcm;
        m_thread     = std::thread([this] { workerMain(); });
    }

    void MovieDecodeWorker::join()
    {
        if (m_thread.joinable())
            m_thread.join();
        m_submitsPcm = false;
    }

    bool MovieDecodeWorker::running() const
    {
        return m_thread.joinable();
    }

    bool MovieDecodeWorker::submitsPcm() const
    {
        return m_submitsPcm;
    }

    void MovieDecodeWorker::closeSource()
    {
        if (m_source)
            m_source->close();
    }

    bool MovieDecodeWorker::publishOpen(uint64_t generation, MovieStatus status, uint32_t videos, double audioSec)
    {
        MovieDecodeControl::OpenResult result;
        result.status   = status;
        result.videos   = videos;
        result.audioSec = audioSec;
        if (status == MovieStatus::Ok && m_source)
        {
            result.info = m_source->info();
            for (uint32_t i = 0; i < kVideoSlots; ++i)
                result.nv12[i] = m_source->nv12(i);
            result.fence = m_source->decodeFence();
        }
        return m_control.publishOpen(generation, std::move(result));
    }

    void MovieDecodeWorker::drainAudio()
    {
        if (!m_submitsPcm)
            return;

        for (int n = 0; n < 8; ++n)
        {
            AudioPacket         packet;
            Audio::AudioSystem* audio  = nullptr;
            uint32_t            stream = 0;
            const bool          took   = m_queue.with([&](State& q) {
                q.dropStaleAudio();
                if (q.audio.empty() || q.stream == 0 || q.sink == nullptr)
                    return false;
                audio  = q.sink;
                stream = q.stream;
                packet = std::move(q.audio.front());
                q.audio.pop_front();
                return true;
            });
            if (!took)
                return;

            if (packet.pcm.size() < 2)
                continue;

            const uint32_t frames = static_cast<uint32_t>(packet.pcm.size() / 2u);
            const bool     ok     = audio->submitStreamPcm(stream, packet.pcm.data(), frames);
            if (!ok)
            {
                m_queue.with([&](State& q) {
                    // Seek may have retired this epoch while SubmitSourceBuffer ran.
                    if (packet.epoch == q.epoch)
                        q.audio.push_front(std::move(packet));
                });
                return;
            }
            m_queue.with([&](State& q) {
                if (packet.end && packet.epoch == q.epoch)
                    q.eosSubmitted = true;
            });
        }
    }

    MovieDecodeWorker::Pump MovieDecodeWorker::pumpOne(uint64_t generation, uint64_t epoch, bool& preferVideo, uint32_t& videos, double& audioSec,
                                                       bool reportFailure)
    {
        drainAudio();

        const auto interrupted = [&] { return m_control.stopped(generation) || m_control.commandsPending(); };
        const auto ready       = [&](const State& q) {
            if (interrupted())
                return true;
            if ((!q.videoEos && q.findFreeSlot() >= 0) || audioReadable(q))
                return true;
            // Source EOS with a packet still queued is not Idle. The tail still has to submit.
            if (!streamsDone(q))
                return false;
            return !q.audioQueued();
        };

        enum class Wait : uint8_t
        {
            None = 0,
            Timed,
            Voice,
            Plain,
        };
        const Wait wait = m_queue.with([&](State& q) {
            dropAbandoned(q);
            if (ready(q))
                return Wait::None;
            // Cap: a video slot is held and the CPU queue cannot grow. Tail: the ring is full after source EOS.
            // A voice that is not open yet waits for openVoice instead of polling.
            const bool waitingVoice = streamsDone(q) && q.audioQueued() && q.stream == 0;
            const bool capWait      = m_submitsPcm && q.audio.size() >= kAudioCap && !waitingVoice;
            const bool tailWait     = m_submitsPcm && q.stream != 0 && streamsDone(q) && q.audioQueued();
            if (capWait || tailWait)
                return Wait::Timed;
            return waitingVoice ? Wait::Voice : Wait::Plain;
        });
        if (wait == Wait::Timed)
            m_queue.waitFor(kAudioCapWaitMs, ready);
        else if (wait == Wait::Voice)
            m_queue.wait([&](const State& q) { return ready(q) || q.stream != 0 || q.streamDropped; });
        else if (wait == Wait::Plain)
            m_queue.wait(ready);

        if (m_control.stopped(generation))
            return Pump::Stop;
        if (m_control.commandsPending())
            return Pump::Command;

        bool       readVideo = true;
        uint32_t   surface   = 0;
        bool       doRead    = false;
        const Pump decided   = m_queue.with([&](State& q) {
            dropAbandoned(q);
            const bool canVideo = !q.videoEos && q.findFreeSlot() >= 0;
            const bool canAudio = audioReadable(q);
            if (streamsDone(q) && !q.audioQueued())
                return Pump::Idle;
            // Still blocked. The next pump drains again.
            if (!canVideo && !canAudio)
                return Pump::Continue;
            if (canVideo && canAudio)
                readVideo = preferVideo;
            else
                readVideo = canVideo;
            if (readVideo)
            {
                const int slot = q.findFreeSlot();
                if (slot < 0)
                    return Pump::Continue;
                surface = static_cast<uint32_t>(slot);
            }
            if (canVideo && canAudio)
                preferVideo = !preferVideo;
            doRead = true;
            return Pump::Continue;
        });
        if (!doRead)
            return decided;

        if (!m_source)
            return Pump::Fail;
        MovieRead read;
        m_source->read(readVideo, surface, read);
        const bool sourceAudio = m_source->info().hasAudio;
        if (!sourceAudio)
            m_queue.with([](State& q) { q.hasAudio = false; });
        if (m_control.stopped(generation))
            return Pump::Stop;

        bool       pushedAudio = false;
        bool       failed      = false;
        const Pump applied     = m_queue.with([&](State& q) {
            if (q.epoch != epoch)
                return Pump::Command;
            if (read.kind != MovieReadKind::None)
                q.decodeMsAvg = read.decodeMs;
            if (read.kind == MovieReadKind::Error)
            {
                failed = true;
                return Pump::Fail;
            }
            if (read.kind == MovieReadKind::Video && read.end)
                q.videoEos = true;
            if (read.kind == MovieReadKind::Audio && read.end)
            {
                q.audioEos = true;
                if (!read.hasSample)
                    q.eosSubmitted = true;
            }
            if (!read.hasSample)
                return Pump::Continue;
            if (read.kind == MovieReadKind::Video)
            {
                if (surface >= kVideoSlots || q.slot[surface].state != MovieFrameQueue::SlotState::Free)
                    return Pump::Continue;
                MovieFrameQueue::VideoSlot& slot = q.slot[surface];
                slot.state                       = MovieFrameQueue::SlotState::Queued;
                slot.epoch                       = epoch;
                slot.pts                         = read.video.pts;
                slot.surface                     = surface;
                slot.decodeFence                 = read.video.fenceValue;
                slot.hardware                    = read.video.hardware;
                slot.bgra                        = std::move(read.video.bgra);
                slot.waitingConvert              = false;
                ++q.framesDecoded;
                ++videos;
            }
            else if (read.kind == MovieReadKind::Audio)
            {
                pushedAudio = pushAudio(q, read.audio, epoch, read.end);
                if (read.audio.duration > 0.0)
                    audioSec += read.audio.duration;
            }
            return Pump::Continue;
        });
        if (failed && reportFailure)
            m_control.postPlayFailed();
        if (applied != Pump::Continue)
            return applied;
        if (pushedAudio)
            drainAudio();
        return Pump::Continue;
    }

    void MovieDecodeWorker::decodeLoop(uint64_t generation, uint64_t epoch)
    {
        // IMFSourceReader calls stay on this thread.
        bool     prefer   = true;
        uint32_t videos   = 0;
        double   audioSec = 0.0;
        while (true)
        {
            const Pump pump = pumpOne(generation, epoch, prefer, videos, audioSec, true);
            if (pump == Pump::Continue)
                continue;
            if (pump == Pump::Idle)
                return;
            if (pump == Pump::Fail || pump == Pump::Stop)
            {
                closeSource();
                m_control.clearDropReader();
            }
            return;
        }
    }

    void MovieDecodeWorker::runOpen(const Command& cmd)
    {
        if (!m_control.live(cmd.generation))
            return;
        if (!m_source)
            m_source = std::make_unique<MovieSource>();
        const auto         started = std::chrono::steady_clock::now();
        MovieSourceRequest request;
        request.absolutePath = cmd.absolutePath;
        request.adapterLow   = cmd.adapterLow;
        request.adapterHigh  = cmd.adapterHigh;
        request.device       = cmd.device;
        MovieSourceInfo   info;
        const MovieStatus opened = m_source->open(request, info);
        if (opened != MovieStatus::Ok)
        {
            m_source->close();
            publishOpen(cmd.generation, opened, 0, 0.0);
            return;
        }
        if (!m_control.live(cmd.generation))
        {
            m_source->close();
            return;
        }
        m_queue.with([&](State& q) {
            q.hasAudio = info.hasAudio;
            q.videoEos = false;
            q.audioEos = false;
        });

        uint32_t videos   = 0;
        double   audioSec = 0.0;
        bool     prefer   = true;
        while (true)
        {
            if (!m_control.live(cmd.generation))
            {
                m_source->close();
                return;
            }
            const bool done = m_queue.with([&](const State& q) {
                const bool audioDone = !q.hasAudio || q.audioEos || audioSec >= kAudioPrerollSeconds;
                const bool budget = videos >= 1 && (std::chrono::steady_clock::now() - started) >= std::chrono::duration<double>(kPrerollBudgetSeconds);
                const bool ended  = q.videoEos && (!q.hasAudio || q.audioEos);
                return (videos >= kVideoPreroll && audioDone) || budget || ended;
            });
            if (done)
                break;
            const Pump pump = pumpOne(cmd.generation, cmd.epoch, prefer, videos, audioSec, false);
            if (pump == Pump::Fail)
            {
                m_source->close();
                publishOpen(cmd.generation, MovieStatus::DecodeError, videos, audioSec);
                return;
            }
            if (pump == Pump::Stop)
            {
                m_source->close();
                return;
            }
            if (pump == Pump::Idle)
                break;
            if (pump == Pump::Command)
            {
                if (!m_control.live(cmd.generation))
                {
                    m_source->close();
                    return;
                }
                break;
            }
        }
        if (videos == 0)
        {
            m_source->close();
            publishOpen(cmd.generation, MovieStatus::DecodeError, 0, 0.0);
            return;
        }
        if (!publishOpen(cmd.generation, MovieStatus::Ok, videos, audioSec))
        {
            m_source->close();
            return;
        }
        m_control.waitOpenAck(cmd.generation);
        if (m_control.takeAbandon(cmd.generation))
        {
            closeSource();
            return;
        }
        decodeLoop(cmd.generation, cmd.epoch);
    }

    void MovieDecodeWorker::runSeek(const Command& cmd)
    {
        if (!m_control.seekLive(cmd.generation, cmd.seekSerial))
            return;
        if (!m_source || m_source->info().width == 0)
        {
            m_control.postSeekResult(cmd.generation, cmd.seekSerial, cmd.seconds, true);
            return;
        }
        const MovieStatus status = m_source->setPosition(cmd.seconds);
        if (status != MovieStatus::Ok)
        {
            m_control.postSeekResult(cmd.generation, cmd.seekSerial, cmd.seconds, true);
            return;
        }
        m_queue.with([](State& q) {
            q.videoEos     = false;
            q.audioEos     = false;
            q.eosSubmitted = false;
        });

        int    discarded = 0;
        double firstPts  = -1.0;
        bool   shortStop = false;
        bool   kept      = false;
        double keptPts   = cmd.seconds;
        bool   prefer    = true;

        while (!shortStop)
        {
            bool     readVideo = true;
            uint32_t surface   = 0;
            if (!m_control.seekLive(cmd.generation, cmd.seekSerial) || m_control.commandsPending())
                return;
            const bool canRead = m_queue.with([&](const State& q) {
                const bool canVideo = !q.videoEos && q.findFreeSlot() >= 0;
                const bool canAudio = q.hasAudio && !q.audioEos && q.audio.size() < kAudioCap;
                if (!canVideo && !canAudio)
                    return false;
                readVideo = canVideo && (prefer || !canAudio);
                if (readVideo)
                {
                    const int slot = q.findFreeSlot();
                    if (slot < 0)
                        return false;
                    surface = static_cast<uint32_t>(slot);
                }
                prefer = !prefer;
                return true;
            });
            if (!canRead)
                break;

            MovieRead read;
            m_source->read(readVideo, surface, read);
            if (read.kind == MovieReadKind::Error)
            {
                m_control.postPlayFailed();
                m_source->close();
                return;
            }
            if (!m_control.seekLive(cmd.generation, cmd.seekSerial))
                return;
            const bool sourceAudio = m_source->info().hasAudio;
            m_queue.with([&](State& q) {
                if (read.kind == MovieReadKind::Video && read.end)
                    q.videoEos = true;
                if (read.kind == MovieReadKind::Audio && read.end)
                    q.audioEos = true;
                if (!sourceAudio)
                    q.hasAudio = false;
            });
            if (read.kind == MovieReadKind::Audio)
            {
                const double endPts = read.audio.pts + read.audio.duration;
                bool         pushed = false;
                if (read.hasSample && endPts >= cmd.seconds - 0.0001)
                {
                    pushed = m_queue.with([&](State& q) { return q.epoch == cmd.epoch && pushAudio(q, read.audio, cmd.epoch, read.end); });
                }
                else if (read.end && !read.hasSample)
                {
                    m_queue.with([](State& q) { q.eosSubmitted = true; });
                }
                if (pushed)
                    drainAudio();
                continue;
            }
            if (read.kind != MovieReadKind::Video || !read.hasSample)
            {
                if (read.kind == MovieReadKind::Video && read.end)
                    break;
                continue;
            }

            if (firstPts < 0.0)
                firstPts = read.video.pts;
            const double span    = read.video.pts - firstPts;
            const bool   reached = (read.video.pts + read.video.duration) >= (cmd.seconds - 0.0001);
            if (!reached && discarded < kSeekDiscardFrames && span < kSeekDiscardSeconds)
            {
                ++discarded;
                continue;
            }
            if (!reached)
                shortStop = true;

            const double pts = read.video.pts;
            if (m_queue.fillVideo(surface, cmd.epoch, pts, read.video.fenceValue, read.video.hardware, std::move(read.video.bgra)))
            {
                kept    = true;
                keptPts = pts;
            }
            break;
        }

        if (shortStop)
            DE_LOG_WARN(LogCategory::Media, "Movie: seek stopped short of the target");

        bool     fillPrefer = true;
        uint32_t videos     = kept ? 1u : 0u;
        double   audioSec   = 0.0;
        while (videos < kVideoPreroll)
        {
            if (!m_control.seekLive(cmd.generation, cmd.seekSerial))
                return;
            if (m_control.commandsPending() || m_queue.with([](const State& q) { return q.videoEos; }))
                break;
            const bool audioDone = m_queue.with([&](const State& q) { return !q.hasAudio || q.audioEos || audioSec >= kAudioPrerollSeconds; });
            if (videos >= kVideoPreroll && audioDone)
                break;
            const Pump pump = pumpOne(cmd.generation, cmd.epoch, fillPrefer, videos, audioSec, true);
            if (pump == Pump::Fail)
            {
                closeSource();
                return;
            }
            if (pump == Pump::Idle)
                break;
            if (pump != Pump::Continue)
                return;
            if (videos >= kVideoPreroll && audioSec >= kAudioPrerollSeconds)
                break;
        }
        while (true)
        {
            if (m_control.shuttingDown() || m_control.seekSerial() != cmd.seekSerial || m_control.commandsPending())
                return;
            const bool needAudio = m_queue.with([&](const State& q) {
                return q.hasAudio && !q.audioEos && audioSec < kAudioPrerollSeconds && q.audio.size() < kAudioCap;
            });
            if (!needAudio)
                break;
            const Pump pump = pumpOne(cmd.generation, cmd.epoch, fillPrefer, videos, audioSec, true);
            if (pump == Pump::Idle)
                break;
            if (pump != Pump::Continue)
            {
                if (pump == Pump::Fail)
                    closeSource();
                return;
            }
        }

        m_control.postSeekResult(cmd.generation, cmd.seekSerial, kept ? keptPts : cmd.seconds, false);
        if (!m_control.stopped(cmd.generation) && m_control.seekLive(cmd.generation, cmd.seekSerial))
            decodeLoop(cmd.generation, cmd.epoch);
    }

    void MovieDecodeWorker::workerMain()
    {
        const HRESULT com      = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        const bool    uninit   = SUCCEEDED(com);
        const bool    comReady = uninit || com == RPC_E_CHANGED_MODE;
        if (com == RPC_E_CHANGED_MODE)
            DE_LOG_WARN(LogCategory::Media, "Movie: COM apartment already initialized");
        else if (!comReady)
            DE_LOG_ERROR(LogCategory::Media, "Movie: CoInitializeEx failed (HRESULT 0x{:08X})", static_cast<unsigned>(com));
        nameDecodeThread();

        bool mfReady = false;
        for (;;)
        {
            Command cmd;
            if (!m_control.next(cmd))
                break;

            if (!comReady)
            {
                if (cmd.kind == CommandKind::Open)
                    publishOpen(cmd.generation, MovieStatus::DecodeError, 0, 0.0);
                continue;
            }
            if (!mfReady)
            {
                if (MovieSource::startup() == MovieStatus::Ok)
                    mfReady = true;
                else if (cmd.kind == CommandKind::Open)
                {
                    publishOpen(cmd.generation, MovieStatus::DecodeError, 0, 0.0);
                    continue;
                }
                else
                    continue;
            }
            if (!m_source)
                m_source = std::make_unique<MovieSource>();
            if (cmd.kind == CommandKind::Open)
                runOpen(cmd);
            else if (cmd.kind == CommandKind::Seek)
                runSeek(cmd);
        }

        closeSource();
        m_source.reset();
        if (mfReady)
            MovieSource::shutdown();
        if (uninit)
            CoUninitialize();
    }

} // namespace Dark
