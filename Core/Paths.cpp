#include "Core/Paths.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <string>
#include <string_view>

namespace Dark
{

    std::filesystem::path executableDirectory()
    {
        // Grow until the path fits. n == buffer size means truncation, including the MAX_PATH case.
        constexpr DWORD kCap = 32768;
        std::wstring    buf(MAX_PATH, L'\0');
        for (;;)
        {
            const DWORD n = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
            if (n == 0)
                return {};
            if (n < buf.size())
            {
                std::filesystem::path exe(buf.c_str());
                return exe.parent_path();
            }
            if (buf.size() >= kCap)
                return {};
            const size_t next = buf.size() > kCap / 2 ? static_cast<size_t>(kCap) : buf.size() * 2;
            buf.assign(next, L'\0');
        }
    }

    namespace
    {

        std::wstring& userDataAppNameStorage()
        {
            static std::wstring name = L"DarkEngine6";
            return name;
        }

        bool safeAppFolderName(std::wstring_view name)
        {
            if (name.empty() || name == L"." || name == L"..")
                return false;
            for (const wchar_t ch : name)
            {
                if (ch < 32)
                    return false;
                switch (ch)
                {
                case L'/':
                case L'\\':
                case L':':
                case L'*':
                case L'?':
                case L'"':
                case L'<':
                case L'>':
                case L'|':
                    return false;
                default:
                    break;
                }
            }
            return true;
        }

    } // namespace

    bool setUserDataAppName(std::wstring_view appName)
    {
        if (!safeAppFolderName(appName))
            return false;
        userDataAppNameStorage().assign(appName.begin(), appName.end());
        return true;
    }

    std::wstring_view userDataAppName()
    {
        return userDataAppNameStorage();
    }

    std::filesystem::path userDataDirectory()
    {
        // GetEnvironmentVariableW returns the required size (with NUL) when the buffer is too small.
        constexpr DWORD kCap = 32768;
        std::wstring    buf(MAX_PATH, L'\0');
        for (;;)
        {
            const DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", buf.data(), static_cast<DWORD>(buf.size()));
            if (n == 0 || n > kCap)
                return {};
            if (n < buf.size())
            {
                buf.resize(n);
                return std::filesystem::path(buf) / userDataAppName();
            }
            buf.assign(n, L'\0');
        }
    }

    std::filesystem::path absolutePath(const std::filesystem::path& path)
    {
        if (path.empty())
            return {};

        std::error_code ec;
        std::filesystem::path abs = std::filesystem::absolute(path, ec);
        if (ec)
            return {};
        return abs;
}

} // namespace Dark
