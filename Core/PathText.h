#pragma once

#include <filesystem>
#include <string>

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

} // namespace Dark
