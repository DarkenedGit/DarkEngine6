#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

namespace Dark
{
    enum class AtomicWriteResult : uint8_t
    {
        Ok = 0,
        PathInvalid, // empty path, or the parent, target or temp is a symlink or junction
        OpenFailed,
        WriteFailed,
        FlushFailed,
        RenameFailed,
        DirectoryFailed // the parent directory could not be created
    };

    // Writes bytes to "<path>.tmp", flushes, then MoveFileExW(REPLACE_EXISTING | WRITE_THROUGH).
    // On any failure the previous file at path is untouched and the temp file is removed, and
    // errorOut (when given) gets the OS reason.
    AtomicWriteResult writeFileAtomic(const std::filesystem::path& path, std::string_view bytes, std::string* errorOut = nullptr);

    // Reparse tags that CreateFileW follows to another file or directory: symlinks
    // (IO_REPARSE_TAG_SYMLINK) and junctions (IO_REPARSE_TAG_MOUNT_POINT). Other tags, such as
    // OneDrive / Files-On-Demand placeholders, are written in place like ordinary files.
    constexpr bool atomicRefusesReparseTag(uint32_t tag)
    {
        return tag == 0xA000000Cu || tag == 0xA0000003u;
    }

    // True when the parent directory, path or "<path>.tmp" is any reparse point, placeholders
    // included. Saves use this stricter check (DESIGN-save-load.md); writeFileAtomic itself
    // refuses only the tags above.
    bool atomicPathHasReparsePoint(const std::filesystem::path& path);

} // namespace Dark
