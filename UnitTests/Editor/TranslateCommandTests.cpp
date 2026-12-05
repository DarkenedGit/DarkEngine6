#include <gtest/gtest.h>

#include "ECS/Components.h"
#include "ECS/World.h"
#include "EditorCore/TranslateCommand.h"

using namespace Dark;
using namespace Dark::Math;

TEST(TranslateCommand, UndoRestoresBeforeRedoWritesAfter)
{
    World world;
    const Entity entity = world.createEntity();
    world.emplace<TransformComponent>(entity);
    const Vector3f before(1.0f, 2.0f, 3.0f);
    const Vector3f after(8.0f, -4.0f, 0.5f);
    world.get<TransformComponent>(entity)->position = after;

    TranslateCommand command(world, entity, before, after);

    EXPECT_TRUE(command.undo());
    const TransformComponent* undone = world.get<TransformComponent>(entity);
    ASSERT_NE(undone, nullptr);
    EXPECT_FLOAT_EQ(undone->position.x, before.x);
    EXPECT_FLOAT_EQ(undone->position.y, before.y);
    EXPECT_FLOAT_EQ(undone->position.z, before.z);

    EXPECT_TRUE(command.redo());
    const TransformComponent* redone = world.get<TransformComponent>(entity);
    ASSERT_NE(redone, nullptr);
    EXPECT_FLOAT_EQ(redone->position.x, after.x);
    EXPECT_FLOAT_EQ(redone->position.y, after.y);
    EXPECT_FLOAT_EQ(redone->position.z, after.z);
}

TEST(TranslateCommand, DeadEntityReturnsFalse)
{
    World world;
    const Entity entity = world.createEntity();
    world.emplace<TransformComponent>(entity);
    TranslateCommand command(world, entity, Vector3f(1.0f, 2.0f, 3.0f), Vector3f(4.0f, 5.0f, 6.0f));
    world.destroyEntity(entity);

    EXPECT_FALSE(command.undo());
    EXPECT_FALSE(command.redo());
    EXPECT_FALSE(world.alive(entity));
}

TEST(TranslateCommand, MissingTransformReturnsFalse)
{
    World world;
    const Entity entity = world.createEntity();
    TranslateCommand command(world, entity, Vector3f(1.0f, 2.0f, 3.0f), Vector3f(4.0f, 5.0f, 6.0f));

    EXPECT_TRUE(world.alive(entity));
    EXPECT_EQ(world.get<TransformComponent>(entity), nullptr);
    EXPECT_FALSE(command.undo());
    EXPECT_FALSE(command.redo());
    EXPECT_FALSE(command.dead());
}
