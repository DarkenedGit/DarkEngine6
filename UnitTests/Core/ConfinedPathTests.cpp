#include <gtest/gtest.h>

#include "Core/ConfinedPath.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>

using namespace Dark;
namespace fs = std::filesystem;

namespace
{
    struct TempTree
    {
        fs::path base;
        fs::path root;
        fs::path outside;

        explicit TempTree(const char* name) :
            base(fs::temp_directory_path() / name),
            root(base / "content"),
            outside(base / "outside")
        {
            std::error_code ec;
            fs::remove_all(base, ec);
            fs::create_directories(root / "data" / "sub", ec);
            fs::create_directories(outside, ec);
            write(root / "data" / "a.json", "{}");
            write(base / "beside.json", "{}");
            write(outside / "secret.json", "{}");
        }
        ~TempTree()
        {
            std::error_code ec;
            fs::remove_all(base, ec);
        }
        static void write(const fs::path& path, const std::string& text)
        {
            std::ofstream out(path, std::ios::binary | std::ios::trunc);
            out << text;
        }
        // Directory link root/data/escape -> outside. False when this machine cannot make one.
        bool linkOutside(std::string& why) const
        {
            const fs::path  link = root / "data" / "escape";
            std::error_code ec;
            fs::create_directory_symlink(outside, link, ec);
            bool linked = !ec;
#ifdef _WIN32
            // Symlinks need SeCreateSymbolicLinkPrivilege; a junction does not, and is the usual escape.
            if (!linked)
            {
                const std::wstring command = L"mklink /J \"" + link.wstring() + L"\" \"" + outside.wstring() + L"\" >NUL 2>&1";
                linked                     = _wsystem(command.c_str()) == 0 && fs::is_directory(link, ec) && !ec;
            }
#endif
            why = ec.message();
            return linked;
        }
    };
} // namespace

TEST(ConfinedPath, Utf8IsStrict)
{
    EXPECT_TRUE(isValidUtf8("plain/ascii.json"));
    EXPECT_TRUE(isValidUtf8("caf\xC3\xA9"));
    EXPECT_TRUE(isValidUtf8("\xF0\x9F\x98\x80"));
    for (const char* bad : { "caf\xFF", "\xC0\xAF", "\xE0\x80\xAF", "\xED\xA0\x80", "\xF4\x90\x80\x80", "caf\xC3", "\x80" })
    {
        EXPECT_FALSE(isValidUtf8(bad)) << bad;
        fs::path p;
        EXPECT_FALSE(pathFromUtf8(bad, p));
    }
}

TEST(ConfinedPath, PlainRelativePaths)
{
    for (const char* ok : { "a.json", "data/a.json", "data/./a.json", "data\\a.json" })
        EXPECT_TRUE(isPlainRelativePath(ok)) << ok;
    for (const char* bad : { "", "/etc/passwd", "../a.json", "data/../a.json", "data/..", "a.json:stream", "C:x.json", "C:/x.json" })
        EXPECT_FALSE(isPlainRelativePath(bad)) << bad;
#ifdef _WIN32
    for (const char* bad : { "\\x.json", "\\\\server\\share\\x.json", "data\\..\\..\\x.json" })
        EXPECT_FALSE(isPlainRelativePath(bad)) << bad;
#endif
    EXPECT_TRUE(pathHasDotDot("a/../b"));
    EXPECT_FALSE(pathHasDotDot("a/..b/c"));
}

TEST(ConfinedPath, BelowRootIsPartByPart)
{
    EXPECT_TRUE(pathBelowRoot("/game/content/a.json", "/game/content"));
    EXPECT_TRUE(pathBelowRoot("/game/content/a.json", "/game/content/"));
    EXPECT_FALSE(pathBelowRoot("/game/content", "/game/content")) << "the root is not below itself";
    EXPECT_FALSE(pathBelowRoot("/game/content/", "/game/content"));
    EXPECT_FALSE(pathBelowRoot("/game/contentx/a.json", "/game/content")) << "a name prefix is not a folder";
    EXPECT_FALSE(pathBelowRoot("/game/a.json", "/game/content"));
    EXPECT_FALSE(pathBelowRoot("/game/a.json", ""));
    EXPECT_FALSE(pathBelowRoot("/Game/Content/a.json", "/game/content"));
    EXPECT_TRUE(pathBelowRoot("/Game/Content/a.json", "/game/content", PathCase::AsciiFold));
}

TEST(ConfinedPath, FoldedKeysMatchOnFolderBoundaries)
{
    std::string rest;
    EXPECT_TRUE(foldedKeyBelow("c:/game/content/a.json", "c:/game/content", &rest));
    EXPECT_EQ(rest, "a.json");
    EXPECT_TRUE(foldedKeyBelow("c:/game/content/a.json", "c:/game/content/", &rest));
    EXPECT_EQ(rest, "a.json");
    EXPECT_FALSE(foldedKeyBelow("c:/game/contentx/a.json", "c:/game/content"));
    EXPECT_FALSE(foldedKeyBelow("c:/game/content/", "c:/game/content"));
    EXPECT_FALSE(foldedKeyBelow("c:/game/content", "c:/game/content"));
    EXPECT_FALSE(foldedKeyBelow("", "c:/game"));
    EXPECT_FALSE(foldedKeyBelow("c:/game/a", ""));
}


