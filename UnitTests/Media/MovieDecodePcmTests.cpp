#include <gtest/gtest.h>

#include "Audio/AudioSystem.h"
#include "Media/MovieDecodeControl.h"
#include "Media/MovieDecodeWorker.h"
#include "Media/MovieFrameQueue.h"

#include <chrono>
#include <cstdint>
#include <vector>

using namespace Dark;

namespace
{

    std::vector<int16_t> silence(uint32_t frames)
    {
        return std::vector<int16_t>(static_cast<size_t>(frames) * 2u, 0);
    }

    Audio::StreamDesc stereo48()
    {
        Audio::StreamDesc desc;
        desc.format.sampleRate    = 48000;
        desc.format.channels      = 2;
        desc.format.bitsPerSample = 16;
        return desc;
    }

} // namespace

namespace
{

    // The three decode-side parts MoviePlayer owns, without a renderer.
    struct DecodeRig
    {
        MovieFrameQueue    queue;
        MovieDecodeControl control{ queue };
        MovieDecodeWorker  worker{ queue, control };
    };

} // namespace

struct Dark::MovieDecodePcmTestAccess
{
    static void arm(DecodeRig& rig, Audio::AudioSystem* audio, uint32_t stream)
    {
        rig.worker.m_submitsPcm = true;
        MovieDecodeControl::Command open;
        open.generation = 1;
        open.epoch      = 1;
        rig.control.startOpen(std::move(open));
        // Taken here so the pump sees no pending command.
        MovieDecodeControl::Command taken;
        rig.control.next(taken);
        rig.queue.setSink(audio);
        rig.queue.with([&](MovieFrameQueue::State& q) {
            q.epoch         = 1;
            q.hasAudio      = true;
            q.audioEos      = false;
            q.videoEos      = false;
            q.eosSubmitted  = false;
            q.streamDropped = false;
            q.stream        = stream;
            q.audio.clear();
            for (MovieFrameQueue::VideoSlot& slot : q.slot)
                slot.state = MovieFrameQueue::SlotState::Queued;
        });
    }

    static void push(DecodeRig& rig, std::vector<int16_t> pcm, bool end)
    {
        rig.queue.with([&](MovieFrameQueue::State& q) {
            MovieFrameQueue::AudioPacket packet;
            packet.pcm   = std::move(pcm);
            packet.epoch = q.epoch;
            packet.end   = end;
            q.audio.push_back(std::move(packet));
        });
    }

    static void drain(DecodeRig& rig)
    {
        rig.worker.drainAudio();
    }

    static MovieDecodeWorker::Pump pump(DecodeRig& rig)
    {
        bool     prefer   = true;
        uint32_t videos   = 0;
        double   audioSec = 0.0;
        return rig.worker.pumpOne(1, 1, prefer, videos, audioSec, false);
    }

    static bool pumpContinue(DecodeRig& rig)
    {
        return pump(rig) == MovieDecodeWorker::Pump::Continue;
    }

    static bool pumpIdle(DecodeRig& rig)
    {
        return pump(rig) == MovieDecodeWorker::Pump::Idle;
    }

    static void markStreamsDone(DecodeRig& rig)
    {
        rig.queue.with([](MovieFrameQueue::State& q) {
            q.videoEos = true;
            q.audioEos = true;
        });
    }

    static size_t queued(const DecodeRig& rig)
    {
        return rig.queue.with([](const MovieFrameQueue::State& q) { return q.audio.size(); });
    }

    static bool eos(const DecodeRig& rig)
    {
        return rig.queue.with([](const MovieFrameQueue::State& q) { return q.eosSubmitted; });
    }
};

TEST(MovieDecodePcm, QueueFullSubmitIsNotEndOfStream)
{
    Audio::AudioSystem audio;
    if (!audio.create())
        GTEST_SKIP() << "XAudio2 device is not available";
    const Audio::StreamId id = audio.openStream(stereo48());
    ASSERT_NE(id, 0u);
    audio.pauseStream(id);

    int16_t pcm[960 * 2] = {};
    for (int i = 0; i < 8; ++i)
        ASSERT_TRUE(audio.submitStreamPcm(id, pcm, 960)) << i;
    ASSERT_FALSE(audio.submitStreamPcm(id, pcm, 960));

    DecodeRig rig;
    MovieDecodePcmTestAccess::arm(rig, &audio, id);
    MovieDecodePcmTestAccess::push(rig, silence(960), true);
    MovieDecodePcmTestAccess::drain(rig);

    EXPECT_FALSE(MovieDecodePcmTestAccess::eos(rig));
    EXPECT_EQ(MovieDecodePcmTestAccess::queued(rig), 1u);

    audio.stopStream(id);
    const Audio::StreamId next = audio.openStream(stereo48());
    ASSERT_NE(next, 0u);
    MovieDecodePcmTestAccess::arm(rig, &audio, next);
    MovieDecodePcmTestAccess::push(rig, silence(32), true);
    MovieDecodePcmTestAccess::drain(rig);
    EXPECT_TRUE(MovieDecodePcmTestAccess::eos(rig));
    EXPECT_EQ(MovieDecodePcmTestAccess::queued(rig), 0u);
    audio.stopStream(next);
}

