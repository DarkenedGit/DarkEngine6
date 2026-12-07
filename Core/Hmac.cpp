#include "Core/Hmac.h"

#include <climits>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <bcrypt.h>

namespace Dark
{
    bool hmacSha256(const void* key, size_t keySize, const void* data, size_t dataSize, uint8_t (&out)[kHmacSha256Bytes])
    {
        if ((keySize && !key) || (dataSize && !data) || keySize > ULONG_MAX || dataSize > ULONG_MAX)
            return false;
        // BCryptHash takes non-const buffers but does not write the secret or the input.
        const NTSTATUS st = BCryptHash(BCRYPT_HMAC_SHA256_ALG_HANDLE, static_cast<PUCHAR>(const_cast<void*>(key)), static_cast<ULONG>(keySize),
                                       static_cast<PUCHAR>(const_cast<void*>(data)), static_cast<ULONG>(dataSize), out, static_cast<ULONG>(kHmacSha256Bytes));
        return BCRYPT_SUCCESS(st);
    }
} // namespace Dark
