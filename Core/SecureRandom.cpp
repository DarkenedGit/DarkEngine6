#include "Core/SecureRandom.h"

#include <climits>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <bcrypt.h>

namespace Dark
{
    bool secureRandomBytes(void* out, size_t size)
    {
        if (size == 0)
            return true;
        if (!out || size > ULONG_MAX)
            return false;
        const NTSTATUS st = BCryptGenRandom(nullptr, static_cast<PUCHAR>(out), static_cast<ULONG>(size), BCRYPT_USE_SYSTEM_PREFERRED_RNG);
        return BCRYPT_SUCCESS(st);
    }

    bool secureRandomU32(uint32_t& out)
    {
        return secureRandomBytes(&out, sizeof(out));
    }
} // namespace Dark
