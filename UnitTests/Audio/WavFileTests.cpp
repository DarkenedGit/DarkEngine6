#include <gtest/gtest.h>

#include "Audio/WavFile.h"
#include "Audio/SoundClip.h"

#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using namespace Dark;
using namespace Audio;

namespace
{

std::filesystem::path tempWavPath()
{
    return std::filesystem::temp_directory_path() / "darkengine6_wav_test.wav";
}

// A RIFF/WAVE file with a valid 16-bit mono fmt chunk and a data chunk that declares dataSize
// bytes but holds only the bytes given.
void writeWavDeclaring(const std::filesystem::path& path, uint32_t dataSize, const std::vector<uint8_t>& data)
{
    std::vector<uint8_t> b;
    auto put = [&](const void* p, size_t n) { b.insert(b.end(), static_cast<const uint8_t*>(p), static_cast<const uint8_t*>(p) + n); };
    auto u32 = [&](uint32_t v) { put(&v, 4); };
    auto u16 = [&](uint16_t v) { put(&v, 2); };
    put("RIFF", 4);
    u32(36u + static_cast<uint32_t>(data.size()));
    put("WAVE", 4);
    put("fmt ", 4);
    u32(16);
    u16(1);         // PCM
    u16(1);         // mono
    u32(22050);     // sample rate
    u32(22050 * 2); // byte rate
    u16(2);         // block align
    u16(16);        // bits
    put("data", 4);
    u32(dataSize);
    put(data.data(), data.size());
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    f.write(reinterpret_cast<const char*>(b.data()), static_cast<std::streamsize>(b.size()));
}

} // namespace

// DE6-033: the data chunk size is checked against the file before the buffer is sized, so a
// 64-byte file cannot ask for 4 GB (with exceptions off a failed allocation terminates).
TEST(WavFile, DataChunkLargerThanTheFileIsRejectedBeforeAllocating)
{
    const auto path = tempWavPath();
    writeWavDeclaring(path, 0xFFFFFFF0u, { 1, 0, 2, 0, 3, 0, 4, 0 });
    PcmWav loaded{};
    EXPECT_FALSE(loadPcmWav(path, loaded));
    EXPECT_TRUE(loaded.samples.empty());

    writeWavDeclaring(path, 10u, { 1, 0, 2, 0, 3, 0, 4, 0 }); // two bytes short: truncated
    EXPECT_FALSE(loadPcmWav(path, loaded));

    writeWavDeclaring(path, 8u, { 1, 0, 2, 0, 3, 0, 4, 0 }); // exact: still loads
    ASSERT_TRUE(loadPcmWav(path, loaded));
    ASSERT_EQ(loaded.samples.size(), 4u);
    EXPECT_EQ(loaded.samples[3], 4);

    std::error_code ec;
    std::filesystem::remove(path, ec);
}

TEST(WavFile, RoundTripMono16)
{
    PcmWav src{};
    src.channels   = 1;
    src.sampleRate = 22050;
    src.samples    = { 0, 1111, -2222, 32767, -32767, 50 };

    const auto path = tempWavPath();
    ASSERT_TRUE(writePcmWav(path, src));

    PcmWav loaded{};
    ASSERT_TRUE(loadPcmWav(path, loaded));
    EXPECT_EQ(loaded.channels, 1);
    EXPECT_EQ(loaded.sampleRate, 22050u);
    ASSERT_EQ(loaded.samples.size(), src.samples.size());
    for (size_t i = 0; i < src.samples.size(); ++i)
        EXPECT_EQ(loaded.samples[i], src.samples[i]);

    std::error_code ec;
    std::filesystem::remove(path, ec);
}

TEST(SoundClip, ToneAndBlipAreValidMono)
{
    SoundClip tone;
    ASSERT_TRUE(tone.createTone(440.0f, 0.05f, 0.2f, 44100));
    EXPECT_TRUE(tone.valid());
    EXPECT_EQ(tone.channels(), 1);
    EXPECT_EQ(tone.sampleRate(), 44100u);
    EXPECT_GT(tone.frameCount(), 100u);

    SoundClip blip;
    ASSERT_TRUE(blip.createBlip(880.0f, 0.08f, 0.4f, 44100));
    EXPECT_TRUE(blip.valid());
    EXPECT_GT(blip.frameCount(), 100u);
}

TEST(SoundClip, RejectsBadToneArgs)
{
    SoundClip clip;
    EXPECT_FALSE(clip.createTone(0.0f, 0.1f));
    EXPECT_FALSE(clip.createTone(440.0f, 0.0f));
    EXPECT_FALSE(clip.createBlip(-1.0f, 0.1f));
}
