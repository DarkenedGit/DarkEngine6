#include <gtest/gtest.h>

#include "Ui/RmlPaths.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>

using namespace Dark::Ui;
namespace fs = std::filesystem;

namespace
{
    struct TempTree
    {
        fs::path base;
        fs::path root;
        fs::path outside;

        explicit TempTree(const char* name) : base(fs::temp_directory_path() / name), root(base / "content"), outside(base / "outside")
        {
            std::error_code ec;
            fs::remove_all(base, ec);
            fs::create_directories(root / "ui" / "menus", ec);
            fs::create_directories(outside, ec);
            write(root / "ui" / "menus" / "main.rml", "<rml/>");
            write(outside / "secret.txt", "secret");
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
    };

#ifdef _WIN32
    // mklink /J needs no privilege. Wide _wsystem so non-ASCII temp paths survive.
    bool makeJunction(const fs::path& link, const fs::path& target)
    {
        const std::wstring command = L"mklink /J \"" + link.wstring() + L"\" \"" + target.wstring() + L"\" >NUL 2>&1";
        if (_wsystem(command.c_str()) != 0)
            return false;
        std::error_code ec;
        return fs::is_directory(link, ec) && !ec;
    }
#endif
} // namespace

TEST(RmlPaths, RootedAndDrivePathsAreNotContentPaths)
{
    for (const char* p : { "/etc/passwd", "\\Windows\\win.ini", "\\\\server\\share\\x.png", "C:/Windows/win.ini", "c:\\x.rcss", "C:win.ini", "ui/a.rml:stream" })
        EXPECT_TRUE(isRootedOrDrivePath(p)) << p;
    for (const char* p : { "ui/menus/main.rml", "fonts/Barlow-Regular.ttf", "../hud/x.rcss", "" })
        EXPECT_FALSE(isRootedOrDrivePath(p)) << p;
}

TEST(RmlPaths, JoinRefusesRootedPathsAndClampsDotDot)
{
    EXPECT_EQ(joinRmlPath("ui/menus/main.rml", "/etc/passwd"), "");
    EXPECT_EQ(joinRmlPath("ui/menus/main.rml", "C:/Windows/win.ini"), "");
    EXPECT_EQ(joinRmlPath("ui/menus/main.rml", "\\\\server\\share\\x.png"), "");
    EXPECT_EQ(joinRmlPath("ui/menus/main.rml", "../hud/x.rcss"), "ui/hud/x.rcss");
    EXPECT_EQ(joinRmlPath("ui/menus/main.rml", "../../../../x.png"), "x.png");
    EXPECT_EQ(joinRmlPath("ui\\menus\\main.rml", ".\\icons\\a.png"), "ui/menus/icons/a.png");
    EXPECT_EQ(joinRmlPath("", "ui/a.rml"), "ui/a.rml");
}

TEST(RmlPaths, ResolveFindsContentFiles)
{
    const TempTree t("de6_rml_find");
    const fs::path found = resolveConfinedFile("ui/menus/main.rml", { t.root });
    ASSERT_FALSE(found.empty());
    EXPECT_EQ(found, fs::canonical(t.root / "ui" / "menus" / "main.rml"));
    EXPECT_FALSE(resolveConfinedFile("ui\\menus\\.\\main.rml", { t.root }).empty());
    EXPECT_TRUE(resolveConfinedFile("ui/menus/missing.rml", { t.root }).empty());
}

TEST(RmlPaths, ResolveRefusesPathsOutsideTheRoots)
{
    const TempTree t("de6_rml_escape");
    EXPECT_TRUE(resolveConfinedFile((t.outside / "secret.txt").string(), { t.root }).empty()) << "absolute path";
    EXPECT_TRUE(resolveConfinedFile("../outside/secret.txt", { t.root }).empty()) << "dot-dot";
    EXPECT_TRUE(resolveConfinedFile("/outside/secret.txt", { t.base }).empty()) << "rooted";
}

TEST(RmlPaths, ResolveRefusesLinksThatLeaveTheRoot)
{
    const TempTree  t("de6_rml_link");
    const fs::path  link = t.root / "ui" / "escape";
    std::error_code ec;
    fs::create_directory_symlink(t.outside, link, ec);
    bool linked = !ec;
#ifdef _WIN32
    // Symlinks need SeCreateSymbolicLinkPrivilege; a junction does not, and is the usual escape.
    if (!linked)
        linked = makeJunction(link, t.outside);
#endif
    if (!linked)
        GTEST_SKIP() << "cannot create a directory symlink or junction here: " << ec.message();
    ASSERT_TRUE(fs::is_regular_file(link / "secret.txt", ec)) << "the link must reach the outside file";
    EXPECT_TRUE(resolveConfinedFile("ui/escape/secret.txt", { t.root }).empty());
}

TEST(RmlPaths, ResolveRefusesInvalidUtf8WithoutThrowing)
{
    const TempTree t("de6_rml_utf8");
    // Valid UTF-8 (U+00E9) still resolves.
    const std::string cafe = "ui/caf\xC3\xA9.rml";
    TempTree::write(t.root / fs::path(std::u8string(reinterpret_cast<const char8_t*>(cafe.data()), cafe.size())), "<rml/>");
    EXPECT_FALSE(resolveConfinedFile(cafe, { t.root }).empty());

    // A lone 0xFF byte, an overlong '/', and a UTF-16 surrogate are refused. MSVC's path(u8string)
    // throws on them, which with exceptions off ends the process.
    const char* const bads[] = { "ui/caf\xFF.rml", "ui/\xC0\xAFx.rml", "ui/\xED\xA0\x80.rml", "ui/caf\xC3" };
    for (const char* bad : bads)
        EXPECT_TRUE(resolveConfinedFile(bad, { t.root }).empty()) << "bad UTF-8 must be refused";
#ifndef _WIN32
    // POSIX names are bytes, so these names can exist on disk; they must still be refused.
    for (const char* bad : bads)
    {
        TempTree::write(t.root / bad, "<rml/>");
        EXPECT_TRUE(resolveConfinedFile(bad, { t.root }).empty()) << "bad UTF-8 on disk must be refused";
    }
#endif
}

TEST(RmlPaths, ResolveRefusesOversizeFiles)
{
    const TempTree t("de6_rml_size");
    TempTree::write(t.root / "ui" / "big.png", std::string(100, 'x'));
    EXPECT_TRUE(resolveConfinedFile("ui/big.png", { t.root }, 99).empty());
    EXPECT_FALSE(resolveConfinedFile("ui/big.png", { t.root }, 100).empty());

    std::error_code ec;
    fs::resize_file(t.root / "ui" / "big.png", kRmlMaxFileBytes + 1, ec); // sparse
    ASSERT_FALSE(ec) << ec.message();
    EXPECT_TRUE(resolveConfinedFile("ui/big.png", { t.root }).empty());
}

TEST(RmlPaths, FirstRootWins)
{
    const TempTree first("de6_rml_first");
    const TempTree second("de6_rml_second");
    EXPECT_EQ(resolveConfinedFile("ui/menus/main.rml", { first.root, second.root }), fs::canonical(first.root / "ui" / "menus" / "main.rml"));
    EXPECT_EQ(resolveConfinedFile("ui/menus/main.rml", { fs::path(), second.root }), fs::canonical(second.root / "ui" / "menus" / "main.rml"));
}
