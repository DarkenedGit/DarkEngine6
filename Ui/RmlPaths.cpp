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

        // Strict UTF-8 to code points: no overlongs, surrogates or values past U+10FFFF.
        bool decodeUtf8(std::string_view text, std::u32string& out)
        {
            out.clear();
            for (size_t i = 0; i < text.size();)
            {
                const unsigned char c = static_cast<unsigned char>(text[i]);
                size_t              n = 0;
                char32_t            cp = 0;
                if (c < 0x80)
                    cp = c;
                else if ((c & 0xE0) == 0xC0)
                {
                    n  = 1;
                    cp = c & 0x1Fu;
                }
                else if ((c & 0xF0) == 0xE0)
                {
                    n  = 2;
                    cp = c & 0x0Fu;
                }
                else if ((c & 0xF8) == 0xF0)
                {
                    n  = 3;
                    cp = c & 0x07u;
                }
                else
                    return false;
                if (i + n >= text.size() && n != 0)
                    return false;
                for (size_t k = 1; k <= n; ++k)
                {
                    const unsigned char t = static_cast<unsigned char>(text[i + k]);
                    if ((t & 0xC0) != 0x80)
                        return false;
                    cp = (cp << 6) | (t & 0x3Fu);
                }
                static constexpr char32_t kMin[] = { 0, 0x80, 0x800, 0x10000 };
                if (cp < kMin[n] || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF))
                    return false;
                out.push_back(cp);
                i += n + 1;
            }
            return true;
        }

        // RmlUi hands over raw bytes. path(std::u8string) on MSVC throws std::system_error on bad
        // UTF-8, which with exceptions off ends the process, so the path is built from UTF-16
        // (Windows) or the validated bytes (elsewhere) and bad input is refused.
        bool pathFromUtf8(std::string_view text, std::filesystem::path& out)
        {
            std::u32string points;
            if (!decodeUtf8(text, points))
                return false;
#ifdef _WIN32
            std::wstring wide;
            wide.reserve(points.size());
            for (const char32_t cp : points)
            {
                if (cp < 0x10000)
                    wide.push_back(static_cast<wchar_t>(cp));
                else
                {
                    wide.push_back(static_cast<wchar_t>(0xD800 + ((cp - 0x10000) >> 10)));
                    wide.push_back(static_cast<wchar_t>(0xDC00 + ((cp - 0x10000) & 0x3FF)));
                }
            }
            out = std::filesystem::path(wide);
#else
            out = std::filesystem::path(std::string(text));
#endif
            return true;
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
        fs::path rel;
        if (!pathFromUtf8(relative, rel))
            return {};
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
