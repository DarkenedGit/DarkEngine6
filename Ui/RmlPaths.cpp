#include "Ui/RmlPaths.h"

namespace Dark::Ui
{
    std::string joinRmlPath(std::string_view documentPath, std::string_view path)
    {
        if (path.empty() || isRootedOrDrivePath(path))
            return {};
        std::string       combined;
        const std::size_t slash = documentPath.find_last_of("/\\");
        if (slash != std::string_view::npos && !isRootedOrDrivePath(documentPath))
            combined.assign(documentPath.substr(0, slash + 1));
        combined += path;
        return normalizeContentPath(combined);
    }
} // namespace Dark::Ui
