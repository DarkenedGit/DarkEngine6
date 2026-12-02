#include "SaveTestWorld.h"
#include "ECS/Components.h"
#include "ECS/World.h"
#include "Save/PersistentId.h"

#include <gtest/gtest.h>

#include <string>

using namespace Dark;

namespace
{
    int g_begin = 0;

    void beginHook(void*, World&)
    {
        ++g_begin;
    }

    std::string captured(World& world, Save::SaveSystem& save)
    {
        std::string json;
        Save::SaveHost host = testHost();
        host.beginLoad = &beginHook;
        armSave(save, host);
        EXPECT_EQ(save.capturePayload(world, json), Save::SaveResult::Ok);
        return json;
    }

    uint64_t pidOf(World& world, Entity e)
    {
        const auto* id = world.get<PersistentIdComponent>(e);
        return id ? static_cast<uint64_t>(id->id) : 0;
    }
}

TEST(SaveHardening, OutOfRangeByteCountIsChecksumMismatch)
{
    g_begin = 0;
    World world;
    Entity e = world.createEntity();
    TransformComponent xf{};
    xf.position = Dark::Math::Vector3f{ 1.0f, 0.0f, 0.0f };
    world.emplace<TransformComponent>(e, xf);
    stampProceduralId(world, e, "unit/bytes");
    Save::SaveSystem save;
    std::string json = captured(world, save);
    nlohmann::ordered_json root;
    ASSERT_TRUE(parseSave(json, root));
    root["integrity"]["bytes"] = -1.0;
    EXPECT_EQ(save.applyPayloadText(world, root.dump(2)), Save::SaveResult::ChecksumMismatch);
    root["integrity"]["bytes"] = 1.0e20;
    EXPECT_EQ(save.applyPayloadText(world, root.dump(2)), Save::SaveResult::ChecksumMismatch);
    EXPECT_EQ(g_begin, 0);
}

TEST(SaveHardening, ZeroAndHugeScaleAreRejected)
{
    World world;
    Entity e = world.createEntity();
    TransformComponent xf{};
    xf.scale = Dark::Math::Vector3f{ 2.0f, 2.0f, 2.0f };
    world.emplace<TransformComponent>(e, xf);
    stampProceduralId(world, e, "unit/scale");
    Save::SaveSystem save;
    std::string json = captured(world, save);
    nlohmann::ordered_json root;
    ASSERT_TRUE(parseSave(json, root));
    nlohmann::ordered_json* tr = nullptr;
    ASSERT_TRUE(componentJson(root, "Transform", tr));
    (*tr)["scl"] = nlohmann::ordered_json::array({ 0.0, 0.0, 0.0 });
    rehashPayload(root);
    world.get<TransformComponent>(e)->scale = Dark::Math::Vector3f{ 2.0f, 2.0f, 2.0f };
    ASSERT_EQ(save.applyPayloadText(world, root.dump(2)), Save::SaveResult::Ok);
    EXPECT_EQ(world.get<TransformComponent>(e)->scale.x, 2.0f);

    (*tr)["scl"] = nlohmann::ordered_json::array({ 1.0e6, 1.0e6, 1.0e6 });
    rehashPayload(root);
    world.get<TransformComponent>(e)->scale = Dark::Math::Vector3f{ 2.0f, 2.0f, 2.0f };
    ASSERT_EQ(save.applyPayloadText(world, root.dump(2)), Save::SaveResult::Ok);
    EXPECT_EQ(world.get<TransformComponent>(e)->scale.x, 2.0f);
}

TEST(SaveHardening, LongArchetypeIsBadFormat)
{
    g_begin = 0;
    World world;
    Entity e = world.createEntity();
    TransformComponent xf{};
    world.emplace<TransformComponent>(e, xf);
    stampProceduralId(world, e, "unit/arch");
    Save::SaveSystem save;
    std::string json = captured(world, save);
    nlohmann::ordered_json root;
    ASSERT_TRUE(parseSave(json, root));
    auto& entities = root["payload"]["entities"];
    ASSERT_TRUE(entities.is_array() && !entities.empty());
    entities[0]["archetype"] = std::string(static_cast<size_t>(Save::kMaxStringBytes) + 1, 'a');
    rehashPayload(root);
    EXPECT_EQ(save.applyPayloadText(world, root.dump(2)), Save::SaveResult::BadFormat);
    EXPECT_EQ(g_begin, 0);
}

TEST(SaveHardening, RemovedSkipEntityIsNotDestroyed)
{
    World world;
    Entity keep = world.createEntity();
    Entity skipped = world.createEntity();
    TransformComponent xf{};
    world.emplace<TransformComponent>(keep, xf);
    world.emplace<TransformComponent>(skipped, xf);
    stampProceduralId(world, keep, "unit/keep");
    stampProceduralId(world, skipped, "unit/skip");
    const uint64_t skipPid = pidOf(world, skipped);
    ASSERT_NE(skipPid, 0u);

    Save::SaveSystem save;
    std::string json = captured(world, save);
    nlohmann::ordered_json root;
    ASSERT_TRUE(parseSave(json, root));
    root["payload"]["removed"] = nlohmann::ordered_json::array({ Save::toHex16(skipPid) });
    rehashPayload(root);

    const Entity skipCopy = skipped;
    Save::SaveHost host = testHost();
    host.skipEntity = [](void* user, World&, Entity e) {
        return e == *static_cast<Entity*>(user);
    };
    host.user = const_cast<Entity*>(&skipCopy);
    save.setHost(host);
    ASSERT_EQ(save.applyPayloadText(world, root.dump(2)), Save::SaveResult::Ok);
    EXPECT_TRUE(world.alive(skipped));
    EXPECT_TRUE(world.alive(keep));
}
