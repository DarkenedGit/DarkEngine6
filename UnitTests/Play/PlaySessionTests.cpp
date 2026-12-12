#include <gtest/gtest.h>

#include "Character/HealthComponent.h"
#include "Character/PlayerMotorComponent.h"
#include "ECS/Components.h"
#include "ECS/World.h"
#include "Input/Input.h"
#include "Play/PlaySession.h"
#include "Scene/Building.h"

using namespace Dark;
using namespace Dark::Math;

TEST(PlaySession, ScaleDtSlowsWhileHitStop)
{
    PlaySession play;
    play.runtime().hitStop = 0.2f;
    const float scaled     = play.scaleDt(0.05f);
    EXPECT_FLOAT_EQ(scaled, 0.0025f);
    EXPECT_FLOAT_EQ(play.runtime().hitStop, 0.15f);
}

TEST(PlaySession, SimTimeScaleStretchesHitStop)
{
    PlaySession play;
    play.setSimTimeScale(0.25f);
    play.runtime().hitStop = 0.1f;
    const float scaled     = play.scaleDt(0.1f);
    EXPECT_NEAR(scaled, 0.00125f, 1.0e-6f);
    EXPECT_NEAR(play.runtime().hitStop, 0.075f, 1.0e-6f);
}

TEST(PlaySession, SimPauseStepAndScaleClamp)
{
    PlaySession play;
    EXPECT_TRUE(play.simAdvances());
    play.setSimPaused(true);
    EXPECT_FALSE(play.simAdvances());
    play.requestSimStep();
    EXPECT_TRUE(play.simStepPending());
    EXPECT_TRUE(play.simAdvances());
    play.consumeSimStep();
    EXPECT_FALSE(play.simStepPending());
    EXPECT_FALSE(play.simAdvances());
    play.requestSimStep();
    play.setSimPaused(false);
    EXPECT_FALSE(play.simStepPending());
    EXPECT_TRUE(play.simAdvances());
    play.requestSimStep();
    EXPECT_FALSE(play.simStepPending());

    play.setSimTimeScale(100.0f);
    EXPECT_FLOAT_EQ(play.simTimeScale(), kSimTimeScaleMax);
    play.setSimTimeScale(0.0f);
    EXPECT_FLOAT_EQ(play.simTimeScale(), 1.0f);
    play.setSimTimeScale(0.01f);
    EXPECT_FLOAT_EQ(play.simTimeScale(), kSimTimeScaleMin);
}

TEST(PlaySession, ResetPawnKeepsLookAndClearsHitStop)
{
    PlaySession play;
    play.runtime().lookYaw = 1.25f;
    play.runtime().hitStop = 0.4f;
    play.resetPawn();
    EXPECT_FLOAT_EQ(play.runtime().lookYaw, 1.25f);
    EXPECT_FLOAT_EQ(play.runtime().hitStop, 0.0f);
}

TEST(PlaySession, ResetClearsOffsetKeepsLook)
{
    PlaySession play;
    play.runtime().lookYaw            = 1.25f;
    play.runtime().aimOffset.yaw.x    = 0.20f;
    play.runtime().aimOffset.pitch.v  = -0.10f;
    play.runtime().sway.t             = 3.0f;
    play.runtime().sway.seed          = 1;
    play.runtime().swayYaw            = 0.05f;
    play.runtime().swayPitch          = -0.04f;
    play.runtime().aimHold.meter      = 0.20f;
    play.runtime().aimHold.exhale     = 0.40f;
    play.runtime().aimHold.holding    = true;
    play.runtime().steadyAim          = true;
    play.runtime().steadyMeter        = 0.20f;
    play.runtime().showSteady         = true;
    play.resetPawn();
    EXPECT_FLOAT_EQ(play.runtime().lookYaw, 1.25f);
    EXPECT_FLOAT_EQ(play.runtime().aimOffset.yaw.x, 0.0f);
    EXPECT_FLOAT_EQ(play.runtime().aimOffset.yaw.v, 0.0f);
    EXPECT_FLOAT_EQ(play.runtime().aimOffset.pitch.x, 0.0f);
    EXPECT_FLOAT_EQ(play.runtime().aimOffset.pitch.v, 0.0f);
    EXPECT_FLOAT_EQ(play.runtime().sway.t, 0.0f);
    EXPECT_EQ(play.runtime().sway.seed, 1u);
    EXPECT_FLOAT_EQ(play.runtime().swayYaw, 0.0f);
    EXPECT_FLOAT_EQ(play.runtime().swayPitch, 0.0f);
    EXPECT_FLOAT_EQ(play.runtime().aimHold.meter, 1.0f);
    EXPECT_FLOAT_EQ(play.runtime().aimHold.exhale, 0.0f);
    EXPECT_FALSE(play.runtime().aimHold.holding);
    EXPECT_TRUE(play.runtime().steadyAim);
    EXPECT_FLOAT_EQ(play.runtime().steadyMeter, 1.0f);
    EXPECT_FALSE(play.runtime().showSteady);
}

TEST(PlaySession, TickPawnWithoutHostIsSafe)
{
    PlaySession play;
    play.tickPawn(0.016f);
}

namespace
{

    struct DoorWalk
    {
        World       world;
        Input       input;
        Entity      player{};
        PlaySession play;

        DoorWalk()
        {
            input.actions().bindKeyAsAxis("move_z", Key::W, 1.0f);
            input.actions().bindKeyAsAxis("move_z", Key::S, -1.0f);
            player = world.createEntity();
            TransformComponent xf{};
            xf.position = Vector3f{ 0.0f, 0.5f, 0.0f };
            world.emplace<TransformComponent>(player, xf);
            world.emplace<HealthComponent>(player);
            world.emplace<PlayerMotorComponent>(player);
            play.bind(&DoorWalk::fill, this);
        }

