#pragma once

#include <filesystem>
#include <string>
#include <string_view>

// Scene names and sidecar file names in scene files are UTF-8. Older builds took them from
// path::string(), the ANSI code page on Windows; the JSON writer stored each byte that was not
// valid UTF-8 as U+FFFD, so such a name no longer matches the sidecar files that build wrote (those
// were named correctly). These read the old text back.

namespace Dark
{
    // The scene's name: storedName, or the scene file's stem when storedName is empty or holds U+FFFD.
    std::string sceneNameFor(std::string_view storedName, const std::filesystem::path& scenePath);

    // The sidecar named `file` next to scenePath (an absolute file is used as is). When that file
    // does not exist and `file` begins with a storedName that holds U+FFFD, the same name with the
    // scene file's stem in place of storedName is used if it exists.
    std::filesystem::path sceneSidecarPath(const std::filesystem::path& scenePath, std::string_view file, std::string_view storedName);

    // The name a later save should store for a sidecar that sceneSidecarPath opened: UTF-8, relative
    // to the scene directory when the file is under it, otherwise the UTF-8 absolute path. A repaired
    // sidecar (the stem file the old build wrote) is stored under that stem, so the next save updates
    // that file and later loads do not depend on damaged text.
    std::string sceneSidecarStoredName(const std::filesystem::path& scenePath, const std::filesystem::path& resolved);

} // namespace Dark
