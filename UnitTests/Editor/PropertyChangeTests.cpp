#include <gtest/gtest.h>

#include "ECS/Components.h"
#include "ECS/World.h"
#include "EditorCore/PropertyChange.h"
#include "EditorCore/PropertyGesture.h"
#include "EditorCore/UndoStack.h"

#include <memory>

using namespace Dark;
using namespace Dark::Math;

namespace
{
    struct Rig
    {
        World     world;
        UndoStack stack;
        Entity    entity;

        Rig()
        {
            entity = world.createEntity();
            world.emplace<TransformComponent>(entity);
            world.emplace<LocalLightComponent>(entity);
        }

        TransformComponent&  xf() { return *world.get<TransformComponent>(entity); }
        LocalLightComponent& light() { return *world.get<LocalLightComponent>(entity); }
    };

    int g_hookCalls = 0;
    void countHook(World&, Entity)
    {
        ++g_hookCalls;
    }

    float* rangeOf(LocalLightComponent& light)
    {
        return &light.range;
    }
} // namespace

TEST(PropertyChange, MemberUndoRestoresBeforeRedoWritesAfter)
{
    Rig rig;
    rig.xf().position = Vector3f(5.0f, 6.0f, 7.0f);
    PropertyChange<TransformComponent, Vector3f> change(rig.world, rig.entity, &TransformComponent::position, Vector3f(1.0f, 2.0f, 3.0f), Vector3f(5.0f, 6.0f, 7.0f), "Move");

    EXPECT_STREQ(change.label(), "Move");
    EXPECT_EQ(change.entity(), rig.entity);
    EXPECT_TRUE(change.undo());
    EXPECT_TRUE(rig.xf().position == Vector3f(1.0f, 2.0f, 3.0f));
    EXPECT_TRUE(change.redo());
    EXPECT_TRUE(rig.xf().position == Vector3f(5.0f, 6.0f, 7.0f));
}

TEST(PropertyChange, ScalarAndBoolFields)
{
    Rig rig;
    rig.light().intensity = 50.0f;
    rig.light().enabled   = false;
    PropertyChange<LocalLightComponent, float> intensity(rig.world, rig.entity, &LocalLightComponent::intensity, 10.0f, 50.0f);
    PropertyChange<LocalLightComponent, bool>  enabled(rig.world, rig.entity, &LocalLightComponent::enabled, true, false);

    EXPECT_TRUE(intensity.undo());
    EXPECT_TRUE(enabled.undo());
    EXPECT_FLOAT_EQ(rig.light().intensity, 10.0f);
    EXPECT_TRUE(rig.light().enabled);
    EXPECT_TRUE(enabled.redo());
    EXPECT_FALSE(rig.light().enabled);
}

TEST(PropertyChange, QuaternionFieldComparesByComponents)
{
    Rig rig;
    const Quaternion a = Quaternion::FromEulerXYZ(0.1f, 0.2f, 0.3f);
    const Quaternion b = Quaternion::FromEulerXYZ(0.4f, 0.5f, 0.6f);
    PropertyChange<TransformComponent, Quaternion> same(rig.world, rig.entity, &TransformComponent::rotation, a, a);
    PropertyChange<TransformComponent, Quaternion> differs(rig.world, rig.entity, &TransformComponent::rotation, a, b);
    EXPECT_TRUE(same.unchanged());
    EXPECT_FALSE(differs.unchanged());
    rig.xf().rotation = b;
    EXPECT_TRUE(differs.undo());
    EXPECT_FLOAT_EQ(rig.xf().rotation.x, a.x);
    EXPECT_FLOAT_EQ(rig.xf().rotation.w, a.w);
}

