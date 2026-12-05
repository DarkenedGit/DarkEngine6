#include <gtest/gtest.h>

#include "AI/HsmGraph.h"
#include "AI/HsmGraphJson.h"

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

using namespace Dark;

TEST(HsmGraphJsonSave, InvalidUtf8NameStillWrites)
{
    HsmGraphDef def = makeHunterHsmGraph();
    def.states[1].name = std::string("Wan\xff\xfe" "der");
    std::string text;
    ASSERT_TRUE(writeHsmGraphJson(def, text));
    EXPECT_NE(text.find("Wan"), std::string::npos);
}

TEST(HsmGraphJsonSave, SaveReplacesTheFileWhole)
{
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "de6_hsm_save_test";
    std::error_code             ec;
    std::filesystem::create_directories(dir, ec);
    const std::filesystem::path path = dir / "g.hsm.json";
    {
        std::ofstream old(path, std::ios::binary | std::ios::trunc);
        old << std::string(64 * 1024, 'x');
    }
    ASSERT_TRUE(saveHsmGraphJsonFile(makeHunterHsmGraph(), path));
    std::ifstream     in(path, std::ios::binary);
    std::stringstream ss;
    ss << in.rdbuf();
    HsmGraphDef back;
    EXPECT_TRUE(parseHsmGraphJson(ss.str().c_str(), back));
    EXPECT_FALSE(std::filesystem::exists(path.string() + ".tmp"));
    std::filesystem::remove_all(dir, ec);
}
