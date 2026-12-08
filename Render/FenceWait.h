#pragma once

#include "Render/Renderer.h"

#include <cstdint>

struct ID3D12Device;
struct ID3D12Fence;

namespace Dark
{
    // Upper bound so a lost GPU cannot stall a swap, destructor or one-off upload on INFINITE.
    constexpr uint32_t kGpuFenceWaitMs = 30000;

    // Last (fence, value) passed to SetEventOnCompletion on a shared event. Renderer keeps one for
    // its fence event across waits; a one-off wait uses a fresh event and passes none.
    struct FenceEventArm
    {
        ID3D12Fence* fence = nullptr;
        uint64_t     value = 0;
    };

    // Waits until fence reaches value, using event (a Win32 auto-reset event HANDLE) as the wake-up, for at
    // most timeoutMs. Complete, TimedOut or Failed (device removed, SetEventOnCompletion or the wait failed),
    // logged with what. SetEventOnCompletion cannot be cancelled: after TimedOut the event may still fire
    // later, so the caller must not reuse or close it (leak it).
    // sharedArm: null for a one-off event, which is armed once. Non-null for a shared event: it is
    // armed only when fenceEventMayArm allows it (re-checked each loop pass), and records each arm.
    // With sharedArm, a null event fails only when the fence has not reached value yet.
    FenceWaitStatus waitFenceBounded(ID3D12Fence* fence, uint64_t value, void* event, const char* what, ID3D12Device* device = nullptr,
                                     uint32_t timeoutMs = kGpuFenceWaitMs, FenceEventArm* sharedArm = nullptr);

} // namespace Dark
