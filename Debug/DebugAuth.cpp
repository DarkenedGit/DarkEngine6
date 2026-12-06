#include "Debug/DebugAuth.h"

#include <cstdint>
#include <cstring>
#include <random>

namespace Dark
{
    namespace
    {
        constexpr char     kAlphabet[]    = "ABCDEFGHJKMNPQRSTUVWXYZ23456789";
        constexpr uint32_t kAlphabetSize  = sizeof(kAlphabet) - 1;
        constexpr uint32_t kTokenChars    = 16;
        static_assert(kTokenChars < kDebugTokenBytes, "token plus terminator fits the wire field");
    } // namespace

    void generateDebugToken(char out[kDebugTokenBytes])
    {
        std::random_device                      rd;
        std::uniform_int_distribution<uint32_t> pick(0, kAlphabetSize - 1);
        for (uint32_t i = 0; i < kTokenChars; ++i)
            out[i] = kAlphabet[pick(rd)];
        for (uint32_t i = kTokenChars; i < kDebugTokenBytes; ++i)
            out[i] = 0;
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
