#include <gtest/gtest.h>

#include "SaveTestWorld.h"

#include "ECS/Components.h"
#include "ECS/World.h"

#include <filesystem>
#include <string>
#include <type_traits>

using namespace Dark;

namespace
{
    std::string capturedWithIdentity(World& world, const char* identity)
    {
        Save::SaveSystem save;
        save.setHost(testHost());
        save.setWorldIdentity(identity, "", "unit");
        std::string json;
        EXPECT_EQ(save.capturePayload(world, json), Save::SaveResult::Ok);
        return json;
    }

    std::string capturedWithPath(World& world, const std::filesystem::path& scene)
    {
        Save::SaveSystem save;
        save.setHost(testHost());
        save.setWorldIdentity(scene, "", "unit");
        std::string json;
        EXPECT_EQ(save.capturePayload(world, json), Save::SaveResult::Ok);
        return json;
    }

    std::string utf8(const char8_t* text)
    {
        return std::string(reinterpret_cast<const char*>(text));
    }
} // namespace

TEST(SaveSceneId, IdentityIsWrittenContentRelative)
{
    World                  world;
    const std::string      json = capturedWithIdentity(world, "C:/Games/Dark/content/scenes/Level.json");
    nlohmann::ordered_json root;
    ASSERT_TRUE(parseSave(json, root));
    EXPECT_EQ(root["scene"]["path"].get<std::string>(), "scenes/level.json");
}

TEST(SaveSceneId, MovedInstallStillLoads)
{
    World             world;
    const std::string json = capturedWithIdentity(world, "C:/Games/Dark/content/scenes/level.json");
    Save::SaveSystem  load;
    load.setHost(testHost());
    load.setWorldIdentity("E:/Elsewhere/content/scenes/level.json", "", "unit");
    EXPECT_EQ(load.applyPayloadText(world, json), Save::SaveResult::Ok);
}

TEST(SaveSceneId, OtherSceneIsRejected)
{
    World             world;
    const std::string json = capturedWithIdentity(world, "scenes/level.json");
    Save::SaveSystem  load;
    load.setHost(testHost());
    load.setWorldIdentity("scenes/arena.json", "", "unit");
    EXPECT_EQ(load.applyPayloadText(world, json), Save::SaveResult::SceneMismatch);
}

TEST(SaveSceneId, LegacyModPathNeverLoadsAsDefaultLevel)
{
    World                  world;
    const std::string      modJson = capturedWithIdentity(world, "D:/Old/Install/mods/frost/scenes/level.json");
    nlohmann::ordered_json root;
    ASSERT_TRUE(parseSave(modJson, root));
    EXPECT_EQ(root["scene"]["path"].get<std::string>(), "frost:scenes/level.json");

    Save::SaveSystem core;
    core.setHost(testHost());
    core.setWorldIdentity("scenes/level.json", "", "unit");
    EXPECT_EQ(core.applyPayloadText(world, modJson), Save::SaveResult::SceneMismatch);

    // A custom path from another install has no portable identity; it is rejected, not defaulted.
    const std::string customJson = capturedWithIdentity(world, "D:/Old/Custom/frost/scenes/level.json");
    EXPECT_EQ(core.applyPayloadText(world, customJson), Save::SaveResult::SceneMismatch);
}

// A narrow-string parameter forces callers through generic_string(), which on Windows uses the
// ANSI code page: lossy for names outside it, and a conversion failure aborts with exceptions off.
static_assert(std::is_same_v<decltype(&Save::SaveSystem::setWorldIdentity), void (Save::SaveSystem::*)(const std::filesystem::path&, std::string, std::string)>,
              "setWorldIdentity must take the scene as std::filesystem::path");

TEST(SaveSceneId, NonAsciiScenePathIsWrittenAsUtf8)
{
    World                  world;
    nlohmann::ordered_json root;

    ASSERT_TRUE(parseSave(capturedWithPath(world, std::filesystem::path(u8"C:/Users/José/Dark/content/scenes/Level.json")), root));
    EXPECT_EQ(root["scene"]["path"].get<std::string>(), "scenes/level.json");

    ASSERT_TRUE(parseSave(capturedWithPath(world, std::filesystem::path(u8"D:/Spiele/Größe/mods/frost/scenes/Level.json")), root));
    EXPECT_EQ(root["scene"]["path"].get<std::string>(), "frost:scenes/level.json");

    // No content root or mods/<package> folder: the path is kept verbatim, and it must stay UTF-8.
    ASSERT_TRUE(parseSave(capturedWithPath(world, std::filesystem::path(u8"D:/Карты/scenes/Level.json")), root));
    EXPECT_EQ(root["scene"]["path"].get<std::string>(), utf8(u8"unresolved:d:/Карты/scenes/level.json"));
}

TEST(SaveSceneId, NonAsciiIdentityRoundTrips)
{
    World             world;
    const auto        scene = std::filesystem::path(u8"D:/Карты/scenes/level.json");
    const std::string json  = capturedWithPath(world, scene);
    Save::SaveSystem  load;
    load.setHost(testHost());
    load.setWorldIdentity(scene, "", "unit");
    EXPECT_EQ(load.applyPayloadText(world, json), Save::SaveResult::Ok);
}
