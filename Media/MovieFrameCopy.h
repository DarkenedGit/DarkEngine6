#pragma once

#include <cstddef>
#include <cstdint>

namespace Dark
{

    // Tight top-down BGRA. Negative stride is bottom-up: the buffer base is the bottom row.
    // Alpha is forced to 255. Refuses sizes above the 1920x1080 software cap and spans that do not fit.
    bool copyMovieFrameBgra(const uint8_t* src, size_t srcBytes, int32_t strideBytes, uint32_t width, uint32_t height, uint8_t* dst, size_t dstBytes);

    // Same output as copyMovieFrameBgra for the width x height window at (cropLeft, cropTop) of a
    // codedW x codedH frame, in one pass and without an intermediate buffer. strideBytes and srcBytes
    // describe the whole coded frame.
    bool copyMovieFrameBgraCrop(const uint8_t* src, size_t srcBytes, int32_t strideBytes, uint32_t codedW, uint32_t codedH,
                                uint32_t cropLeft, uint32_t cropTop, uint32_t width, uint32_t height, uint8_t* dst, size_t dstBytes);

} // namespace Dark
