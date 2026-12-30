#pragma once

#include <chrono>

namespace Dark
{
    inline float elapsedMs(std::chrono::steady_clock::time_point start)
    {
        return std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - start).count();
    }
} // namespace Dark
