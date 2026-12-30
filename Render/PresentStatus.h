#pragma once

#include <cstdint>
#include <dxgi.h>

namespace Dark
{
    enum class PresentStatus : uint8_t
    {
        Ok,
        Failed,
        DeviceRemoved
    };

    // presentHr is the swap-chain Present result. removedReason is GetDeviceRemovedReason().
    // A failed Present with a failed removed reason, or a device-removed Present code, is DeviceRemoved.
    inline PresentStatus classifyPresent(HRESULT presentHr, HRESULT removedReason)
    {
        if (SUCCEEDED(presentHr))
            return PresentStatus::Ok;
        if (FAILED(removedReason) || presentHr == DXGI_ERROR_DEVICE_REMOVED || presentHr == DXGI_ERROR_DEVICE_HUNG || presentHr == DXGI_ERROR_DEVICE_RESET)
            return PresentStatus::DeviceRemoved;
        return PresentStatus::Failed;
    }
} // namespace Dark
