#pragma once

#include "Core/Log.h"

namespace Dark
{
    // One place for the HRESULT check every D3D / DXGI call site used to define for itself. `hr` is
    // an HRESULT (a long), so this header needs no Windows include. Failures log under
    // LogCategory::Render with `what` naming the call. `FailedHr` keeps the spelling its call sites
    // already use.

    // True when `hr` is a failure, after logging it.
    inline bool FailedHr(long hr, const char* what)
    {
        if (hr >= 0)
            return false;
        DE_LOG_ERROR(LogCategory::Render, "{} failed (HRESULT 0x{:08X})", what, static_cast<unsigned>(hr));
        return true;
    }

    // True when `hr` succeeded. A failure is logged and returns false.
    inline bool checkHr(long hr, const char* what)
    {
        return !FailedHr(hr, what);
    }

} // namespace Dark
