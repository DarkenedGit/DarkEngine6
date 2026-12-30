#pragma once

namespace Dark
{
    // Space, tab, CR, and LF. Narrower than isAsciiSpace.
    inline bool isSpace(char c)
    {
        return c == ' ' || c == '\t' || c == '\r' || c == '\n';
    }
} // namespace Dark
