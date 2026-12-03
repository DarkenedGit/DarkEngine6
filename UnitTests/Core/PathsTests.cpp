#include <gtest/gtest.h>

#include "Core/Paths.h"

#include <cstdlib>
#include <filesystem>
#include <string>

#if defined(_WIN32)
#include <stdlib.h>
#endif

using Dark::userDataDirectory;

namespace
{
    void setEnv(const char* name, const char* value)
    {
#ifdef _WIN32
        _putenv_s(name, value);
#else
        if (value == nullptr || value[0] == '\0')
            unsetenv(name);
        else
            setenv(name, value, 1);
#endif
    }

    struct EnvRestore
    {
        std::string name;
        std::string oldValue;
        bool        had = false;

        explicit EnvRestore(const char* varName) : name(varName)
        {
            char*  env = nullptr;
            size_t len = 0;
            if (_dupenv_s(&env, &len, varName) == 0 && env)
            {
                had      = true;
                oldValue = env;
                free(env);
            }
        }
        ~EnvRestore()
        {
            setEnv(name.c_str(), had ? oldValue.c_str() : "");
        }
        EnvRestore(const EnvRestore&)            = delete;
        EnvRestore& operator=(const EnvRestore&) = delete;
    };
} // namespace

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
