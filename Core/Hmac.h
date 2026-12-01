#pragma once

#include <cstddef>
#include <cstdint>

namespace Dark
{
    constexpr size_t kHmacSha256Bytes = 32;

    // HMAC-SHA256 through the OS provider (BCryptHash, Windows 10+). Thread-safe, no state.
    // Returns false and leaves out unspecified when the OS call fails or a length exceeds ULONG.
    bool hmacSha256(const void* key, size_t keySize, const void* data, size_t dataSize, uint8_t (&out)[kHmacSha256Bytes]);
} // namespace Dark
