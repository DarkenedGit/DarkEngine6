#pragma once

#include <cstddef>
#include <cstdint>

namespace Dark
{
    // OS cryptographic RNG (BCryptGenRandom). Thread-safe. Returns false and leaves
    // out unspecified when the OS call fails; callers must not fall back to a seeded PRNG
    // for values that gate access (session tokens).
    bool secureRandomBytes(void* out, size_t size);

    bool secureRandomU32(uint32_t& out);
} // namespace Dark
