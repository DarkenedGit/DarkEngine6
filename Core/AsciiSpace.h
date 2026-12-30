#pragma once

namespace Dark
{
    inline bool isAsciiSpace(unsigned char c)
    {
        return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' || c == '\f';
    }
} // namespace Dark
