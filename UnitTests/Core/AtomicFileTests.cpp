#include <gtest/gtest.h>

#include "Core/AtomicFile.h"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

using namespace Dark;

namespace
{
    std::filesystem::path atomicTestDir(const char* name)
    {
        std::error_code ec;
        auto dir = std::filesystem::temp_directory_path(ec) / name;
        std::filesystem::remove_all(dir, ec);
        return dir;
    }

    std::string readAll(const std::filesystem::path& path)
    {
        std::ifstream file(path, std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    }
} // namespace

TEST(AtomicFile, OnlySymlinksAndJunctionsAreRefusedReparseTags)
{
    EXPECT_TRUE(atomicRefusesReparseTag(0xA000000Cu)); // IO_REPARSE_TAG_SYMLINK
    EXPECT_TRUE(atomicRefusesReparseTag(0xA0000003u)); // IO_REPARSE_TAG_MOUNT_POINT (junction)
    EXPECT_FALSE(atomicRefusesReparseTag(0x9000001Au)); // IO_REPARSE_TAG_CLOUD_1 (OneDrive placeholder)
    EXPECT_FALSE(atomicRefusesReparseTag(0x9000601Au)); // IO_REPARSE_TAG_CLOUD_6
    EXPECT_FALSE(atomicRefusesReparseTag(0x80000013u)); // IO_REPARSE_TAG_DEDUP
    EXPECT_FALSE(atomicRefusesReparseTag(0x80000008u)); // IO_REPARSE_TAG_WIM
    EXPECT_FALSE(atomicRefusesReparseTag(0u));
}

TEST(AtomicFile, WritesAndReplaces)
{
    const auto dir  = atomicTestDir("darkengine6_atomic_write_ut");
    const auto path = dir / "nested" / "out.json";
    std::string err;
    ASSERT_EQ(writeFileAtomic(path, "first", &err), AtomicWriteResult::Ok) << err;
    EXPECT_EQ(readAll(path), "first");
    ASSERT_EQ(writeFileAtomic(path, "second", &err), AtomicWriteResult::Ok) << err;
    EXPECT_EQ(readAll(path), "second");
    std::filesystem::path tmp = path;
    tmp += ".tmp";
    EXPECT_FALSE(std::filesystem::exists(tmp));

    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

TEST(AtomicFile, StaleTempFileIsReplaced)
{
    const auto dir  = atomicTestDir("darkengine6_atomic_stale_ut");
    const auto path = dir / "out.json";
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    std::filesystem::path tmp = path;
    tmp += ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        out << "left over from a crash";
    }
    std::string err;
    ASSERT_EQ(writeFileAtomic(path, "fresh", &err), AtomicWriteResult::Ok) << err;
    EXPECT_EQ(readAll(path), "fresh");
    std::filesystem::remove_all(dir, ec);
}

TEST(AtomicFile, DirectoryFailureHasItsOwnResultAndReason)
{
    const auto blocker = atomicTestDir("darkengine6_atomic_blocker_ut");
    {
        std::ofstream out(blocker, std::ios::binary | std::ios::trunc);
        out << "x";
    }
    std::string err;
    EXPECT_EQ(writeFileAtomic(blocker / "sub" / "out.json", "data", &err), AtomicWriteResult::DirectoryFailed);
    EXPECT_FALSE(err.empty());
    std::error_code ec;
    std::filesystem::remove(blocker, ec);
}

TEST(AtomicFile, SymlinkTargetIsRefused)
{
    const auto dir = atomicTestDir("darkengine6_atomic_link_ut");
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    const auto victim = dir / "victim.txt";
    {
        std::ofstream out(victim, std::ios::binary | std::ios::trunc);
        out << "keep";
    }
    const auto link = dir / "link.json";
    std::filesystem::create_symlink(victim, link, ec);
    if (ec)
    {
        std::filesystem::remove_all(dir, ec);
        GTEST_SKIP() << "cannot create symlinks here";
    }
    EXPECT_EQ(writeFileAtomic(link, "overwrite"), AtomicWriteResult::PathInvalid);
    EXPECT_EQ(readAll(victim), "keep");
    std::filesystem::remove_all(dir, ec);
}
