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
    const std::string compact = root["payload"].dump();
    EXPECT_NE(json.find("\n  \"payload\": " + compact + ",\n"), std::string::npos);
    EXPECT_EQ(save.applyPayloadText(world, json), Save::SaveResult::Ok);
}
