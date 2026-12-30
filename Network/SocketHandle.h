#pragma once

#include <cstdint>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>

namespace Dark
{
    inline SOCKET asSocket(uintptr_t h)
    {
        return static_cast<SOCKET>(h);
    }
} // namespace Dark
