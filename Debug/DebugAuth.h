#pragma once

#include "Debug/DebugTypes.h"

#include <cstddef>

namespace Dark
{
    // Fills `out` with a random token for one debug session: 16 characters from an alphabet without 0/O/1/I/L,
    // then the terminator. The caller shows it to the user; it is never stored in the repo or on disk.
    void generateDebugToken(char out[kDebugTokenBytes]);

    // True when both strings are non-empty and equal. The compare reads every byte of the longer string, so its
    // time does not reveal how many leading characters matched.
    bool debugTokenEquals(const char* a, const char* b);

    // Copies src into dst (capacity cap, always terminated) with control characters and DEL replaced by '?', so a
    // name from the network cannot forge log lines.
    void sanitizeDebugText(char* dst, size_t cap, const char* src);
} // namespace Dark
