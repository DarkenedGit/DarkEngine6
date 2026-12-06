#pragma once

#include <cmath>
#include <cstdint>
#include <cstring>

namespace Dark::AI
{
    // Integer mix (lowbias32 finaliser over a combined word). Agents seed from their entity id so
    // two agents deciding on the same tick do not draw the same numbers.
    inline uint32_t aiMix(uint32_t a, uint32_t b)
    {
        uint32_t x = a * 0x9E3779B9u ^ (b + 0x7F4A7C15u + (a << 6) + (a >> 2));
        x ^= x >> 16;
        x *= 0x7FEB352Du;
        x ^= x >> 15;
        x *= 0x846CA68Bu;
        x ^= x >> 16;
        return x;
    }

    inline uint32_t aiFloatBits(float f)
    {
        uint32_t u = 0;
        std::memcpy(&u, &f, sizeof(u));
        return u;
    }

    // Uniform in [0, 1) from an entity id and a salt.
    inline float aiUnit(uint32_t entityId, float salt)
    {
        return static_cast<float>(aiMix(entityId, aiFloatBits(salt)) >> 8) * (1.0f / 16777216.0f);
    }

    inline uint32_t aiDoubleBits(double d)
    {
        uint64_t u = 0;
        std::memcpy(&u, &d, sizeof(u));
        return static_cast<uint32_t>(u) ^ aiMix(static_cast<uint32_t>(u >> 32), 0x2545F491u);
    }

    // Seed for an agent's per-decision RNG. Every bit of the clock counts, so ticks that are a frame apart seed differently at any session length.
    inline uint32_t aiAgentSeed(uint32_t entityId, double time)
    {
        return aiMix(entityId, aiDoubleBits(time));
    }

    // Clock values past this wrap when they become a float salt, which keeps the salt's resolution finer than a frame.
    inline constexpr double kAiSaltPeriodSec = 4096.0;

    // The AI clock as a float salt for aiUnit. It resolves one frame at any session length.
    inline float aiClockSalt(double time)
    {
        return static_cast<float>(std::fmod(time, kAiSaltPeriodSec));
    }

    // fmod(time * rate + offset, period) with the product and the remainder taken in double.
    inline float aiClockPhase(double time, double rate, double offset, double period)
    {
        return static_cast<float>(std::fmod(time * rate + offset, period));
    }

    // Truncates a non-negative clock product to a counter. The product stays inside uint64 range for any clock the save accepts.
    inline uint32_t aiClockTicks(double time, double rate)
    {
        return static_cast<uint32_t>(static_cast<uint64_t>(time * rate));
    }
} // namespace Dark::AI
