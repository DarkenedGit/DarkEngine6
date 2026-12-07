#pragma once

#include <filesystem>
#include <string>
#include <string_view>

namespace Dark
{
    // UTF-8 text of a path, for logs and messages. On MSVC path::string() converts through the ANSI
    // code page and fails (std::system_error, which ends the process with exceptions off) for
    // characters outside it. Open files with the path itself, not with this text.
    inline std::string pathUtf8(const std::filesystem::path& path)
    {
        const std::u8string u8 = path.generic_u8string();
        return std::string(u8.begin(), u8.end());
    }

    // Text from data and the path it names. This build writes path text as UTF-8 (pathUtf8);
    // older builds wrote path::string(), which on Windows is the ANSI code page. Valid UTF-8 is read
    // as UTF-8 and anything else as that legacy form, so both old and new text find the same
    // file. ASCII reads the same either way.
    std::filesystem::path pathFromText(std::string_view text);

    // What path::string() (generic: generic_string()) returned for this path, without its failure
    // mode: on Windows the ANSI code page, empty when a character has no ANSI form (string() failed
    // there, so no stored text holds it). Elsewhere the native narrow form. For reading old keys.
    std::string pathLegacyText(const std::filesystem::path& path, bool generic = true);

} // namespace Dark
