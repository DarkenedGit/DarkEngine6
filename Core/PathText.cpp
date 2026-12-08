#include "Core/PathText.h"

#include "Core/ConfinedPath.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace Dark
{
    std::string pathUtf8(const std::filesystem::path& path)
    {
#ifdef _WIN32
        // WideCharToMultiByte to CP_UTF8 with flags 0 writes U+FFFD for an unpaired surrogate and
        // succeeds. WC_NO_BEST_FIT_CHARS is not allowed with CP_UTF8.
        const std::wstring wide = path.generic_wstring();
        if (wide.empty())
            return {};
        const int bytes = WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr);
        if (bytes <= 0)
            return {};
        std::string out(static_cast<size_t>(bytes), '\0');
        if (WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), out.data(), bytes, nullptr, nullptr) != bytes)
            return {};
        return out;
#else
        const std::u8string u8 = path.generic_u8string();
        return std::string(u8.begin(), u8.end());
#endif
    }

    std::filesystem::path pathFromText(std::string_view text)
    {
        std::filesystem::path out;
        if (isValidUtf8(text) && pathFromUtf8(text, out))
            return out;
#ifdef _WIN32
        // Not path(std::string): that conversion fails (and ends the process) on bytes the ANSI
        // code page cannot decode. Here they become U+FFFD and the lookup misses.
        if (text.empty())
            return {};
        const int wideCount = MultiByteToWideChar(CP_ACP, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
        if (wideCount <= 0)
            return {};
        std::wstring wide(static_cast<size_t>(wideCount), L'\0');
        MultiByteToWideChar(CP_ACP, 0, text.data(), static_cast<int>(text.size()), wide.data(), wideCount);
        return std::filesystem::path(std::move(wide));
#else
        return std::filesystem::path(std::string(text));
#endif
    }

    std::string pathLegacyText(const std::filesystem::path& path, bool generic)
    {
#ifdef _WIN32
        // path::string() converts with WC_NO_BEST_FIT_CHARS and fails when a default character
        // would be used; the same conversion here returns empty instead.
        const std::wstring wide = generic ? path.generic_wstring() : path.wstring();
        if (wide.empty())
            return {};
        BOOL      usedDefault = FALSE;
        const int bytes       = WideCharToMultiByte(CP_ACP, WC_NO_BEST_FIT_CHARS, wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr, &usedDefault);
        if (bytes <= 0 || usedDefault)
            return {};
        std::string out(static_cast<size_t>(bytes), '\0');
        usedDefault = FALSE;
        if (WideCharToMultiByte(CP_ACP, WC_NO_BEST_FIT_CHARS, wide.data(), static_cast<int>(wide.size()), out.data(), bytes, nullptr, &usedDefault) != bytes || usedDefault)
            return {};
        return out;
#else
        return generic ? path.generic_string() : path.string();
#endif
    }

} // namespace Dark
