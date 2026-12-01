#pragma once

#include <cstdint>
#include <filesystem>
#include <string_view>

namespace Dark
{
    enum class AtomicWriteResult : uint8_t
    {
        Ok = 0,
        PathInvalid, // empty path, or the parent, target or temp is a reparse point
        OpenFailed,
        WriteFailed,
        FlushFailed,
        RenameFailed
    };

    // Writes bytes to "<path>.tmp", flushes, then MoveFileExW(REPLACE_EXISTING | WRITE_THROUGH).
    // On any failure the previous file at path is untouched and the temp file is removed.
    AtomicWriteResult writeFileAtomic(const std::filesystem::path& path, std::string_view bytes);

    // True when the parent directory, path or "<path>.tmp" is a symlink or junction.
    // CreateFileW follows them, so CREATE_ALWAYS would truncate the link target.
    bool atomicPathHasReparsePoint(const std::filesystem::path& path);

} // namespace Dark
