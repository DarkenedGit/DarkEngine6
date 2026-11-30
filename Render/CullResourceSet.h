#pragma once

#include <cstdint>

struct ID3D12Resource;

namespace Dark
{

// Depth passes use a second args/index/counter set so a shadow worker can
// transition those buffers while the main thread still owns the camera set.
enum class CullResourceSet : uint8_t
{
    Camera = 0,
    Depth  = 1,
};

inline CullResourceSet cullResourceSetForDepth(bool depthView)
{
    return depthView ? CullResourceSet::Depth : CullResourceSet::Camera;
}

inline bool usesCameraArgs(CullResourceSet set)
{
    return set == CullResourceSet::Camera;
}

// One buffer of a list's depth set this frame slot, as the graph imports it.
struct CullBuffer
{
    ID3D12Resource* resource = nullptr;
    uint64_t        bytes    = 0;
};

// A list's depth-set arguments, indices and counters this frame slot.
struct CullDepthBuffers
{
    CullBuffer args, indices, counters;
    bool       complete() const
    {
        return args.resource && indices.resource && counters.resource;
    }
};

} // namespace Dark
