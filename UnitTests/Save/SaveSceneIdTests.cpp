#include <gtest/gtest.h>

#include "SaveTestWorld.h"

#include "ECS/Components.h"
#include "ECS/World.h"

#include <filesystem>
#include <string>
#include <string_view>
#include <type_traits>

using namespace Dark;

namespace
{
    // Test identities are UTF-8 text; never let them go through the narrow (ANSI) constructor.
    std::filesystem::path utf8Path(const char* text)
    {
        const std::string bytes(text);
        return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(bytes.data()), bytes.size()));
    }

    std::string capturedWithIdentity(World& world, const char* identity)
    {
        Save::SaveSystem save;
        save.setHost(testHost());
        save.setWorldIdentity(utf8Path(identity), "", "unit");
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
    load.setWorldIdentity(utf8Path("E:/Elsewhere/content/scenes/level.json"), "", "unit");
    EXPECT_EQ(load.applyPayloadText(world, json), Save::SaveResult::Ok);
}

TEST(SaveSceneId, OtherSceneIsRejected)
{
    World             world;
    const std::string json = capturedWithIdentity(world, "scenes/level.json");
    Save::SaveSystem  load;
    load.setHost(testHost());
    load.setWorldIdentity(utf8Path("scenes/arena.json"), "", "unit");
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
    core.setWorldIdentity(utf8Path("scenes/level.json"), "", "unit");
    EXPECT_EQ(core.applyPayloadText(world, modJson), Save::SaveResult::SceneMismatch);

    // A custom path from another install has no portable identity; it is rejected, not defaulted.
    const std::string customJson = capturedWithIdentity(world, "D:/Old/Custom/frost/scenes/level.json");
    EXPECT_EQ(core.applyPayloadText(world, customJson), Save::SaveResult::SceneMismatch);
}

// A narrow-string parameter forces callers through generic_string(), which on Windows uses the
// ANSI code page: lossy for names outside it, and a conversion failure aborts with exceptions off.
template <class Scene>
concept TakesWorldIdentity = requires(Save::SaveSystem& save, const Scene& scene) { save.setWorldIdentity(scene, std::string(), std::string()); };
static_assert(TakesWorldIdentity<std::filesystem::path>, "setWorldIdentity must take the scene as std::filesystem::path");
static_assert(!TakesWorldIdentity<std::string>, "a generic_string() must not convert to the path through the ANSI code page");
static_assert(!TakesWorldIdentity<const char*>);
static_assert(!TakesWorldIdentity<std::string_view>);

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
    // U+0101 is C4 81 in UTF-8; 0x81 is not a Windows-1252 character, so an ANSI decode of the
    // stored id throws instead of mis-decoding both sides the same way (as Cyrillic does).
    for (const char8_t* text : { u8"D:/Kart\u0101/scenes/level.json", u8"D:/Карты/scenes/level.json", u8"C:/Users/\u0100\u0101/content/scenes/Level.json" })
    {
        World             world;
        const auto        scene = std::filesystem::path(text);
        const std::string json  = capturedWithPath(world, scene);
        Save::SaveSystem  load;
        load.setHost(testHost());
        load.setWorldIdentity(scene, "", "unit");
        EXPECT_EQ(load.applyPayloadText(world, json), Save::SaveResult::Ok) << reinterpret_cast<const char*>(text);
    }
}
