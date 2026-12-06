#include <gtest/gtest.h>

#include "Audio/AudioMatrix.h"
#include "Audio/SoundClip.h"

#include <limits>

using namespace Dark::Audio;

TEST(AudioCaps, CenterMatrixFitsTwelveAndSixtyFourOutputs)
{
    for (uint32_t dst : { 1u, 2u, 6u, 8u, 12u, 64u })
    {
        float matrix[kMaxMixMatrixFloats + 1];
        for (float& v : matrix)
            v = -1.0f;
        ASSERT_TRUE(centerMonoMatrix(matrix, kMaxMixMatrixFloats, dst)) << dst;
        EXPECT_FLOAT_EQ(matrix[0], 1.0f);
        if (dst >= 2)
        {
            EXPECT_FLOAT_EQ(matrix[1], 1.0f);
        }
        for (uint32_t i = 2; i < dst; ++i)
            EXPECT_FLOAT_EQ(matrix[i], 0.0f) << i;
        EXPECT_FLOAT_EQ(matrix[dst], -1.0f) << "wrote past dst " << dst;
    }
    float small[8]{};
    EXPECT_FALSE(centerMonoMatrix(small, 8, 12));
    EXPECT_FALSE(centerMonoMatrix(small, 8, 0));
    static_assert(kMaxMixMatrixFloats >= 2 * 12, "7.1.4 stereo matrix");
}

TEST(AudioCaps, ToneRejectsHugeOrNonFiniteInput)
{
    SoundClip clip;
    EXPECT_FALSE(clip.createTone(440.0f, 1.0e9f, 0.5f, 48000));
    EXPECT_FALSE(clip.createTone(440.0f, std::numeric_limits<float>::infinity(), 0.5f, 48000));
    EXPECT_FALSE(clip.createTone(std::numeric_limits<float>::quiet_NaN(), 1.0f, 0.5f, 48000));
    EXPECT_FALSE(clip.createTone(440.0f, 1.0f, std::numeric_limits<float>::quiet_NaN(), 48000));
    EXPECT_FALSE(clip.createBlip(440.0f, 1.0e9f, 0.5f, 48000));
    EXPECT_FALSE(clip.createBlip(440.0f, 1.0f, 0.5f, 4000000000u));
    EXPECT_TRUE(clip.createTone(440.0f, 0.25f, 0.5f, 48000));
    EXPECT_TRUE(clip.createBlip(880.0f, 0.1f, 0.5f, 44100));
}

TEST(AudioCaps, PcmWithMoreThanTwoChannelsIsRejected)
{
    PcmWav pcm;
    pcm.channels   = 6;
    pcm.sampleRate = 48000;
    pcm.samples.assign(600, 0);
    SoundClip clip;
    EXPECT_FALSE(clip.createFromPcm(pcm));
    pcm.channels = 2;
    EXPECT_TRUE(clip.createFromPcm(pcm));
}

TEST(AudioDevice, RebuildGateWaitsAfterEveryAttempt)
{
    DeviceRebuildGate gate;
    // First loss after a long run rebuilds at once.
    EXPECT_TRUE(gate.tick(true));
    gate.arm();
    // The new engine is lost again straight away: no rebuild until the wait is over.
    int rebuilds = 0;
    for (uint32_t i = 0; i < kDeviceRetryTicks - 1; ++i)
        rebuilds += gate.tick(true) ? 1 : 0;
    EXPECT_EQ(rebuilds, 0);
    EXPECT_TRUE(gate.tick(true));
    // Quiet ticks run the wait down, so a loss long after a rebuild is handled at once.
    gate.arm();
    for (uint32_t i = 0; i < kDeviceRetryTicks; ++i)
        EXPECT_FALSE(gate.tick(false));
    EXPECT_TRUE(gate.tick(true));
}

TEST(AudioDevice, NonFiniteDopplerKeepsThePitch)
{
    EXPECT_FLOAT_EQ(voiceFrequencyRatio(1.0f, std::numeric_limits<float>::quiet_NaN()), 1.0f);
    EXPECT_FLOAT_EQ(voiceFrequencyRatio(1.5f, std::numeric_limits<float>::infinity()), 1.5f);
    EXPECT_FLOAT_EQ(voiceFrequencyRatio(1.0f, 1.25f), 1.25f);
    EXPECT_FLOAT_EQ(voiceFrequencyRatio(1.0f, 10.0f), 2.0f);
    EXPECT_FLOAT_EQ(voiceFrequencyRatio(1.0f, 0.0f), 1.0f);
}
