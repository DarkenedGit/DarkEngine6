#include <gtest/gtest.h>

#include "Core/Paths.h"
#include "EnvRestore.h"

#include <filesystem>
#include <string>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

using Dark::userDataDirectory;

TEST(UserDataDirectory, AppendsProductFolderToLocalAppData)
{
    EnvRestore restore("LOCALAPPDATA");
    setEnv("LOCALAPPDATA", "C:/Users/Someone/AppData/Local");
    EXPECT_EQ(userDataDirectory(), std::filesystem::path("C:/Users/Someone/AppData/Local") / "DarkEngine6");
}

TEST(UserDataDirectory, UnsetOrEmptyGivesEmptyPath)
{
    EnvRestore restore("LOCALAPPDATA");
    setEnv("LOCALAPPDATA", "");
    EXPECT_TRUE(userDataDirectory().empty());
}

TEST(UserDataDirectory, KeepsValueLongerThanMaxPath)
{
    EnvRestore  restore("LOCALAPPDATA");
    std::string longDir = "C:/Users";
    while (longDir.size() < 600)
        longDir += "/segment_0123456789";
    setEnv("LOCALAPPDATA", longDir.c_str());
    EXPECT_EQ(userDataDirectory(), std::filesystem::path(longDir) / "DarkEngine6");
}

TEST(UserDataDirectory, AppNameSelectsTheFolder)
{
    EnvRestore env("LOCALAPPDATA");
    setEnv("LOCALAPPDATA", "C:/Users/Someone/AppData/Local");
    struct RestoreName
    {
        ~RestoreName()
        {
            Dark::setUserDataAppName(L"DarkEngine6");
        }
    } restore;
    const std::filesystem::path local("C:/Users/Someone/AppData/Local");
    EXPECT_EQ(Dark::userDataAppName(), L"DarkEngine6");
    EXPECT_EQ(userDataDirectory(), local / "DarkEngine6");
    EXPECT_TRUE(Dark::setUserDataAppName(L"Crisper"));
    EXPECT_EQ(userDataDirectory(), local / "Crisper");
    EXPECT_TRUE(Dark::setUserDataAppName(L"F2142"));
    EXPECT_EQ(userDataDirectory(), local / "F2142");
    EXPECT_FALSE(Dark::setUserDataAppName(L"Crisper/Saves"));
    EXPECT_FALSE(Dark::setUserDataAppName(L"Crisper\\Saves"));
    EXPECT_FALSE(Dark::setUserDataAppName(L""));
    EXPECT_FALSE(Dark::setUserDataAppName(L".."));
    EXPECT_EQ(Dark::userDataAppName(), L"F2142");
    EXPECT_EQ(userDataDirectory(), local / "F2142");
}

#if defined(_WIN32)
TEST(UserDataDirectory, RestoreKeepsWideLocalAppData)
{
    EnvRestore process("LOCALAPPDATA");
    const std::wstring original = L"C:\\Users\\\u30C6\u30B9\u30C8\\AppData\\Local";
    ASSERT_TRUE(SetEnvironmentVariableW(L"LOCALAPPDATA", original.c_str()));
    {
        EnvRestore restore("LOCALAPPDATA");
        setEnv("LOCALAPPDATA", "C:/tmp/local");
        EXPECT_EQ(userDataDirectory(), std::filesystem::path("C:/tmp/local") / "DarkEngine6");
    }

    std::wstring buf(1024, L'\0');
    SetLastError(0);
    const DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", buf.data(), static_cast<DWORD>(buf.size()));
    ASSERT_NE(n, 0u);
    ASSERT_LT(n, buf.size());
    buf.resize(n);
    EXPECT_EQ(buf, original);
}
#endif
