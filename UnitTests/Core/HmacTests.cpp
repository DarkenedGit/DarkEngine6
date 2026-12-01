#include <gtest/gtest.h>

#include "Core/Hmac.h"

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

using namespace Dark;

namespace
{
    std::string hex(const uint8_t (&mac)[kHmacSha256Bytes])
    {
        std::string s;
        char        b[3];
        for (uint8_t v : mac)
        {
            std::snprintf(b, sizeof(b), "%02x", v);
            s += b;
        }
        return s;
    }

    std::string mac(const std::vector<uint8_t>& key, const std::string& data)
    {
        uint8_t out[kHmacSha256Bytes]{};
        if (!hmacSha256(key.data(), key.size(), data.data(), data.size(), out))
            return "error";
        return hex(out);
    }
} // namespace

// RFC 4231 test cases 1, 2 and 6 (key longer than the 64-byte block).
TEST(Hmac, Rfc4231Vectors)
{
    EXPECT_EQ(mac(std::vector<uint8_t>(20, 0x0b), "Hi There"), "b0344c61d8db38535ca8afceaf0bf12b881dc200c9833da726e9376c2e32cff7");
    EXPECT_EQ(mac({ 'J', 'e', 'f', 'e' }, "what do ya want for nothing?"), "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843");
    EXPECT_EQ(mac(std::vector<uint8_t>(131, 0xaa), "Test Using Larger Than Block-Size Key - Hash Key First"),
              "60e431591ee0b67f0d8a26aacbf5b77f8e0bc6213728c5140546040f0ee37f54");
}

TEST(Hmac, RejectsNullBufferWithLength)
{
    uint8_t out[kHmacSha256Bytes]{};
    EXPECT_FALSE(hmacSha256(nullptr, 4, "x", 1, out));
    EXPECT_FALSE(hmacSha256("k", 1, nullptr, 4, out));
    EXPECT_TRUE(hmacSha256(nullptr, 0, nullptr, 0, out));
}
