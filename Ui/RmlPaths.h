#pragma once

#include "Core/ConfinedPath.h"

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

// Path policy for the RmlUi file and texture interfaces. No RmlUi or D3D12 dependency.
// Confinement itself is Core/ConfinedPath.
namespace Dark::Ui
{
    // RML, RCSS, fonts and images are read whole; anything larger is refused before the read.
    inline constexpr uint64_t kRmlMaxFileBytes = 32ull * 1024ull * 1024ull;

    using Dark::isRootedOrDrivePath;
    using Dark::normalizeContentPath;

    // RmlUi JoinPath: path relative to the document's folder, normalized. A rooted or drive path
    // gives "", which no resolver accepts.
    std::string joinRmlPath(std::string_view documentPath, std::string_view path);

    // Dark::resolveConfinedFile with the RmlUi size cap. path is UTF-8.
    inline std::filesystem::path resolveConfinedFile(std::string_view path, const std::vector<std::filesystem::path>& roots, uint64_t maxBytes = kRmlMaxFileBytes)
    {
        return Dark::resolveConfinedFile(path, roots, maxBytes);
    }
} // namespace Dark::Ui
