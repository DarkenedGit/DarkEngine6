#pragma once

#include <cstdint>

namespace Dark
{
    inline int glyphIndex(uint32_t cp)
    {
        if (cp >= 0x20 && cp <= 0x7E)
            return static_cast<int>(cp - 0x20);
        if (cp == 0xA9)
            return 95;
        if (cp == 0xB7)
            return 96;
        return static_cast<int>('?' - 0x20);
    }
} // namespace Dark
