#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

// Confinement for every resolver that turns a path from data (content JSON, RmlUi, scene files)
// into a file under a content root or mount. No dependency outside the standard library.
namespace Dark
{
    inline constexpr uint64_t kNoFileSizeCap = UINT64_MAX;

    // Strict UTF-8: no overlongs, surrogates or values past U+10FFFF.
    bool isValidUtf8(std::string_view text);

    // path(std::u8string) on MSVC throws std::system_error on bad UTF-8, which with exceptions off
    // ends the process, so bad input is refused here. Windows builds the path from UTF-16.
    bool pathFromUtf8(std::string_view text, std::filesystem::path& out);

    // Text form. True for "/x", "\x", "\\server\x", "C:/x", drive-relative "C:x", and any ':'
    // (also alternate data streams, "file:stream").
    // UTF-8 text of a path with '/' separators, for keys, ids and log text. On Windows it encodes
    // generic_wstring() itself: an unpaired UTF-16 surrogate (NTFS allows one in a file name) becomes
    // U+FFFD, where path::generic_u8string() throws std::system_error on MSVC and ends the process
    // with exceptions off. Elsewhere the native bytes. Same result as pathUtf8.
    std::string genericUtf8Text(const std::filesystem::path& path);

    bool isRootedOrDrivePath(std::string_view path);

    // '/' separators; drops empty and "." segments; ".." pops a segment and stops at the top.
    std::string normalizeContentPath(std::string_view path);

    bool pathHasDotDot(const std::filesystem::path& path);

    // Path form. Not empty, no root name or root directory, no ".." part and no ':' in any part.
    bool isPlainRelativePath(const std::filesystem::path& path);

    // AsciiFold compares A-Z as a-z and nothing else.
    enum class PathCase
    {
        Exact,
        AsciiFold,
    };

    // Part by part, file strictly below root (root itself is not below root). A trailing
    // separator on root is ignored. Lexical: pass canonical paths.
    bool pathBelowRoot(const std::filesystem::path& file, const std::filesystem::path& root, PathCase pathCase = PathCase::Exact);

    // weakly_canonical of both (links resolved for the parts that exist), then pathBelowRoot.
    // False when either cannot be resolved.
    bool canonicalBelowRoot(const std::filesystem::path& path, const std::filesystem::path& root, PathCase pathCase = PathCase::Exact);

    // absolute, weakly_canonical, generic UTF-8, A-Z lowered. Cache keys and mount prefixes.
    // Uses genericUtf8Text so a non-ACP Windows filename or an unpaired surrogate cannot throw,
    // and a DBCS trail byte is not folded as A-Z.
    std::string foldedPathKey(const std::filesystem::path& path);

    // rootKey plus '/' is a prefix of fileKey and fileKey is longer. *rest gets the text after it.
    bool foldedKeyBelow(std::string_view fileKey, std::string_view rootKey, std::string* rest = nullptr);

    enum class ConfinedKind
    {
        RegularFile,
        AnyEntry, // files and directories; the size cap applies to regular files only
    };

    struct ConfinedFile
    {
        std::filesystem::path path;      // roots[rootIndex] / relative, as joined
        std::filesystem::path canonical; // path with links resolved
        size_t                rootIndex = 0;
        bool                  escaped   = false; // some candidate existed but resolved outside its root
        bool                  oversize  = false; // the first in-root match was over the cap; the search stopped

        bool found() const
        {
            return !canonical.empty();
        }
    };

    // First entry at roots[i] / relative that, after resolving links, is still below roots[i],
    // and for a regular file is at most maxBytes. relative must pass isPlainRelativePath. An
    // oversize match ends the search: a later root never shadows a refused file.
    ConfinedFile findConfinedFile(const std::filesystem::path& relative, const std::vector<std::filesystem::path>& roots, uint64_t maxBytes = kNoFileSizeCap,
                                  ConfinedKind kind = ConfinedKind::RegularFile);

    // UTF-8 text form for paths handed over as bytes (RmlUi). Refuses rooted or drive text and
    // invalid UTF-8, normalizes with normalizeContentPath, then findConfinedFile. Canonical path.
    std::filesystem::path resolveConfinedFile(std::string_view path, const std::vector<std::filesystem::path>& roots, uint64_t maxBytes = kNoFileSizeCap);
} // namespace Dark