TEST(ConfinedPath, FoldedPathKeyIsUtf8AndFoldsAscii)
{
    const fs::path  base = fs::temp_directory_path() / "de6_fold_key";
    std::error_code ec;
    fs::remove_all(base, ec);
    const std::string cafeBytes = "Caf" "\xc3\xa9";
    const fs::path    dir =
        base / fs::path(std::u8string(reinterpret_cast<const char8_t*>(cafeBytes.data()), cafeBytes.size()));
    fs::create_directories(dir, ec);
    ASSERT_TRUE(fs::is_directory(dir, ec)) << "need a UTF-8 directory name";
    TempTree::write(dir / "A.PNG", "x");
    const std::string key    = foldedPathKey(dir / "A.PNG");
    const std::string needle = "caf" "\xc3\xa9" "/a.png";
    EXPECT_NE(key.find(needle), std::string::npos) << key;
    EXPECT_EQ(key.find('A'), std::string::npos) << "ASCII letters are folded";
    EXPECT_EQ(key.find('\\'), std::string::npos) << "generic separators";
    fs::remove_all(base, ec);
}

TEST(ConfinedPath, FindsTheFirstConfinedFile)
{
    const TempTree     first("de6_confine_first");
    const TempTree     second("de6_confine_second");
    const ConfinedFile hit = findConfinedFile("data/a.json", { fs::path(), first.root, second.root });
    ASSERT_TRUE(hit.found());
    EXPECT_EQ(hit.rootIndex, 1u);
    EXPECT_EQ(hit.path, first.root / "data/a.json");
    EXPECT_EQ(hit.canonical, fs::canonical(first.root / "data" / "a.json"));
    EXPECT_FALSE(findConfinedFile("data/missing.json", { first.root }).found());
    EXPECT_FALSE(findConfinedFile("data/sub", { first.root }).found()) << "a folder is not a regular file";
    EXPECT_TRUE(findConfinedFile("data/sub", { first.root }, kNoFileSizeCap, ConfinedKind::AnyEntry).found());
}

TEST(ConfinedPath, RefusesLexicalEscapes)
{
    const TempTree t("de6_confine_lexical");
    ASSERT_TRUE(fs::is_regular_file(t.root / ".." / "beside.json"));
    EXPECT_FALSE(findConfinedFile("../beside.json", { t.root }).found());
    EXPECT_FALSE(findConfinedFile("data/../../beside.json", { t.root }).found());
    EXPECT_FALSE(findConfinedFile(t.base / "beside.json", { t.root }).found()) << "absolute";
    EXPECT_FALSE(findConfinedFile("data/a.json:stream", { t.root }).found());
    EXPECT_TRUE(resolveConfinedFile("../beside.json", { t.root }).empty()) << "the text form clamps '..' at the top";
}

TEST(ConfinedPath, RefusesLinksThatLeaveTheRoot)
{
    const TempTree t("de6_confine_link");
    std::string    why;
    if (!t.linkOutside(why))
        GTEST_SKIP() << "cannot create a directory symlink or junction here: " << why;
    std::error_code ec;
    ASSERT_TRUE(fs::is_regular_file(t.root / "data" / "escape" / "secret.json", ec)) << "the link must reach the outside file";
    const ConfinedFile file = findConfinedFile("data/escape/secret.json", { t.root });
    EXPECT_FALSE(file.found());
    EXPECT_TRUE(file.escaped);
    EXPECT_FALSE(findConfinedFile("data/escape", { t.root }, kNoFileSizeCap, ConfinedKind::AnyEntry).found()) << "the link folder itself";
    // A later root that holds the same path in place still answers.
    const TempTree other("de6_confine_link_other");
    fs::create_directories(other.root / "data" / "escape", ec);
    TempTree::write(other.root / "data" / "escape" / "secret.json", "{}");
    const ConfinedFile later = findConfinedFile("data/escape/secret.json", { t.root, other.root });
    ASSERT_TRUE(later.found());
    EXPECT_EQ(later.rootIndex, 1u);
    EXPECT_TRUE(later.escaped);
}

TEST(ConfinedPath, OversizeEndsTheSearch)
{
    const TempTree first("de6_confine_big");
    const TempTree second("de6_confine_small");
    TempTree::write(first.root / "data" / "big.json", std::string(100, 'x'));
    TempTree::write(second.root / "data" / "big.json", "{}");
    const ConfinedFile big = findConfinedFile("data/big.json", { first.root, second.root }, 99);
    EXPECT_FALSE(big.found()) << "a later root must not shadow a refused file";
    EXPECT_TRUE(big.oversize);
    EXPECT_TRUE(findConfinedFile("data/big.json", { first.root, second.root }, 100).found());
    EXPECT_TRUE(findConfinedFile("data/sub", { first.root }, 1, ConfinedKind::AnyEntry).found()) << "the cap is for files";
}

TEST(ConfinedPath, CanonicalBelowRootResolvesLinks)
{
    const TempTree t("de6_confine_canon");
    EXPECT_TRUE(canonicalBelowRoot(t.root / "data" / "a.json", t.root));
    EXPECT_TRUE(canonicalBelowRoot(t.root / "data" / "new.json", t.root)) << "missing tail parts are lexical";
    EXPECT_FALSE(canonicalBelowRoot(t.root / ".." / "beside.json", t.root));
    std::string why;
    if (!t.linkOutside(why))
        GTEST_SKIP() << "cannot create a directory symlink or junction here: " << why;
    EXPECT_FALSE(canonicalBelowRoot(t.root / "data" / "escape" / "secret.json", t.root));
}
