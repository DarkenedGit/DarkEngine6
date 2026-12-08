#include "Core/ConfinedPath.h"

namespace Dark
{
    namespace
    {
        // Strict UTF-8 to code points: no overlongs, surrogates or values past U+10FFFF.
        bool decodeUtf8(std::string_view text, std::u32string* out)
        {
            if (out)
                out->clear();
            for (size_t i = 0; i < text.size();)
            {
                const unsigned char c  = static_cast<unsigned char>(text[i]);
                size_t              n  = 0;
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
                if (out)
                    out->push_back(cp);
                i += n + 1;
            }
            return true;
        }

        template <typename Char> Char foldAscii(Char c)
        {
            return (c >= Char('A') && c <= Char('Z')) ? static_cast<Char>(c - Char('A') + Char('a')) : c;
        }

        bool samePart(const std::filesystem::path& a, const std::filesystem::path& b, PathCase pathCase)
        {
            if (pathCase == PathCase::Exact)
                return a == b;
            const auto& x = a.native();
            const auto& y = b.native();
            if (x.size() != y.size())
                return false;
            for (size_t i = 0; i < x.size(); ++i)
            {
                if (foldAscii(x[i]) != foldAscii(y[i]))
                    return false;
            }
            return true;
        }
    } // namespace

    bool isValidUtf8(std::string_view text)
    {
        return decodeUtf8(text, nullptr);
    }

    bool pathFromUtf8(std::string_view text, std::filesystem::path& out)
    {
        std::u32string points;
        if (!decodeUtf8(text, &points))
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

    std::string genericUtf8Text(const std::filesystem::path& path)
    {
#ifdef _WIN32
        const std::wstring wide = path.generic_wstring();
        std::string        out;
        out.reserve(wide.size());
        for (size_t i = 0; i < wide.size(); ++i)
        {
            char32_t cp = static_cast<char32_t>(static_cast<uint16_t>(wide[i]));
            if (cp >= 0xD800 && cp <= 0xDBFF)
            {
                const char32_t low = i + 1 < wide.size() ? static_cast<char32_t>(static_cast<uint16_t>(wide[i + 1])) : 0;
                if (low >= 0xDC00 && low <= 0xDFFF)
                {
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
                    ++i;
                }
                else
                    cp = 0xFFFD;
            }
            else if (cp >= 0xDC00 && cp <= 0xDFFF)
                cp = 0xFFFD;

            if (cp < 0x80)
                out.push_back(static_cast<char>(cp));
            else if (cp < 0x800)
            {
                out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
                out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
            }
            else if (cp < 0x10000)
            {
                out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
                out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
                out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
            }
            else
            {
                out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
                out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
                out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
                out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
            }
        }
        return out;
#else
        const std::u8string u8 = path.generic_u8string();
        return std::string(u8.begin(), u8.end());
#endif
    }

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

    bool pathHasDotDot(const std::filesystem::path& path)
    {
        for (const std::filesystem::path& part : path)
        {
            if (part == "..")
                return true;
        }
        return false;
    }

    bool isPlainRelativePath(const std::filesystem::path& path)
    {
        if (path.empty() || path.has_root_name() || path.has_root_directory() || path.is_absolute())
            return false;
        for (const std::filesystem::path& part : path)
        {
            if (part == "..")
                return false;
            for (const auto c : part.native())
            {
                if (c == ':')
                    return false;
            }
        }
        return true;
    }

    bool pathBelowRoot(const std::filesystem::path& file, const std::filesystem::path& root, PathCase pathCase)
    {
        if (root.empty())
            return false;
        auto f = file.begin();
        for (auto r = root.begin(); r != root.end(); ++r)
        {
            if (r->empty())
                continue; // trailing separator
            if (f == file.end() || !samePart(*f, *r, pathCase))
                return false;
            ++f;
        }
        // A trailing separator on file is an empty part, not a child.
        for (; f != file.end(); ++f)
        {
            if (!f->empty())
                return true;
        }
        return false;
    }

    bool canonicalBelowRoot(const std::filesystem::path& path, const std::filesystem::path& root, PathCase pathCase)
    {
        if (path.empty() || root.empty())
            return false;
        std::error_code             ec;
        const std::filesystem::path realRoot = std::filesystem::weakly_canonical(root, ec);
        if (ec)
            return false;
        const std::filesystem::path realPath = std::filesystem::weakly_canonical(path, ec);
        if (ec)
            return false;
        return pathBelowRoot(realPath, realRoot, pathCase);
    }

    std::string foldedPathKey(const std::filesystem::path& path)
    {
        if (path.empty())
            return {};

        std::error_code       ec;
        std::filesystem::path abs = std::filesystem::absolute(path, ec);
        if (ec)
            abs = path;

        std::filesystem::path canonical = std::filesystem::weakly_canonical(abs, ec);
        if (ec)
            canonical = abs;

        // generic_string() on MSVC converts UTF-16 through the ANSI code page and throws
        // std::system_error when a character does not fit; nothing catches that. A DBCS
        // trail byte folded as A-Z would also change the mount-prefix key.
        std::string s = genericUtf8Text(canonical);
        for (char& c : s)
            c = foldAscii(c);
        return s;
    }

    bool foldedKeyBelow(std::string_view fileKey, std::string_view rootKey, std::string* rest)
    {
        if (fileKey.empty() || rootKey.empty())
            return false;
        const size_t prefix = rootKey.back() == '/' ? rootKey.size() : rootKey.size() + 1;
        if (fileKey.size() <= prefix || fileKey.compare(0, rootKey.size(), rootKey) != 0 || fileKey[prefix - 1] != '/')
            return false;
        if (rest)
            rest->assign(fileKey.substr(prefix));
        return true;
    }

    ConfinedFile findConfinedFile(const std::filesystem::path& relative, const std::vector<std::filesystem::path>& roots, uint64_t maxBytes, ConfinedKind kind)
    {
        namespace fs = std::filesystem;
        ConfinedFile out;
        if (!isPlainRelativePath(relative))
            return out;
        for (size_t i = 0; i < roots.size(); ++i)
        {
            const fs::path& root = roots[i];
            if (root.empty())
                continue;
            std::error_code       ec;
            const fs::path        candidate = root / relative;
            const fs::file_status status    = fs::status(candidate, ec);
            if (ec || !fs::exists(status))
                continue;
            const bool regular = fs::is_regular_file(status);
            if (kind == ConfinedKind::RegularFile && !regular)
                continue;
            const fs::path realRoot = fs::weakly_canonical(root, ec);
            if (ec)
                continue;
            const fs::path realFile = fs::canonical(candidate, ec);
            if (ec)
                continue;
            if (!pathBelowRoot(realFile, realRoot))
            {
                out.escaped = true;
                continue;
            }
            if (regular && maxBytes != kNoFileSizeCap)
            {
                const uintmax_t size = fs::file_size(realFile, ec);
                if (ec || size > maxBytes)
                {
                    out.oversize = true;
                    return out;
                }
            }
            out.path      = candidate;
            out.canonical = realFile;
            out.rootIndex = i;
            return out;
        }
        return out;
    }

    std::filesystem::path resolveConfinedFile(std::string_view path, const std::vector<std::filesystem::path>& roots, uint64_t maxBytes)
    {
        if (path.empty() || isRootedOrDrivePath(path))
            return {};
        const std::string relative = normalizeContentPath(path);
        if (relative.empty())
            return {};
        std::filesystem::path rel;
        if (!pathFromUtf8(relative, rel))
            return {};
        return findConfinedFile(rel, roots, maxBytes).canonical;
    }
} // namespace Dark
