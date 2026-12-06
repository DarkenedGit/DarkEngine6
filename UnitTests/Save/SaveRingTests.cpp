#include <gtest/gtest.h>

#include "SaveTestWorld.h"

#include "ECS/Components.h"
#include "ECS/World.h"
#include "Save/AtomicFile.h"
#include "Save/SavePaths.h"

#include <filesystem>
#include <string>
#include <vector>

using namespace Dark;

namespace
{
    std::vector<std::string> savedNames()
    {
        std::vector<Save::SaveFileInfo> files;
        std::vector<std::string>        names;
        if (Save::listSaveFiles(files) == Save::SaveResult::Ok)
        {
            for (const Save::SaveFileInfo& info : files)
                names.push_back(info.name);
        }
        return names;
    }

    bool pathExists(const std::filesystem::path& path)
    {
        std::error_code ec;
        return std::filesystem::exists(path, ec);
    }
} // namespace

TEST(SaveRing, TrimsByNameWithoutOpeningFilesOrWritingAnIndex)
{
    ScratchSavesDir scratch("de6_ring_by_name");
    const auto      dir = Save::savesDirectory();
    // Unparseable older ring files: trimming must not need to read them.
    for (const char* name : { "quick_2099-01-01_00-00-01_0001.json", "quick_2099-01-01_00-00-02_0002.json",
                              "quick_2099-01-01_00-00-03_0003.json" })
        ASSERT_EQ(Save::writeAtomic(dir / name, "{"), Save::SaveResult::Ok);

    World  world;
    Entity e = world.createEntity();
    world.emplace<TransformComponent>(e, TransformComponent{});
    stampProceduralId(world, e, "unit/ring", "box");
    Save::SaveSystem save;
    armSave(save, testHost());
    const auto path = dir / "quick_2099-01-01_00-00-04_0004.json";
    ASSERT_EQ(save.saveNow(world, path, Save::SaveKind::Quick, "ring"), Save::SaveResult::Ok);

    const std::vector<std::string> names = savedNames();
    ASSERT_EQ(names.size(), static_cast<size_t>(Save::kQuickRing));
    EXPECT_EQ(names.front(), std::string("quick_2099-01-01_00-00-02_0002.json"));
    EXPECT_EQ(names.back(), std::string("quick_2099-01-01_00-00-04_0004.json"));
    EXPECT_FALSE(pathExists(dir / "quick_2099-01-01_00-00-02_0002.json.corrupt"));
    EXPECT_FALSE(pathExists(dir / "index.json"));
}

TEST(SaveRing, FileHoldsExactlyTheHashedPayloadBytes)
{
    World  world;
    Entity e = world.createEntity();
    TransformComponent xf{};
    xf.position = Math::Vector3f{ 1.25f, -3.5f, 1.0e-3f };
    world.emplace<TransformComponent>(e, xf);
    stampProceduralId(world, e, "unit/splice", "box");
    Save::SaveSystem save;
    armSave(save, testHost());
    std::string json;
    ASSERT_EQ(save.capturePayload(world, json), Save::SaveResult::Ok);
    nlohmann::ordered_json root;
    ASSERT_TRUE(parseSave(json, root));
    std::string_view raw;
    ASSERT_TRUE(Save::rootPayloadBytes(json, raw));
    EXPECT_NE(raw.find('\n'), std::string_view::npos);
    const std::string expect = Save::toHex16(Save::fnv1a64(raw.data(), raw.size()));
    const auto*       hex    = root["integrity"]["payload"].get_ptr<const std::string*>();
    ASSERT_NE(hex, nullptr);
    EXPECT_EQ(*hex, expect);
    EXPECT_EQ(root["integrity"]["bytes"].get<uint64_t>(), static_cast<uint64_t>(raw.size()));
    EXPECT_EQ(save.applyPayloadText(world, json), Save::SaveResult::Ok);
    EXPECT_NEAR(world.get<TransformComponent>(e)->position.x, 1.25f, 1.0e-5f);
}

TEST(SaveRing, PrettyPrintedSaveRoundTrips)
{
    World  world;
    Entity e = world.createEntity();
    TransformComponent xf{};
    xf.position = Math::Vector3f{ 4.0f, 5.0f, 6.0f };
    world.emplace<TransformComponent>(e, xf);
    stampProceduralId(world, e, "unit/pretty", "box");
    Save::SaveSystem save;
    armSave(save, testHost());
    std::string json;
    ASSERT_EQ(save.capturePayload(world, json), Save::SaveResult::Ok);
    EXPECT_NE(json.find("\n  \"payload\": {\n"), std::string::npos);
    EXPECT_EQ(json.find("\n  \"payload\": {"), json.rfind("\n  \"payload\": {"));
    world.get<TransformComponent>(e)->position.x = 0.0f;
    EXPECT_EQ(save.applyPayloadText(world, json), Save::SaveResult::Ok);
    EXPECT_NEAR(world.get<TransformComponent>(e)->position.x, 4.0f, 1.0e-5f);
}

TEST(SaveRing, OldPrettyAndCompactPayloadHashesStillLoad)
{
    World  world;
    Entity e = world.createEntity();
    TransformComponent xf{};
    xf.position = Math::Vector3f{ 2.5f, 0.0f, -1.0f };
    world.emplace<TransformComponent>(e, xf);
    stampProceduralId(world, e, "unit/oldhash", "box");
    Save::SaveSystem save;
    armSave(save, testHost());
    std::string json;
    ASSERT_EQ(save.capturePayload(world, json), Save::SaveResult::Ok);
    nlohmann::ordered_json root;
    ASSERT_TRUE(parseSave(json, root));
    const std::string compact = root["payload"].dump();
    const uint64_t    hash    = Save::fnv1a64(compact.data(), compact.size());
    root["integrity"]["payload"] = Save::toHex16(hash);
    root["integrity"]["bytes"]   = static_cast<uint64_t>(compact.size());

    const std::string prettyOld = root.dump(2);
    world.get<TransformComponent>(e)->position.x = 0.0f;
    EXPECT_EQ(save.applyPayloadText(world, prettyOld), Save::SaveResult::Ok);
    EXPECT_NEAR(world.get<TransformComponent>(e)->position.x, 2.5f, 1.0e-5f);

    root["payload"] = nullptr;
    std::string compactDoc = root.dump(2);
    const std::string slot = "\n  \"payload\": null";
    const size_t      at   = compactDoc.find(slot);
    ASSERT_NE(at, std::string::npos);
    compactDoc.replace(at, slot.size(), std::string("\n  \"payload\": ") + compact);
    world.get<TransformComponent>(e)->position.x = 0.0f;
    EXPECT_EQ(save.applyPayloadText(world, compactDoc), Save::SaveResult::Ok);
    EXPECT_NEAR(world.get<TransformComponent>(e)->position.x, 2.5f, 1.0e-5f);
}