        static void fill(void* user, PlayHost& host)
        {
            DoorWalk* self   = static_cast<DoorWalk*>(user);
            host.world       = &self->world;
            host.input       = &self->input;
            host.player      = self->player;
            host.heightAt    = [](void*, float, float) { return 0.0f; };
            host.waterLevel  = -1000.0f;
        }

        void hold(Key key)
        {
            input.onKeyUp(static_cast<uint16_t>(Key::W));
            input.onKeyUp(static_cast<uint16_t>(Key::S));
            input.onKeyDown(static_cast<uint16_t>(key), false);
        }

        void place(float z)
        {
            world.get<TransformComponent>(player)->position = Vector3f{ 0.0f, 0.5f, z };
        }

        float z()
        {
            return world.get<TransformComponent>(player)->position.z;
        }
    };

    Entity addShutDoor(DoorWalk& rig, float open)
    {
        const Entity  e = rig.world.createEntity();
        DoorComponent door;
        door.closedPos = Vector3f{ 0.0f, 1.3f, 2.0f };
        door.size      = Vector3f{ 4.0f, 2.6f, 0.18f };
        door.open      = open;
        rig.world.emplace<DoorComponent>(e, door);
        TransformComponent xf{};
        xf.position = door.closedPos;
        xf.scale    = door.size;
        rig.world.emplace<TransformComponent>(e, xf);
        return e;
    }

} // namespace

// Leaf half-thickness 0.09 m. The near face is z = 1.91. A 0.45 m body stops short of that face.
TEST(PlaySession, ShutDoorStopsTheWalk)
{
    DoorWalk rig;
    addShutDoor(rig, 0.0f);
    rig.hold(Key::W);
    rig.play.tickPawn(1.0f);
    EXPECT_GT(rig.z(), 1.2f);
    EXPECT_LT(rig.z(), 1.5f);

    // Already overlapping the leaf, center still outside the solid. Pushing in does not sink.
    rig.place(1.66f);
    rig.play.tickPawn(1.0f);
    EXPECT_NEAR(rig.z(), 1.66f, 0.05f);
}

TEST(PlaySession, OpenDoorLetsTheWalkThroughAndAShutDoorLetsYouBackUp)
{
    DoorWalk rig;
    const Entity door = addShutDoor(rig, 1.0f);
    rig.hold(Key::W);
    rig.play.tickPawn(1.0f);
    EXPECT_GT(rig.z(), 3.4f);

    rig.world.get<DoorComponent>(door)->open = 0.0f;
    rig.place(1.66f);
    rig.hold(Key::S);
    rig.play.tickPawn(1.0f);
    EXPECT_LT(rig.z(), 0.0f);
}

// The shut leaf is z = [1.91, 2.09]. A body at 1.98 is inside it and still walks back out.
TEST(PlaySession, DoorClosedAroundTheBodyLetsYouStepOut)
{
    DoorWalk rig;
    addShutDoor(rig, 0.0f);
    rig.place(1.98f);
    rig.hold(Key::S);
    rig.play.tickPawn(1.0f);
    EXPECT_LT(rig.z(), 1.4f);
}

TEST(PlaySession, DoorClosedAroundTheBodyDoesNotPushThrough)
{
    DoorWalk rig;
    addShutDoor(rig, 0.0f);
    rig.place(1.98f);
    rig.hold(Key::W);
    rig.play.tickPawn(1.0f);
    EXPECT_NEAR(rig.z(), 1.98f, 0.05f);
}

// The session already built for the door walks. Sprint is the motor bit, not the raw key.
TEST(PlaySession, SprintAppliedFollowsMotorInput)
{
    DoorWalk rig;
    rig.input.actions().bindKeyAsAxis("sprint", Key::LeftShift, 1.0f);
    rig.input.actions().bindKeyAsAxis("lean_left", Key::Q, 1.0f);
    rig.input.onKeyDown(static_cast<uint16_t>(Key::LeftShift), false);
    rig.play.tickPawn(0.016f);
    EXPECT_TRUE(rig.play.runtime().sprintApplied);

    rig.input.onKeyDown(static_cast<uint16_t>(Key::Q), false);
    rig.play.tickPawn(0.05f);
    EXPECT_FALSE(rig.play.runtime().sprintApplied);
    EXPECT_LT(rig.play.runtime().lean, -0.2f);

    rig.input.onKeyUp(static_cast<uint16_t>(Key::Q));
    rig.play.tickPawn(0.016f);
    EXPECT_TRUE(rig.play.runtime().sprintApplied);
    EXPECT_LT(rig.play.runtime().lean, 0.0f);

    rig.play.runtime().lean             = 0.4f;
    rig.play.runtime().leanApplied      = -0.2f;
    rig.play.runtime().leanRightBlocked = true;
    rig.play.runtime().leanClipBlock    = true;
    rig.play.runtime().leanSawShoot     = true;
    rig.play.runtime().sprintApplied    = true;
    rig.play.resetPawn();
    EXPECT_FLOAT_EQ(rig.play.runtime().lean, 0.0f);
    EXPECT_FLOAT_EQ(rig.play.runtime().leanApplied, 0.0f);
    EXPECT_FALSE(rig.play.runtime().leanRightBlocked);
    EXPECT_FALSE(rig.play.runtime().leanClipBlock);
    EXPECT_FALSE(rig.play.runtime().leanSawShoot);
    EXPECT_FALSE(rig.play.runtime().sprintApplied);
}