TEST(PropertyChange, AccessorFieldAndHook)
{
    Rig rig;
    g_hookCalls = 0;
    rig.light().range = 20.0f;
    PropertyChange<LocalLightComponent, float> change(rig.world, rig.entity, &rangeOf, 4.0f, 20.0f, "Range", &countHook);

    EXPECT_TRUE(change.undo());
    EXPECT_FLOAT_EQ(rig.light().range, 4.0f);
    EXPECT_TRUE(change.redo());
    EXPECT_FLOAT_EQ(rig.light().range, 20.0f);
    EXPECT_EQ(g_hookCalls, 2);
}

TEST(PropertyChange, DeletedEntityIsASafeNoOp)
{
    Rig rig;
    PropertyChange<TransformComponent, Vector3f> change(rig.world, rig.entity, &TransformComponent::position, Vector3f(1.0f, 0.0f, 0.0f), Vector3f(2.0f, 0.0f, 0.0f));
    EXPECT_FALSE(change.dead());
    rig.world.destroyEntity(rig.entity);

    EXPECT_TRUE(change.dead());
    EXPECT_FALSE(change.undo());
    EXPECT_FALSE(change.redo());
}

TEST(PropertyChange, RecycledEntitySlotIsNotTheOriginalEntity)
{
    Rig rig;
    PropertyChange<TransformComponent, Vector3f> change(rig.world, rig.entity, &TransformComponent::position, Vector3f(1.0f, 0.0f, 0.0f), Vector3f(2.0f, 0.0f, 0.0f));
    rig.world.destroyEntity(rig.entity);
    const Entity recycled = rig.world.createEntity();
    rig.world.emplace<TransformComponent>(recycled).position = Vector3f(9.0f, 9.0f, 9.0f);

    EXPECT_NE(recycled, rig.entity);
    EXPECT_FALSE(change.undo());
    EXPECT_TRUE(rig.world.get<TransformComponent>(recycled)->position == Vector3f(9.0f, 9.0f, 9.0f));
}

TEST(PropertyChange, MissingComponentIsDead)
{
    Rig rig;
    PropertyChange<LocalLightComponent, float> change(rig.world, rig.entity, &LocalLightComponent::intensity, 1.0f, 2.0f);
    rig.world.remove<LocalLightComponent>(rig.entity);
    EXPECT_TRUE(change.dead());
    EXPECT_FALSE(change.undo());
}

TEST(PropertyChange, UndoAfterDeletingTheEntityLeavesTheStackUsable)
{
    Rig rig;
    const Entity other = rig.world.createEntity();
    rig.world.emplace<TransformComponent>(other);

    rig.stack.push(std::make_unique<PropertyChange<TransformComponent, Vector3f>>(rig.world, other, &TransformComponent::position, Vector3f(0.0f, 0.0f, 0.0f), Vector3f(1.0f, 1.0f, 1.0f)));
    rig.xf().position = Vector3f(3.0f, 0.0f, 0.0f);
    rig.stack.push(std::make_unique<PropertyChange<TransformComponent, Vector3f>>(rig.world, rig.entity, &TransformComponent::position, Vector3f(0.0f, 0.0f, 0.0f), Vector3f(3.0f, 0.0f, 0.0f)));
    rig.world.destroyEntity(rig.entity);

    EXPECT_TRUE(rig.stack.undo());
    EXPECT_EQ(rig.stack.depth(), 0);
    EXPECT_TRUE(rig.world.get<TransformComponent>(other)->position == Vector3f(0.0f, 0.0f, 0.0f));
}

TEST(PropertyGesture, DragOverManyFramesIsOneEntry)
{
    Rig             rig;
    PropertyGesture gesture(rig.stack);
    const Vector3f  start = rig.xf().position;

    Vector3f before = start;
    for (int frame = 1; frame <= 30; ++frame)
    {
        rig.xf().position.x = static_cast<float>(frame);
        gesture.edited(rig.world, rig.entity, &TransformComponent::position, before, rig.xf().position, 7u, "Move");
        gesture.endFrame(7u);
        before = rig.xf().position;
        EXPECT_EQ(rig.stack.depth(), 0) << "still dragging at frame " << frame;
    }
    gesture.endFrame(0u);
    EXPECT_EQ(rig.stack.depth(), 1);

    EXPECT_TRUE(rig.stack.undo());
    EXPECT_TRUE(rig.xf().position == start);
    EXPECT_TRUE(rig.stack.redo());
    EXPECT_FLOAT_EQ(rig.xf().position.x, 30.0f);
}

