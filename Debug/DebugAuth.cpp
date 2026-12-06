#include "Debug/DebugAuth.h"

#include "Core/SecureRandom.h"

#include <cstdint>
#include <cstring>

namespace Dark
{
    namespace
    {
        constexpr char     kAlphabet[]    = "ABCDEFGHJKMNPQRSTUVWXYZ23456789";
        constexpr uint32_t kAlphabetSize  = sizeof(kAlphabet) - 1;
        constexpr uint32_t kTokenChars    = 16;
        // Largest multiple of 31 that fits in a byte, so rejection sampling is unbiased.
        constexpr uint32_t kRejectAbove   = (256u / kAlphabetSize) * kAlphabetSize;
        static_assert(kTokenChars < kDebugTokenBytes, "token plus terminator fits the wire field");
        static_assert(kAlphabetSize == 31u, "rejection bound is computed for this alphabet");
        static_assert(kRejectAbove == 248u, "31 * 8");
    } // namespace

    bool generateDebugToken(char out[kDebugTokenBytes])
    {
        if (!out)
            return false;
        std::memset(out, 0, kDebugTokenBytes);

        uint32_t filled = 0;
        for (uint32_t round = 0; filled < kTokenChars && round < 16u; ++round)
        {
            uint8_t buf[32]{};
            if (!secureRandomBytes(buf, sizeof(buf)))
            {
                std::memset(out, 0, kDebugTokenBytes);
                return false;
            }
            for (uint8_t b : buf)
            {
                if (b >= kRejectAbove)
                    continue;
                out[filled++] = kAlphabet[b % kAlphabetSize];
                if (filled == kTokenChars)
                    break;
            }
        }
        if (filled != kTokenChars)
        {
            std::memset(out, 0, kDebugTokenBytes);
            return false;
        }
        return true;
    }

    bool debugTokenEquals(const char* a, const char* b)
    {
        if (!a || !b || a[0] == 0 || b[0] == 0)
            return false;
        const size_t la = std::strlen(a);
        const size_t lb = std::strlen(b);
        const size_t n  = la > lb ? la : lb;
        unsigned     diff = static_cast<unsigned>(la ^ lb);
        for (size_t i = 0; i < n; ++i)
        {
            const unsigned ca = i < la ? static_cast<unsigned char>(a[i]) : 0u;
            const unsigned cb = i < lb ? static_cast<unsigned char>(b[i]) : 0u;
            diff |= ca ^ cb;
        }
        return diff == 0;
    }

    void sanitizeDebugText(char* dst, size_t cap, const char* src)
    {
        if (!dst || cap == 0)
            return;
        size_t n = 0;
        if (src)
        {
            for (; src[n] && n + 1 < cap; ++n)
            {
                const unsigned char c = static_cast<unsigned char>(src[n]);
                dst[n]                = (c < 0x20 || c == 0x7f) ? '?' : src[n];
            }
        }
        dst[n] = 0;
    }
} // namespace Dark
