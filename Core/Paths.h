#pragma once

#include <filesystem>

namespace Dark
{

    // Directory containing the running executable (not the process CWD).
    // Empty path if the OS query fails.
    std::filesystem::path executableDirectory();

    // Per-user data root: %LOCALAPPDATA%/DarkEngine6. Empty if LOCALAPPDATA is unset or empty.
    // Callers append their own subfolder (settings.json, cache, mods, Saves, ShaderCache).
    std::filesystem::path userDataDirectory();

    // Absolute form of path relative to CWD (or absolute as-is). Empty if invalid.
    std::filesystem::path absolutePath(const std::filesystem::path& path);

} // namespace Dark
