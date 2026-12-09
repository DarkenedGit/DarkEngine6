#include "VisualDebugger/DebugJoinArgs.h"

#include <cstring>

namespace Dark
{
    namespace
    {
        bool isAsciiSpace(unsigned char c)
        {
            return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' || c == '\f';
        }

        bool nextToken(const char*& p, char* buf, uint32_t cap)
        {
            if (!p || !buf || cap < 2)
                return false;
            while (*p && isAsciiSpace(static_cast<unsigned char>(*p)))
                ++p;
            if (*p == 0)
                return false;
            uint32_t n = 0;
            while (*p && !isAsciiSpace(static_cast<unsigned char>(*p)))
            {
                if (n + 1 < cap)
                    buf[n++] = *p;
                ++p;
            }
            buf[n] = 0;
            return true;
        }

        bool takeValue(const char*& p, char* buf, uint32_t cap)
        {
            if (!nextToken(p, buf, cap) || buf[0] == 0)
                return false;
            return true;
        }
    } // namespace

    DebugJoinArgs parseDebugJoinArgs(const char* lpCmdLine)
    {
        DebugJoinArgs result{};
        const char*   p = lpCmdLine ? lpCmdLine : "";
        char          tok[96]{};
        while (nextToken(p, tok, sizeof(tok)))
        {
            const char* addrStr  = nullptr;
            const char* tokenStr = nullptr;
            char        value[96]{};

            if (std::strcmp(tok, "-join") == 0)
            {
                if (!takeValue(p, value, sizeof(value)))
                {
                    result.ok = false;
                    continue;
                }
                addrStr = value;
            }
            else if (std::strncmp(tok, "-join:", 6) == 0)
                addrStr = tok + 6;
            else if (std::strcmp(tok, "-token") == 0)
            {
                if (!takeValue(p, value, sizeof(value)))
                {
                    result.ok = false;
                    continue;
                }
                tokenStr = value;
            }
            else if (std::strncmp(tok, "-token:", 7) == 0)
                tokenStr = tok + 7;

            if (addrStr)
            {
                Address addr{};
                addr.port = kDebugDefaultPort;
                if (addrStr[0] == 0 || !parseIPv4(addrStr, addr))
                {
                    result.ok = false;
                    continue;
                }
                if (addr.port == 0)
                    addr.port = kDebugDefaultPort;
                result.address = addr;
            }
            if (tokenStr)
            {
                if (tokenStr[0] == 0 || std::strlen(tokenStr) >= kDebugTokenBytes)
                {
                    result.ok = false;
                    continue;
                }
                std::memset(result.token, 0, sizeof(result.token));
#if defined(_MSC_VER)
                strncpy_s(result.token, tokenStr, _TRUNCATE);
#else
                std::strncpy(result.token, tokenStr, kDebugTokenBytes - 1);
#endif
            }
        }
        if (!result.ok)
        {
            result.address = {};
            std::memset(result.token, 0, sizeof(result.token));
        }
        return result;
    }
} // namespace Dark
