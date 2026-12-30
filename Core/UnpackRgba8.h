#pragma once

#include <cstdint>

namespace Dark
{
    inline void unpackRgba8(uint32_t rgba, float out[4])
    {
        out[0] = static_cast<float>((rgba >> 24) & 0xFFu) / 255.0f;
        out[1] = static_cast<float>((rgba >> 16) & 0xFFu) / 255.0f;
        out[2] = static_cast<float>((rgba >> 8) & 0xFFu) / 255.0f;
        out[3] = static_cast<float>(rgba & 0xFFu) / 255.0f;
    }
} // namespace Dark
