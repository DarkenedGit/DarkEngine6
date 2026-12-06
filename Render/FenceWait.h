#pragma once

#include "Render/Renderer.h"

#include <cstdint>

struct ID3D12Device;
struct ID3D12Fence;

namespace Dark
{
    // Upper bound so a lost GPU cannot stall a swap, destructor or one-off upload on INFINITE.
    constexpr uint32_t kGpuFenceWaitMs = 30000;

    // Waits until fence reaches value, using event (a Win32 auto-reset event HANDLE) as the wake-up, for at
    // most timeoutMs. Complete, TimedOut or Failed (device removed, SetEventOnCompletion or the wait failed),
    // logged with what. SetEventOnCompletion cannot be cancelled: after TimedOut the event may still fire
    // later, so the caller must not reuse or close it (leak it).
    FenceWaitStatus waitFenceBounded(ID3D12Fence* fence, uint64_t value, void* event, const char* what, ID3D12Device* device = nullptr,
                                     uint32_t timeoutMs = kGpuFenceWaitMs);

} // namespace Dark
