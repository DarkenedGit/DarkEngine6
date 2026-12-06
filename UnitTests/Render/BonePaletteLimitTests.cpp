#include <gtest/gtest.h>

#include "Animation/Pose.h"
#include "Core/ContentRoots.h"
#include "Game/GameShaders.h"
#include "Render/SkinningUploadRing.h"

#include <filesystem>
#include <fstream>
#include <regex>
#include <sstream>
#include <string>

namespace
{
    std::filesystem::path contentDir(const char* relative)
    {
        for (const std::filesystem::path& root : Dark::contentRootCandidates())
        {
            std::error_code ec;
            if (!root.empty() && std::filesystem::is_directory(root / relative, ec))
                return root / relative;
        }
        return {};
    }

    bool readText(const std::filesystem::path& path, std::string& out)
    {
        std::ifstream in(path, std::ios::binary);
        if (!in)
            return false;
        std::ostringstream ss;
        ss << in.rdbuf();
        out = ss.str();
        return true;
    }

    // Every bone palette array and the instanced chunk count in shader source, as found.
    int checkShaderRoot(const std::filesystem::path& dir)
    {
        int             arrays = 0;
        std::error_code ec;
        const std::regex palette(R"((boneCurr|bonePrev)\s*\[\s*(\d+)\s*\])");
        const std::regex maxBones(R"(#define\s+DE_MAX_BONES\s+(\d+)u?)");
        for (const auto& entry : std::filesystem::recursive_directory_iterator(dir, ec))
        {
            const std::filesystem::path ext = entry.path().extension();
            if (!entry.is_regular_file() || (ext != ".hlsl" && ext != ".hlsli"))
                continue;
            std::string text;
            if (!readText(entry.path(), text))
            {
                ADD_FAILURE() << "cannot read " << entry.path().string();
                continue;
            }
            for (std::sregex_iterator it(text.begin(), text.end(), palette), end; it != end; ++it)
            {
                EXPECT_EQ(std::stoul((*it)[2].str()), Dark::AnimPose::kMaxBones) << entry.path().filename().string() << " " << (*it)[1].str();
                ++arrays;
            }
            for (std::sregex_iterator it(text.begin(), text.end(), maxBones), end; it != end; ++it)
            {
                EXPECT_EQ(std::stoul((*it)[1].str()), Dark::AnimPose::kMaxBones) << entry.path().filename().string() << " DE_MAX_BONES";
                ++arrays;
            }
        }
        return arrays;
    }
} // namespace

TEST(BonePaletteLimit, CpuPaletteMatchesMaxBones)
{
    EXPECT_GE(Dark::AnimPose::kMaxBones, 65u);
    EXPECT_EQ(sizeof(Dark::BonePaletteCB), static_cast<size_t>(Dark::AnimPose::kMaxBones) * 2u * 64u);
}

TEST(BonePaletteLimit, ShadersUseTheSameBoneCount)
{
    const std::filesystem::path engineDir = contentDir("shaders");
    const std::filesystem::path gameDir   = contentDir(Dark::kGameShaderRoot);
    ASSERT_FALSE(engineDir.empty());
    ASSERT_FALSE(gameDir.empty());
    // SkinnedMesh, SkinnedMeshGBuffer and SkinnedShadowDepth (2 arrays each), SkinnedInstance.hlsli, Camouflage.
    EXPECT_GE(checkShaderRoot(engineDir), 7);
    EXPECT_GE(checkShaderRoot(gameDir), 2);
}
