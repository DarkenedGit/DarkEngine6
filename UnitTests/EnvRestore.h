#pragma once

#include <cstdlib>
#include <string>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

// Capture and restore one environment variable. On Windows the value is stored
// with GetEnvironmentVariableW / SetEnvironmentVariableW so a non-ACP string is
// put back unchanged. A missing variable stays unset; an empty one stays empty.
// A failed capture is not treated as "was unset."

inline void setEnv(const char* name, const char* value)
{
#if defined(_WIN32)
    if (!name)
        return;
    if (value == nullptr || value[0] == '\0')
        SetEnvironmentVariableA(name, nullptr);
    else
        SetEnvironmentVariableA(name, value);
#else
    if (value == nullptr || value[0] == '\0')
        unsetenv(name);
    else
        setenv(name, value, 1);
#endif
}

struct EnvRestore
{
    EnvRestore(const EnvRestore&)            = delete;
    EnvRestore& operator=(const EnvRestore&) = delete;

#if defined(_WIN32)
    std::wstring name;
    std::wstring oldValue;
    bool         had          = false;
    bool         canRestore   = false;

    explicit EnvRestore(const char* varName)
    {
        if (!varName)
            return;
        for (const char* p = varName; *p; ++p)
            name.push_back(static_cast<unsigned char>(*p));

        // Same 32768 cap as userDataDirectory(); required size includes the NUL.
        constexpr DWORD kCap = 32768;
        std::wstring    buf(MAX_PATH, L'\0');
        for (;;)
        {
            SetLastError(0);
            const DWORD n = GetEnvironmentVariableW(name.c_str(), buf.data(), static_cast<DWORD>(buf.size()));
            if (n == 0)
            {
                had        = GetLastError() != ERROR_ENVVAR_NOT_FOUND;
                canRestore = true;
                return;
            }
            if (n < buf.size())
            {
                oldValue.assign(buf.data(), n);
                had        = true;
                canRestore = true;
                return;
            }
            if (n > kCap)
            {
                // The variable exists; leave it alone rather than treating it as unset.
                had        = true;
                canRestore = false;
                return;
            }
            buf.assign(n, L'\0');
        }
    }

    ~EnvRestore()
    {
        if (name.empty() || !canRestore)
            return;
        if (had)
            SetEnvironmentVariableW(name.c_str(), oldValue.c_str());
        else
            SetEnvironmentVariableW(name.c_str(), nullptr);
    }
#else
    std::string name;
    std::string oldValue;
    bool        had = false;

    explicit EnvRestore(const char* varName) : name(varName ? varName : "")
    {
        if (name.empty())
            return;
        if (const char* env = std::getenv(name.c_str()))
        {
            had      = true;
            oldValue = env;
        }
    }

    ~EnvRestore()
    {
        if (name.empty())
            return;
        setEnv(name.c_str(), had ? oldValue.c_str() : "");
    }
#endif
};
