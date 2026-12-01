#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

// Path policy for the RmlUi file and texture interfaces. No RmlUi or D3D12 dependency.
namespace Dark::Ui
{
    // RML, RCSS, fonts and images are read whole; anything larger is refused before the read.
    inline constexpr uint64_t kRmlMaxFileBytes = 32ull * 1024ull * 1024ull;

    // True for anything that is not a plain content-relative path: "/x", "\x", "\\server\x",
    // "C:/x", drive-relative "C:x", and any ':' (also alternate data streams, "file:stream").
    bool isRootedOrDrivePath(std::string_view path);

    // '/' separators; drops empty and "." segments; ".." pops a segment and stops at the top.
    std::string normalizeContentPath(std::string_view path);

    // RmlUi JoinPath: path relative to the document's folder, normalized. A rooted or drive path
    // gives "", which no resolver accepts.
    std::string joinRmlPath(std::string_view documentPath, std::string_view path);

    // First regular file at roots[i] / path that, after resolving links, is still inside roots[i]
    // and is at most maxBytes. path is UTF-8. Empty for rooted or drive paths, invalid UTF-8,
    // escapes, missing or oversize files.
    std::filesystem::path resolveConfinedFile(std::string_view path, const std::vector<std::filesystem::path>& roots, uint64_t maxBytes = kRmlMaxFileBytes);
} // namespace Dark::Ui
