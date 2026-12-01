#include "Ui/RmlPaths.h"

namespace Dark::Ui
{
    namespace
    {
        bool insideRoot(const std::filesystem::path& file, const std::filesystem::path& root)
        {
            auto f = file.begin();
            for (auto r = root.begin(); r != root.end(); ++r, ++f)
            {
                if (r->empty())
                    continue; // trailing separator
                if (f == file.end() || *f != *r)
                    return false;
            }
            return f != file.end();
        }
    } // namespace

    bool isRootedOrDrivePath(std::string_view path)
    {
        if (path.empty())
            return false;
        if (path[0] == '/' || path[0] == '\\')
            return true;
        return path.find(':') != std::string_view::npos;
    }

    std::string normalizeContentPath(std::string_view path)
    {
        std::vector<std::string_view> parts;
        size_t                        start = 0;
        for (size_t i = 0; i <= path.size(); ++i)
        {
            if (i != path.size() && path[i] != '/' && path[i] != '\\')
                continue;
            const std::string_view piece = path.substr(start, i - start);
            start                        = i + 1;
            if (piece.empty() || piece == ".")
                continue;
            if (piece == "..")
            {
                if (!parts.empty())
                    parts.pop_back();
                continue;
            }
            parts.push_back(piece);
        }
        std::string out;
        for (size_t i = 0; i < parts.size(); ++i)
        {
            if (i != 0)
                out.push_back('/');
            out += parts[i];
        }
        return out;
    }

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

    std::filesystem::path resolveConfinedFile(std::string_view path, const std::vector<std::filesystem::path>& roots, uint64_t maxBytes)
    {
        namespace fs = std::filesystem;
        if (path.empty() || isRootedOrDrivePath(path))
            return {};
        const std::string relative = normalizeContentPath(path);
        if (relative.empty())
            return {};
        const fs::path rel(std::u8string(reinterpret_cast<const char8_t*>(relative.data()), relative.size()));
        for (const fs::path& root : roots)
        {
            if (root.empty())
                continue;
            std::error_code ec;
            const fs::path  candidate = root / rel;
            if (!fs::is_regular_file(candidate, ec) || ec)
                continue;
            const fs::path realRoot = fs::weakly_canonical(root, ec);
            if (ec)
                continue;
            const fs::path realFile = fs::canonical(candidate, ec);
            if (ec || !insideRoot(realFile, realRoot))
                continue;
            const uintmax_t size = fs::file_size(realFile, ec);
            if (ec || size > maxBytes)
                return {};
            return realFile;
        }
        return {};
    }
} // namespace Dark::Ui
