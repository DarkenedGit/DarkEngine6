#include "Render/FenceWait.h"

#include "Core/Log.h"

#include <d3d12.h>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace Dark
{
    FenceWaitStatus waitFenceBounded(ID3D12Fence* fence, uint64_t value, void* event, const char* what, ID3D12Device* device, uint32_t timeoutMs,
                                     FenceEventArm* sharedArm)
    {
        if (!fence || (!event && !sharedArm))
        {
            DE_LOG_ERROR(LogCategory::Render, "{}: missing fence or event", what);
            return FenceWaitStatus::Failed;
        }
        const auto removed = [&]() { return fenceIndicatesDeviceRemoved(fence->GetCompletedValue(), device && FAILED(device->GetDeviceRemovedReason())); };
        if (removed())
        {
            DE_LOG_ERROR(LogCategory::Render, "{}: device removed", what);
            return FenceWaitStatus::Failed;
        }
        if (fenceValueReached(fence->GetCompletedValue(), value))
            return FenceWaitStatus::Complete;
        if (!event)
        {
            DE_LOG_ERROR(LogCategory::Render, "{}: missing fence event", what);
            return FenceWaitStatus::Failed;
        }

        // A one-off event starts unarmed here, so it is armed exactly once.
        FenceEventArm  localArm;
        FenceEventArm& arm = sharedArm ? *sharedArm : localArm;

        const ULONGLONG deadline = GetTickCount64() + timeoutMs;
        for (;;)
        {
            if (removed())
            {
                DE_LOG_ERROR(LogCategory::Render, "{}: device removed", what);
                return FenceWaitStatus::Failed;
            }
            if (fenceValueReached(fence->GetCompletedValue(), value))
                return FenceWaitStatus::Complete;
            const ULONGLONG now = GetTickCount64();
            if (now >= deadline)
            {
                DE_LOG_ERROR(LogCategory::Render, "{}: GPU wait timed out after {} ms", what, timeoutMs);
                return FenceWaitStatus::TimedOut;
            }
            const DWORD remain = static_cast<DWORD>(deadline - now);

            if (fenceEventMayArm(arm.fence, arm.value, arm.fence ? arm.fence->GetCompletedValue() : 0))
            {
                const HRESULT hr = fence->SetEventOnCompletion(value, static_cast<HANDLE>(event));
                if (FAILED(hr))
                {
                    DE_LOG_ERROR(LogCategory::Render, "{}: SetEventOnCompletion failed (0x{:08X})", what, static_cast<unsigned>(hr));
                    return FenceWaitStatus::Failed;
                }
                arm.fence = fence;
                arm.value = value;
            }

            const DWORD           wait = WaitForSingleObjectEx(static_cast<HANDLE>(event), remain, FALSE);
            const unsigned        wake = wait == WAIT_OBJECT_0 ? 0u : (wait == WAIT_TIMEOUT ? 1u : 2u);
            const FenceWaitStatus step = fenceWaitStep(fence->GetCompletedValue(), value, wake, GetTickCount64() < deadline);
            if (step == FenceWaitStatus::KeepWaiting)
                continue;
            if (step == FenceWaitStatus::TimedOut)
                DE_LOG_ERROR(LogCategory::Render, "{}: GPU wait timed out after {} ms", what, timeoutMs);
            else if (step == FenceWaitStatus::Failed)
                DE_LOG_ERROR(LogCategory::Render, "{}: GPU wait failed ({})", what, static_cast<unsigned>(wait));
            return step;
        }
    }

} // namespace Dark
