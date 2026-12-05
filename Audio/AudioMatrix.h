#pragma once

#include <cstdint>

namespace Dark::Audio
{
    // Clips are mono or stereo (WavFile and SoundClip reject more).
    inline constexpr uint32_t kMaxClipChannels = 2;
    // XAUDIO2_MAX_AUDIO_CHANNELS. A mastering voice can report up to this many outputs (7.1.4 is 12).
    inline constexpr uint32_t kMaxOutputChannels = 64;
    // One source-to-output mix matrix: element [dst * srcChannels + src].
    inline constexpr uint32_t kMaxMixMatrixFloats = kMaxClipChannels * kMaxOutputChannels;

    // Mono source centred on the front left and right outputs. Zeroes the rest of the
    // dst outputs. False (matrix untouched) when dst is 0 or does not fit cap.
    inline bool centerMonoMatrix(float* matrix, uint32_t cap, uint32_t dstChannels)
    {
        if (!matrix || dstChannels == 0 || dstChannels > cap)
            return false;
        for (uint32_t i = 0; i < dstChannels; ++i)
            matrix[i] = 0.0f;
        matrix[0] = 1.0f;
        if (dstChannels >= 2)
            matrix[1] = 1.0f;
        return true;
    }

    // X3DAudio emitter azimuths (radians, clockwise from front) for a stereo clip: left, right.
    inline constexpr float kStereoEmitterAzimuths[2] = { 4.71238898f, 1.57079633f };
    // Spread between a stereo emitter's two channels, metres.
    inline constexpr float kStereoEmitterRadius = 0.5f;

    // Ticks between attempts to rebuild a lost output device.
    inline constexpr uint32_t kDeviceRetryTicks = 120;
} // namespace Dark::Audio
