#pragma once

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

    // Seed for an agent's per-decision RNG.
    inline uint32_t aiAgentSeed(uint32_t entityId, float time)
    {
        return aiMix(entityId, aiFloatBits(time));
    }
} // namespace Dark::AI
