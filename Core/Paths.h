#pragma once

#include <filesystem>
#include <string>
#include <string_view>

namespace Dark
{

    // Directory containing the running executable (not the process CWD).
    // Empty path if the OS query fails.
    std::filesystem::path executableDirectory();

    // Folder name under %LOCALAPPDATA%. Default is DarkEngine6.
    // Call from the main thread before any user-data read and before worker threads start.
    // A single path segment: no separators, and not "." or "..". A rejected name leaves the current one.
    bool setUserDataAppName(std::wstring_view appName);
    std::wstring_view userDataAppName();

    // Per-user data root: %LOCALAPPDATA%/<app name>. Empty if LOCALAPPDATA is unset or empty.
    // Callers append their own subfolder (settings.json, cache, mods, Saves, ShaderCache).
    std::filesystem::path userDataDirectory();

    // Absolute form of path relative to CWD (or absolute as-is). Empty if invalid.
    std::filesystem::path absolutePath(const std::filesystem::path& path);

} // namespace Dark
