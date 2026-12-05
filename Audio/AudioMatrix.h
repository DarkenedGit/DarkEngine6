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

    // Spaces device rebuilds at least kDeviceRetryTicks apart, whether the last attempt failed or
    // produced an engine that is lost again at once. Call tick() once per AudioSystem::tick.
    struct DeviceRebuildGate
    {
        uint32_t wait = 0;

        // True when a rebuild should run now: something needs one and the wait is over.
        bool tick(bool needRebuild)
        {
            if (wait > 0)
                --wait;
            return needRebuild && wait == 0;
        }
        void arm() { wait = kDeviceRetryTicks; }
    };

    // Doppler ratio applied to a voice: a non-finite X3DAudio factor counts as 1, and the result
    // stays in the XAudio2 range the engine uses.
    inline float voiceFrequencyRatio(float pitch, float dopplerFactor)
    {
        const float doppler = (dopplerFactor == dopplerFactor && dopplerFactor > 0.0f && dopplerFactor < 1.0e30f) ? dopplerFactor : 1.0f;
        float       ratio   = pitch * doppler;
        if (!(ratio == ratio))
            ratio = 1.0f;
        return ratio < 0.5f ? 0.5f : (ratio > 2.0f ? 2.0f : ratio);
    }
} // namespace Dark::Audio
