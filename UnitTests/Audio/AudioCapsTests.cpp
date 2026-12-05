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
