#pragma once

#include <cstddef>

namespace Dark
{

    // Row-major sample. width is the number of columns, so index = z * width + x.
    template <class T> T& gridAt(T* samples, int width, int x, int z)
    {
        return samples[static_cast<size_t>(z) * static_cast<size_t>(width) + static_cast<size_t>(x)];
    }

} // namespace Dark