TEST(PropertyGesture, ClickWithNoActiveItemCommitsAtEndOfFrame)
{
    Rig             rig;
    PropertyGesture gesture(rig.stack);
    rig.light().enabled = false;
    gesture.edited(rig.world, rig.entity, &LocalLightComponent::enabled, true, false, 0u, "Light Enabled");
    EXPECT_TRUE(gesture.open());
    gesture.endFrame(0u);
    EXPECT_FALSE(gesture.open());
    EXPECT_EQ(rig.stack.depth(), 1);
    EXPECT_STREQ(rig.stack.undoTop()->label(), "Light Enabled");
}

TEST(PropertyGesture, GestureEndingOnItsStartValueIsDropped)
{
    Rig             rig;
    PropertyGesture gesture(rig.stack);
    gesture.edited(rig.world, rig.entity, &LocalLightComponent::range, 8.0f, 12.0f, 3u);
    gesture.edited(rig.world, rig.entity, &LocalLightComponent::range, 12.0f, 8.0f, 3u);
    gesture.endFrame(0u);
    EXPECT_EQ(rig.stack.depth(), 0);
    EXPECT_FALSE(gesture.open());
}

TEST(PropertyGesture, DifferentPropertyClosesTheOpenGesture)
{
    Rig             rig;
    PropertyGesture gesture(rig.stack);
    rig.light().range     = 12.0f;
    rig.light().intensity = 99.0f;
    gesture.edited(rig.world, rig.entity, &LocalLightComponent::range, 8.0f, 12.0f, 3u);
    gesture.edited(rig.world, rig.entity, &LocalLightComponent::intensity, 1.0f, 99.0f, 4u);
    EXPECT_EQ(rig.stack.depth(), 1);
    gesture.endFrame(0u);
    EXPECT_EQ(rig.stack.depth(), 2);

    EXPECT_TRUE(rig.stack.undo());
    EXPECT_FLOAT_EQ(rig.light().intensity, 1.0f);
    EXPECT_FLOAT_EQ(rig.light().range, 12.0f);
    EXPECT_TRUE(rig.stack.undo());
    EXPECT_FLOAT_EQ(rig.light().range, 8.0f);
}

TEST(PropertyGesture, SamePropertyOnAnotherEntityIsAnotherGesture)
{
    Rig             rig;
    PropertyGesture gesture(rig.stack);
    const Entity    second = rig.world.createEntity();
    rig.world.emplace<TransformComponent>(second);
    gesture.edited(rig.world, rig.entity, &TransformComponent::position, Vector3f(0.0f, 0.0f, 0.0f), Vector3f(1.0f, 0.0f, 0.0f), 5u);
    gesture.edited(rig.world, second, &TransformComponent::position, Vector3f(0.0f, 0.0f, 0.0f), Vector3f(2.0f, 0.0f, 0.0f), 5u);
    gesture.endFrame(0u);
    EXPECT_EQ(rig.stack.depth(), 2);
}

TEST(PropertyGesture, SamePropertyNameOnDifferentComponentTypesDoesNotMerge)
{
    Rig             rig;
    PropertyGesture gesture(rig.stack);
    gesture.edited(rig.world, rig.entity, &TransformComponent::position, Vector3f(0.0f, 0.0f, 0.0f), Vector3f(1.0f, 0.0f, 0.0f), 5u);
    gesture.edited(rig.world, rig.entity, &LocalLightComponent::color, Vector3f(0.0f, 0.0f, 0.0f), Vector3f(1.0f, 0.0f, 0.0f), 5u);
    gesture.endFrame(0u);
    EXPECT_EQ(rig.stack.depth(), 2);
}

