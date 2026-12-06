#pragma once

#include "Debug/DebugTypes.h"
#include "Network/NetTypes.h"

namespace Dark
{
    // Result of parsing the VisualDebugger command line for -join and -token.
    // address.ipv4 == 0 means no -join was given. ok is false when a flag is present
    // but its value is missing or invalid; other flags on the line are ignored.
    struct DebugJoinArgs
    {
        Address address{};
        char    token[kDebugTokenBytes]{};
        bool    ok = true;
    };

    // Accepts `-join <addr>`, `-join:<addr>`, `-token <value>` and `-token:<value>` in any
    // order. A token longer than kDebugTokenBytes-1, or a flag with no value, is rejected.
    DebugJoinArgs parseDebugJoinArgs(const char* lpCmdLine);
} // namespace Dark