TEST(MovieDecodePcm, CapWasFullAndTickIsNotCalled)
{
    Audio::AudioSystem audio;
    if (!audio.create())
        GTEST_SKIP() << "XAudio2 device is not available";
    const Audio::StreamId id = audio.openStream(stereo48());
    ASSERT_NE(id, 0u);
    audio.pauseStream(id);

    int16_t pcm[960 * 2] = {};
    for (int i = 0; i < 8; ++i)
        ASSERT_TRUE(audio.submitStreamPcm(id, pcm, 960)) << i;
    ASSERT_FALSE(audio.submitStreamPcm(id, pcm, 960));

    DecodeRig rig;
    MovieDecodePcmTestAccess::arm(rig, &audio, id);
    for (int i = 0; i < 8; ++i)
        MovieDecodePcmTestAccess::push(rig, silence(960), false);
    ASSERT_EQ(MovieDecodePcmTestAccess::queued(rig), 8u);

    // No MoviePlayer::tick. The decode pump has to submit again while the cap is full.
    const auto started = std::chrono::steady_clock::now();
    const bool blocked = MovieDecodePcmTestAccess::pumpContinue(rig);
    const auto waitedMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count();
    EXPECT_TRUE(blocked);
    EXPECT_GE(waitedMs, 8);
    EXPECT_EQ(MovieDecodePcmTestAccess::queued(rig), 8u);
    EXPECT_FALSE(MovieDecodePcmTestAccess::eos(rig));

    audio.resumeStream(id);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (MovieDecodePcmTestAccess::queued(rig) >= 8 && std::chrono::steady_clock::now() < deadline)
        MovieDecodePcmTestAccess::pumpContinue(rig);

    EXPECT_LT(MovieDecodePcmTestAccess::queued(rig), 8u);
    EXPECT_FALSE(MovieDecodePcmTestAccess::eos(rig));
    audio.stopStream(id);
}

TEST(MovieDecodePcm, EndPacketSubmitsWhileTickIsNotCalled)
{
    Audio::AudioSystem audio;
    if (!audio.create())
        GTEST_SKIP() << "XAudio2 device is not available";
    const Audio::StreamId id = audio.openStream(stereo48());
    ASSERT_NE(id, 0u);
    audio.pauseStream(id);

    int16_t pcm[960 * 2] = {};
    for (int i = 0; i < 8; ++i)
        ASSERT_TRUE(audio.submitStreamPcm(id, pcm, 960)) << i;
    ASSERT_FALSE(audio.submitStreamPcm(id, pcm, 960));

    DecodeRig rig;
    MovieDecodePcmTestAccess::arm(rig, &audio, id);
    MovieDecodePcmTestAccess::push(rig, silence(960), true);
    MovieDecodePcmTestAccess::markStreamsDone(rig);

    // No MoviePlayer::tick. Source EOS still has to submit the queued tail.
    const auto started = std::chrono::steady_clock::now();
    const bool idled = MovieDecodePcmTestAccess::pumpIdle(rig);
    const auto waitedMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count();
    EXPECT_FALSE(idled);
    EXPECT_GE(waitedMs, 8);
    EXPECT_EQ(MovieDecodePcmTestAccess::queued(rig), 1u);
    EXPECT_FALSE(MovieDecodePcmTestAccess::eos(rig));

    audio.resumeStream(id);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (!MovieDecodePcmTestAccess::eos(rig) && std::chrono::steady_clock::now() < deadline)
        MovieDecodePcmTestAccess::pumpIdle(rig);

    EXPECT_TRUE(MovieDecodePcmTestAccess::eos(rig));
    EXPECT_EQ(MovieDecodePcmTestAccess::queued(rig), 0u);
    audio.stopStream(id);
}
