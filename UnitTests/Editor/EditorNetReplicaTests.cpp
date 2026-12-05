#include <gtest/gtest.h>

#include "ContentDb/ContentDb.h"
#include "Editor/EditorObject.h"

#include <filesystem>
#include <fstream>
#include <string>

using namespace Dark;

namespace
{
    std::filesystem::path tempRoot(const char* name)
    {
        const auto      path = std::filesystem::temp_directory_path() / name;
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
        std::filesystem::create_directories(path, ec);
        return path;
    }

    void writeFile(const std::filesystem::path& path, const std::string& text)
    {
        std::filesystem::create_directories(path.parent_path());
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        ASSERT_TRUE(static_cast<bool>(out));
        out << text;
    }

    SceneObjectData objectWith(const char* archetype)
    {
        SceneObjectData object;
        object.archetype = archetype;
        return object;
    }
} // namespace

// DE6-057 review: a resolved Model archetype must keep its name and still have a cube to draw.
TEST(EditorNetReplica, ResolvedModelKeepsLabelAndCubeStandIn)
{
    resetContentDatabase();
    const auto root = tempRoot("de6_editor_net_standin");
    writeFile(root / "package.json", R"({ "id": "core", "version": "1.0.0", "engine": ">=6.0" })");
    writeFile(root / "archetypes" / "hunter.archetype.json", R"({
        "id": "core:hunter",
        "editor": { "label": "Hunter", "modes": ["3d"] },
        "components": { "Model": { "gltf": "models/skeleton.gltf" } },
        "behaviors": [ { "name": "ai.hunter" } ],
        "net": { "replicate": true }
    })");
    writeFile(root / "archetypes" / "player.archetype.json", R"({
        "id": "core:player",
        "editor": { "label": "Player", "modes": ["3d"] },
        "components": { "Model": { "gltf": "models/human.gltf" } },
        "behaviors": [ { "name": "player.controller" } ],
        "net": { "replicate": true }
    })");
    writeFile(root / "archetypes" / "cube.archetype.json", R"({
        "id": "core:cube",
        "editor": { "label": "Cube", "modes": ["3d"] },
        "components": { "Mesh": { "primitive": "cube" } },
        "behaviors": [ { "name": "prop.solid" } ],
        "net": { "replicate": true, "prefab": "cube" }
    })");
    writeFile(root / "archetypes" / "sphere.archetype.json", R"({
        "id": "core:sphere",
        "editor": { "label": "Sphere", "modes": ["3d"] },
        "components": { "Mesh": { "primitive": "sphere" } },
        "behaviors": [ { "name": "prop.solid" } ],
        "net": { "replicate": true, "prefab": "sphere" }
    })");
    writeFile(root / "archetypes" / "lamp.archetype.json", R"({
        "id": "core:lamp",
        "editor": { "label": "Lamp", "modes": ["3d"] },
        "components": { "LocalLight": { "kind": "point" } },
        "behaviors": [ { "name": "light.local" } ],
        "net": { "replicate": true }
    })");

    ContentError err;
    ASSERT_TRUE(loadContentPackagesForTest({ root }, &err)) << err.message;

    // What onNetSpawn stores for an Editor host's Unknown-plus-index hunter: the resolved name.
    const SceneObjectData hunter = objectWith("core:hunter");
    EXPECT_EQ(editorArchetypeLabel(hunter.archetype), "Hunter");
    EXPECT_EQ(editorPrimitiveKind(hunter), nullptr);
    EXPECT_TRUE(editorNetReplicaNeedsStandIn(hunter));
    EXPECT_STREQ(editorNetReplicaPrimitive(hunter), "cube");

    const SceneObjectData player = objectWith("core:player");
    EXPECT_EQ(editorArchetypeLabel(player.archetype), "Player");
    EXPECT_TRUE(editorNetReplicaNeedsStandIn(player));
    EXPECT_STREQ(editorNetReplicaPrimitive(player), "cube");

    // A known prefab still uses its own primitive. Fallback is fine without a stand-in.
    const SceneObjectData cube = objectWith("core:cube");
    EXPECT_STREQ(editorPrimitiveKind(cube), "cube");
    EXPECT_FALSE(editorNetReplicaNeedsStandIn(cube));
    EXPECT_STREQ(editorNetReplicaPrimitive(cube), "cube");
    EXPECT_EQ(editorArchetypeLabel(archetypeForPrefab(NetPrefab::Unknown)), "Cube");

    const SceneObjectData sphere = objectWith("core:sphere");
    EXPECT_STREQ(editorPrimitiveKind(sphere), "sphere");
    EXPECT_FALSE(editorNetReplicaNeedsStandIn(sphere));
    EXPECT_STREQ(editorNetReplicaPrimitive(sphere), "sphere");

    // A light also has no primitive mesh; a replica of one gets the same cube, as Unknown used to.
    const SceneObjectData lamp = objectWith("core:lamp");
    EXPECT_TRUE(editorNetReplicaNeedsStandIn(lamp));
    EXPECT_STREQ(editorNetReplicaPrimitive(lamp), "cube");
    EXPECT_EQ(editorArchetypeLabel(lamp.archetype), "Lamp");

    resetContentDatabase();
}