TEST(PropertyGesture, AccessorGestureCoalesces)
{
    Rig             rig;
    PropertyGesture gesture(rig.stack);
    using Access = float* (*)(LocalLightComponent&);
    const Access range = &rangeOf;
    rig.light().range  = 9.0f;
    gesture.edited(rig.world, rig.entity, range, 8.0f, 9.0f, 2u);
    rig.light().range = 10.0f;
    gesture.edited(rig.world, rig.entity, range, 9.0f, 10.0f, 2u);
    gesture.endFrame(0u);
    EXPECT_EQ(rig.stack.depth(), 1);
    EXPECT_TRUE(rig.stack.undo());
    EXPECT_FLOAT_EQ(rig.light().range, 8.0f);
}

TEST(PropertyGesture, CommitBeforeUndoSeesTheFinishedEdit)
{
    Rig             rig;
    PropertyGesture gesture(rig.stack);
    rig.light().range = 30.0f;
    gesture.edited(rig.world, rig.entity, &LocalLightComponent::range, 8.0f, 30.0f, 3u);
    EXPECT_FALSE(rig.stack.canUndo());

    gesture.commit();
    EXPECT_TRUE(rig.stack.undo());
    EXPECT_FLOAT_EQ(rig.light().range, 8.0f);
}

TEST(PropertyGesture, CancelPushesNothing)
{
    Rig             rig;
    PropertyGesture gesture(rig.stack);
    gesture.edited(rig.world, rig.entity, &LocalLightComponent::range, 8.0f, 30.0f, 3u);
    gesture.cancel();
    gesture.endFrame(0u);
    EXPECT_EQ(rig.stack.depth(), 0);
}

TEST(PropertyGesture, NewEditClearsRedo)
{
    Rig             rig;
    PropertyGesture gesture(rig.stack);
    rig.light().range = 20.0f;
    gesture.edited(rig.world, rig.entity, &LocalLightComponent::range, 8.0f, 20.0f, 0u);
    gesture.endFrame(0u);
    EXPECT_TRUE(rig.stack.undo());
    EXPECT_TRUE(rig.stack.canRedo());

    rig.light().intensity = 5.0f;
    gesture.edited(rig.world, rig.entity, &LocalLightComponent::intensity, 1885.0f, 5.0f, 0u);
    gesture.endFrame(0u);
    EXPECT_FALSE(rig.stack.canRedo());
    EXPECT_EQ(rig.stack.depth(), 1);
}

TEST(PropertyGesture, HistoryIsBounded)
{
    World     world;
    UndoStack stack(8);
    Entity    entity = world.createEntity();
    world.emplace<LocalLightComponent>(entity);
    PropertyGesture gesture(stack);
    float           value = 0.0f;
    for (int i = 0; i < 20; ++i)
    {
        const float before = value;
        value += 1.0f;
        world.get<LocalLightComponent>(entity)->range = value;
        gesture.edited(world, entity, &LocalLightComponent::range, before, value, 0u);
        gesture.endFrame(0u);
    }
    EXPECT_EQ(stack.depth(), 8);
    int undone = 0;
    while (stack.undo())
        ++undone;
    EXPECT_EQ(undone, 8);
    EXPECT_FLOAT_EQ(world.get<LocalLightComponent>(entity)->range, 12.0f);
}

TEST(PropertyGesture, EntityDeletedMidGestureLeavesADeadEntry)
{
    Rig             rig;
    PropertyGesture gesture(rig.stack);
    gesture.edited(rig.world, rig.entity, &LocalLightComponent::range, 8.0f, 30.0f, 3u);
    rig.world.destroyEntity(rig.entity);
    gesture.endFrame(0u);
    EXPECT_FALSE(rig.stack.canUndo());
    EXPECT_FALSE(rig.stack.undo());
}
