#include <gtest/gtest.h>

#include "AI/AiComponents.h"
#include "Character/HealthComponent.h"
#include "ECS/Components.h"
#include "ECS/World.h"
#include "Math/AABox3f.h"
#include "Play/HostAttack.h"
#include "Play/Interaction.h"
#include "Play/ReplicatedActors.h"

#include <limits>

using namespace Dark;
using Math::Vector3f;

namespace
{
    constexpr EntityID kPawn  = 11;
    constexpr EntityID kGuard = 22;

    AttackCheck meleeAt(float distance, uint32_t tick)
    {
        AttackCheck c;
        c.attacker         = kPawn;
        c.target           = kGuard;
        c.attackerPos      = Vector3f{ 0.0f, 0.0f, 0.0f };
        c.targetPos        = Vector3f{ 0.0f, 0.0f, distance };
        c.targetAlive      = true;
        c.request.kind     = NetAttackKind::Melee;
        c.request.aimDir   = Vector3f{ 0.0f, 0.0f, 1.0f };
        c.request.hitPoint = Vector3f{ 0.0f, 1.4f, distance - 0.3f };
        c.request.amount   = HostWeaponStats{}.meleeDamage;
        c.request.tick     = tick;
        c.hostTick         = tick + 2;
        return c;
    }

    AttackCheck rangedAt(float distance, uint32_t tick)
    {
        AttackCheck c       = meleeAt(distance, tick);
        c.request.kind      = NetAttackKind::Ranged;
        c.request.aimOrigin = Vector3f{ 0.0f, 1.4f, 0.0f };
        c.request.hitPoint  = Vector3f{ 0.0f, 1.4f, distance };
        c.request.amount    = HostWeaponStats{}.rangedDamage;
        c.weaponSlot        = NetWeaponSlot::Projectile;
        return c;
    }

    AttackCheck parryAt(float distance, uint32_t hostTick)
    {
        AttackCheck c  = meleeAt(distance, hostTick);
        c.request.kind = NetAttackKind::Parry;
        c.hostTick     = hostTick;
        return c;
    }

    Entity makeBody(World& world, const Vector3f& pos, const Math::Quaternion& rot = Math::Quaternion::IDENTITY)
    {
        const Entity e = world.createEntity();
        world.emplace<TransformComponent>(e, pos, rot, Vector3f{ 1.0f, 1.0f, 1.0f });
        return e;
    }

    Entity makeGuard(World& world, const Vector3f& pos, AI::Alertness alert, const Vector3f& forward)
    {
        const Entity e = makeBody(world, pos);
        world.emplace<HealthComponent>(e);
        AiAgentComponent& ai = world.emplace<AiAgentComponent>(e);
        ai.forward           = forward;
        ai.aware.alertness   = alert;
        setInteractable(world, e, InteractKind::Guard, kInteractBodyRange);
        return e;
    }
} // namespace

TEST(HostAttackGate, AcceptsAMeleeSwingInReach)
{
    HostAttackGate gate;
    EXPECT_EQ(gate.check(meleeAt(2.0f, 100)), AttackVerdict::Accepted);
}

TEST(HostAttackGate, RejectsOutOfReachDeadTargetsAndBadKinds)
{
    HostAttackGate gate;
    EXPECT_EQ(gate.check(meleeAt(gate.rules().meleeReach + 0.5f, 100)), AttackVerdict::TooFar);
    AttackCheck dead = meleeAt(2.0f, 100);
    dead.targetAlive = false;
    EXPECT_EQ(gate.check(dead), AttackVerdict::TargetDead);
    AttackCheck none  = meleeAt(2.0f, 100);
    none.request.kind = NetAttackKind::None;
    EXPECT_EQ(gate.check(none), AttackVerdict::BadKind);
}

TEST(HostAttackGate, RejectsAMeleeHitPointAwayFromTheTarget)
{
    HostAttackGate gate;
    AttackCheck    c = meleeAt(2.0f, 100);
    c.request.hitPoint = Vector3f{ 0.0f, 1.4f, 30.0f };
    EXPECT_EQ(gate.check(c), AttackVerdict::HitTooFar);
}

TEST(HostAttackGate, RejectsAttacksThroughAWall)
{
    HostAttackGate      gate;
    const Math::AABox3f wall = Math::AABox3f::FromCenterExtents(Vector3f{ 0.0f, 1.5f, 1.0f }, Vector3f{ 3.0f, 2.0f, 0.2f });
    AttackCheck         c    = meleeAt(2.0f, 100);
    c.solids                 = &wall;
    c.solidCount             = 1;
    EXPECT_EQ(gate.check(c), AttackVerdict::Blocked);
    AttackCheck shot = rangedAt(20.0f, 100);
    shot.solids      = &wall;
    shot.solidCount  = 1;
    EXPECT_EQ(gate.check(shot), AttackVerdict::Blocked);
}

TEST(HostAttackGate, CooldownRunsOnTheClientTickPerAttackerAndIsSharedByMeleeAndRanged)
{
    HostAttackGate gate;
    const uint32_t cd = gate.rules().meleeCooldownTicks;
    EXPECT_EQ(gate.check(meleeAt(2.0f, 100)), AttackVerdict::Accepted);
    EXPECT_EQ(gate.check(meleeAt(2.0f, 101)), AttackVerdict::Cooldown);
    EXPECT_EQ(gate.check(meleeAt(2.0f, 100 + cd - 1)), AttackVerdict::Cooldown);
    // Switching weapons does not reset the clock.
    EXPECT_EQ(gate.check(rangedAt(20.0f, 101)), AttackVerdict::Cooldown);
    // Another attacker has its own clock.
    AttackCheck other = meleeAt(2.0f, 101);
    other.attacker    = kPawn + 1;
    EXPECT_EQ(gate.check(other), AttackVerdict::Accepted);
    EXPECT_EQ(gate.check(rangedAt(20.0f, 100 + cd)), AttackVerdict::Accepted);
    EXPECT_EQ(gate.check(meleeAt(2.0f, 100 + cd + 1)), AttackVerdict::Cooldown);
    // An older stamp than the last accepted one is not a fresh swing.
    EXPECT_EQ(gate.check(meleeAt(2.0f, 90)), AttackVerdict::Cooldown);
    gate.forget(kPawn);
    EXPECT_EQ(gate.check(meleeAt(2.0f, 90)), AttackVerdict::Accepted);
}

TEST(HostAttackGate, RangedChecksReachAimOriginAndHitPoint)
{
    HostAttackGate gate;
    EXPECT_EQ(gate.check(rangedAt(60.0f, 100)), AttackVerdict::Accepted);
    EXPECT_EQ(gate.check(rangedAt(gate.rules().rangedReach + 10.0f, 200)), AttackVerdict::TooFar);
    AttackCheck farAim       = rangedAt(20.0f, 300);
    farAim.request.aimOrigin = Vector3f{ 0.0f, 1.4f, 15.0f };
    EXPECT_EQ(gate.check(farAim), AttackVerdict::AimTooFar);
    AttackCheck farHit      = rangedAt(20.0f, 400);
    farHit.request.hitPoint = Vector3f{ 10.0f, 1.4f, 20.0f };
    EXPECT_EQ(gate.check(farHit), AttackVerdict::HitTooFar);
}

TEST(HostAttackGate, ParryNeedsARecentHostHitFromThatAttackerAndUsesItUp)
{
    HostAttackGate gate;
    EXPECT_EQ(gate.check(parryAt(2.0f, 100)), AttackVerdict::NoParryableHit);
    gate.noteHitOnPawn(kPawn, kGuard, 100);
    AttackCheck wrongSource = parryAt(2.0f, 101);
    wrongSource.target      = kGuard + 1;
    EXPECT_EQ(gate.check(wrongSource), AttackVerdict::NoParryableHit);
    EXPECT_EQ(gate.check(parryAt(2.0f, 101)), AttackVerdict::Accepted);
    EXPECT_EQ(gate.check(parryAt(2.0f, 102)), AttackVerdict::NoParryableHit);

    gate.noteHitOnPawn(kPawn, kGuard, 200);
    EXPECT_EQ(gate.check(parryAt(2.0f, 200 + gate.rules().parryWindowTicks + 1)), AttackVerdict::NoParryableHit);
    gate.noteHitOnPawn(kPawn, kGuard, 300);
    EXPECT_EQ(gate.check(parryAt(gate.rules().parryReach + 1.0f, 301)), AttackVerdict::TooFar);
}

TEST(HostAttackGate, DamageIsTheHostsOwnPerWeaponAndCharge)
{
    HostAttackGate  gate;
    const HostWeaponStats w{};
    EXPECT_FLOAT_EQ(gate.damageFor(NetAttackKind::Melee, false), w.meleeDamage);
    EXPECT_FLOAT_EQ(gate.damageFor(NetAttackKind::Ranged, false), w.rangedDamage);
    EXPECT_FLOAT_EQ(gate.damageFor(NetAttackKind::Melee, true), w.meleeDamage * w.chargedScale);
    EXPECT_FLOAT_EQ(gate.damageFor(NetAttackKind::Ranged, true), w.rangedDamage * w.chargedScale);
    EXPECT_FLOAT_EQ(gate.damageFor(NetAttackKind::Takedown, false), 0.0f);
    EXPECT_FLOAT_EQ(gate.damageFor(NetAttackKind::Parry, true), 0.0f);

    HostWeaponStats tuned = w;
    tuned.meleeDamage     = 20.0f;
    tuned.chargedScale    = 2.0f;
    gate.setWeapons(tuned);
    EXPECT_FLOAT_EQ(gate.damageFor(NetAttackKind::Melee, true), 40.0f);
    EXPECT_STREQ(attackVerdictName(AttackVerdict::Cooldown), "cooldown");
}

TEST(HostAttackGate, SetWeaponsIgnoresBadValuesAndMovesReach)
{
    HostAttackGate  gate;
    HostWeaponStats bad;
    bad.meleeDamage  = std::numeric_limits<float>::quiet_NaN();
    bad.rangedDamage = -5.0f;
    bad.rangedRange  = 0.0f;
    bad.meleeRange   = 4.0f;
    gate.setWeapons(bad);
    EXPECT_FLOAT_EQ(gate.weapons().meleeDamage, HostWeaponStats{}.meleeDamage);
    EXPECT_FLOAT_EQ(gate.weapons().rangedDamage, HostWeaponStats{}.rangedDamage);
    EXPECT_FLOAT_EQ(gate.weapons().rangedRange, HostWeaponStats{}.rangedRange);
    EXPECT_FLOAT_EQ(gate.rules().meleeReach, 4.0f + gate.rules().meleeReachSlack);
    EXPECT_FLOAT_EQ(gate.rules().rangedReach, HostWeaponStats{}.rangedRange + gate.rules().rangedReachSlack);
}

TEST(HostAttackGate, AcceptsAnHonestRangedShotAtFullRange)
{
    HostAttackGate gate;
    // The rifle's own maxRange: still a valid hit, at the weapon's damage.
    EXPECT_EQ(gate.check(rangedAt(HostWeaponStats{}.rangedRange, 100)), AttackVerdict::Accepted);
}

TEST(HostAttackGate, RefusesAnInflatedDamageClaim)
{
    HostAttackGate gate;
    // The exploit: 1000 (capped to 96 before) from 90 m.
    AttackCheck shot = rangedAt(90.0f, 100);
    shot.request.amount = 1000.0f;
    EXPECT_EQ(gate.check(shot), AttackVerdict::DamageMismatch);
    shot.request.amount = 96.0f;
    EXPECT_EQ(gate.check(shot), AttackVerdict::DamageMismatch);
    AttackCheck swing   = meleeAt(2.0f, 100);
    swing.request.amount = 64.0f;
    EXPECT_EQ(gate.check(swing), AttackVerdict::DamageMismatch);
    AttackCheck nan = meleeAt(2.0f, 100);
    nan.request.amount = std::numeric_limits<float>::quiet_NaN();
    EXPECT_EQ(gate.check(nan), AttackVerdict::DamageMismatch);
    AttackCheck inf = rangedAt(20.0f, 100);
    inf.request.amount = std::numeric_limits<float>::infinity();
    EXPECT_EQ(gate.check(inf), AttackVerdict::DamageMismatch);
    // A refused request spends no cooldown: the honest one right after is accepted.
    EXPECT_EQ(gate.check(meleeAt(2.0f, 100)), AttackVerdict::Accepted);
}

TEST(HostAttackGate, DamageClaimToleranceAndChargedScale)
{
    HostAttackGate gate;
    const HostWeaponStats w{};
    AttackCheck near = meleeAt(2.0f, 100);
    near.request.amount = w.meleeDamage * (1.0f + gate.rules().damageTolerance * 0.5f);
    EXPECT_EQ(gate.check(near), AttackVerdict::Accepted);

    // A charged swing is expected to claim the charged value; the plain value claimed as charged is fine,
    // the charged value claimed without the flag is not.
    AttackCheck chargedOk = meleeAt(2.0f, 200);
    chargedOk.request.flags  = NetAttackFlags::Charged;
    chargedOk.request.amount = w.meleeDamage * w.chargedScale;
    EXPECT_EQ(gate.check(chargedOk), AttackVerdict::Accepted);
    AttackCheck smuggled = meleeAt(2.0f, 300);
    smuggled.request.amount = w.meleeDamage * w.chargedScale;
    EXPECT_EQ(gate.check(smuggled), AttackVerdict::DamageMismatch);
    AttackCheck chargedHigh = meleeAt(2.0f, 400);
    chargedHigh.request.flags  = NetAttackFlags::Charged;
    chargedHigh.request.amount = w.meleeDamage * w.chargedScale * 2.0f;
    EXPECT_EQ(gate.check(chargedHigh), AttackVerdict::DamageMismatch);
}

TEST(HostAttackGate, ARangedRequestNeedsTheRifleInHand)
{
    HostAttackGate gate;
    // A client holding the sword that sends Ranged at 92 m.
    AttackCheck shot = rangedAt(HostWeaponStats{}.rangedRange, 100);
    shot.weaponSlot  = NetWeaponSlot::Melee;
    EXPECT_EQ(gate.check(shot), AttackVerdict::WrongWeapon);
    shot.weaponSlot = NetWeaponSlot::Throwable;
    EXPECT_EQ(gate.check(shot), AttackVerdict::WrongWeapon);
    AttackCheck swing = meleeAt(2.0f, 100);
    swing.weaponSlot  = NetWeaponSlot::Projectile;
    EXPECT_EQ(gate.check(swing), AttackVerdict::WrongWeapon);
    // Refusals spend no cooldown.
    EXPECT_EQ(gate.check(rangedAt(HostWeaponStats{}.rangedRange, 100)), AttackVerdict::Accepted);
}

TEST(HostAttackGate, ASwitchReportInTheGraceWindowAllowsEitherWeapon)
{
    HostAttackGate gate;
    const uint32_t grace = gate.rules().weaponSwitchGraceTicks;
    AttackCheck    swing = meleeAt(2.0f, 100); // hostTick 102
    swing.weaponSlot     = NetWeaponSlot::Projectile; // switched to the rifle after swinging
    swing.weaponSlotTick = 102 - grace;
    EXPECT_EQ(gate.check(swing), AttackVerdict::Accepted);

    AttackCheck late = meleeAt(2.0f, 200); // hostTick 202
    late.weaponSlot     = NetWeaponSlot::Projectile;
    late.weaponSlotTick = 202 - grace - 1;
    EXPECT_EQ(gate.check(late), AttackVerdict::WrongWeapon);

    // Tick 0 means the slot never changed, so early host ticks open no window.
    AttackCheck early = meleeAt(2.0f, 300);
    early.weaponSlot  = NetWeaponSlot::Projectile;
    early.hostTick    = 3;
    EXPECT_EQ(gate.check(early), AttackVerdict::WrongWeapon);
}

TEST(HostAttackGate, ARangedRoundThatLandedAfterASwitchAwayFromTheRifleIsAllowed)
{
    HostAttackGate gate;
    const uint32_t flight = gate.rules().rangedFlightTicks;
    ASSERT_GT(flight, gate.rules().weaponSwitchGraceTicks);

    // Fired with the rifle, swapped to the sword, lands 1.5 s later (30 ticks): past the 0.5 s grace.
    AttackCheck shot = rangedAt(40.0f, 100); // hostTick 102
    shot.weaponSlot        = NetWeaponSlot::Melee;
    shot.weaponSlotTick    = 102 - 30;
    shot.riflePutAway      = true;
    shot.riflePutAwayTick  = 102 - 30;
    EXPECT_EQ(gate.check(shot), AttackVerdict::Accepted);

    // The end of the flight window.
    AttackCheck edge = rangedAt(40.0f, 200);
    edge.weaponSlot       = NetWeaponSlot::Throwable;
    edge.riflePutAway     = true;
    edge.riflePutAwayTick = 202 - flight;
    EXPECT_EQ(gate.check(edge), AttackVerdict::Accepted);

    AttackCheck past = rangedAt(40.0f, 300);
    past.weaponSlot       = NetWeaponSlot::Throwable;
    past.riflePutAway     = true;
    past.riflePutAwayTick = 302 - flight - 1;
    EXPECT_EQ(gate.check(past), AttackVerdict::WrongWeapon);
}

TEST(HostAttackGate, TheFlightWindowIsForRangedOnlyAndNeedsTheRifleToHaveBeenHeld)
{
    HostAttackGate gate;
    // A sword-holder who never reported the rifle gets no flight window.
    AttackCheck never = rangedAt(40.0f, 100);
    never.weaponSlot = NetWeaponSlot::Melee;
    EXPECT_EQ(gate.check(never), AttackVerdict::WrongWeapon);

    // A melee request after the rifle was put away is not covered by the flight window.
    AttackCheck swing = meleeAt(2.0f, 100); // hostTick 102
    swing.weaponSlot       = NetWeaponSlot::Projectile;
    swing.weaponSlotTick   = 102 - 30;
    swing.riflePutAway     = true;
    swing.riflePutAwayTick = 102 - 30;
    EXPECT_EQ(gate.check(swing), AttackVerdict::WrongWeapon);

    // A tick in the future (out of order) opens nothing.
    AttackCheck future = rangedAt(40.0f, 200);
    future.weaponSlot       = NetWeaponSlot::Melee;
    future.riflePutAway     = true;
    future.riflePutAwayTick = 203;
    EXPECT_EQ(gate.check(future), AttackVerdict::WrongWeapon);
}

TEST(HostAttackGate, AChargedRifleClaimWithoutTheFlagIsRefusedAndThePlainValueIsAccepted)
{
    HostAttackGate        gate;
    const HostWeaponStats w{};
    // What the client used to send for a charged rifle shot: the charged amount, flag clear.
    AttackCheck stale = rangedAt(30.0f, 100);
    stale.request.amount = w.rangedDamage * w.chargedScale;
    EXPECT_EQ(gate.check(stale), AttackVerdict::DamageMismatch);

    AttackCheck flagged = rangedAt(30.0f, 200);
    flagged.request.flags  = NetAttackFlags::Charged;
    flagged.request.amount = w.rangedDamage * w.chargedScale;
    EXPECT_EQ(gate.check(flagged), AttackVerdict::Accepted);

    AttackCheck plain = rangedAt(30.0f, 300);
    plain.request.amount = w.rangedDamage;
    EXPECT_EQ(gate.check(plain), AttackVerdict::Accepted);
}

TEST(HostAttackGate, ChargedAttacksNeedTheHoldTimeSinceTheLastAttack)
{
    HostAttackGate gate;
    const uint32_t cd = gate.rules().chargedCooldownTicks;
    ASSERT_GT(cd, gate.rules().meleeCooldownTicks);
    const HostWeaponStats w{};
    auto charged = [&](uint32_t tick) {
        AttackCheck c        = meleeAt(2.0f, tick);
        c.request.flags      = NetAttackFlags::Charged;
        c.request.amount     = w.meleeDamage * w.chargedScale;
        return c;
    };
    EXPECT_EQ(gate.check(meleeAt(2.0f, 100)), AttackVerdict::Accepted);
    EXPECT_EQ(gate.check(charged(100 + gate.rules().meleeCooldownTicks)), AttackVerdict::Cooldown);
    EXPECT_EQ(gate.check(charged(100 + cd)), AttackVerdict::Accepted);
    // A plain attack is back on the normal cooldown right after.
    EXPECT_EQ(gate.check(meleeAt(2.0f, 100 + cd + gate.rules().meleeCooldownTicks)), AttackVerdict::Accepted);
}

namespace
{
    // A guard running straight away from the attacker at 0.5 m per host tick (10 m/s at 20 Hz),
    // recorded for host ticks 91..100; at tick 100 it stands at 5.0 m.
    void recordRetreat(HostAttackGate& gate)
    {
        for (uint32_t t = 91; t <= 100; ++t)
            gate.recordPose(kGuard, t, Vector3f{ 0.0f, 0.0f, 5.0f - 0.5f * static_cast<float>(100 - t) });
    }

    AttackCheck lateSwing(uint32_t viewTick, float seenAt)
    {
        AttackCheck c      = meleeAt(5.0f, viewTick); // host pose at arrival: 5.0 m
        c.hostTick         = 100;
        c.request.hitPoint = Vector3f{ 0.0f, 1.4f, seenAt - 0.3f };
        return c;
    }
} // namespace

TEST(HostLagComp, RewindTickIsTheViewTickClampedToTheWindow)
{
    HostAttackGate gate;
    ASSERT_EQ(gate.rules().rewindTicks, 5u); // 250 ms at 20 Hz
    EXPECT_EQ(gate.rewindTick(98, 100), 98u);
    EXPECT_EQ(gate.rewindTick(95, 100), 95u);
    EXPECT_EQ(gate.rewindTick(94, 100), 95u);
    EXPECT_EQ(gate.rewindTick(10, 100), 95u);
    EXPECT_EQ(gate.rewindTick(100, 100), 100u);
    EXPECT_EQ(gate.rewindTick(104, 100), 100u); // a view from the future is checked now
    EXPECT_EQ(gate.rewindTick(0xFFFFFFFEu, 2), 0xFFFFFFFEu); // across the tick wrap
    HostAttackRules wide;
    wide.rewindTicks = 50; // the history cap bounds any configured window
    HostAttackGate wideGate(wide);
    EXPECT_EQ(wideGate.rewindTick(0, 100), 100u - (HostAttackGate::kPoseHistoryCap - 1));
}

TEST(HostLagComp, PoseHistoryIsBoundedAndForgetsActorsThatStopReporting)
{
    HostAttackGate gate;
    for (uint32_t t = 1; t <= 40; ++t)
        gate.recordPose(kGuard, t, Vector3f{ static_cast<float>(t), 0.0f, 0.0f });
    Vector3f at;
    ASSERT_TRUE(gate.poseAt(kGuard, 38, at));
    EXPECT_FLOAT_EQ(at.x, 38.0f);
    // Only the last kPoseHistoryCap ticks are kept: an older tick gets the oldest kept pose.
    ASSERT_TRUE(gate.poseAt(kGuard, 1, at));
    EXPECT_FLOAT_EQ(at.x, static_cast<float>(40 - HostAttackGate::kPoseHistoryCap + 1));
    // Re-recording a tick replaces it.
    gate.recordPose(kGuard, 40, Vector3f{ -1.0f, 0.0f, 0.0f });
    ASSERT_TRUE(gate.poseAt(kGuard, 40, at));
    EXPECT_FLOAT_EQ(at.x, -1.0f);
    ASSERT_TRUE(gate.poseAt(kGuard, 39, at));
    EXPECT_FLOAT_EQ(at.x, 39.0f);
    EXPECT_FALSE(gate.poseAt(kGuard + 1, 40, at));

    gate.recordPose(kGuard + 1, 40, Vector3f{});
    EXPECT_EQ(gate.trackedActors(), 2u);
    gate.prunePoses(40 + gate.rules().rewindTicks);
    EXPECT_EQ(gate.trackedActors(), 2u);
    gate.prunePoses(40 + gate.rules().rewindTicks + 1);
    EXPECT_EQ(gate.trackedActors(), 0u);
}

TEST(HostLagComp, AcceptsAMeleeHitOnTheTargetWhereTheClientSawIt)
{
    // 200 ms behind, the client saw the guard at 3.0 m and swung; on arrival it is 5.0 m away.
    // Without history (stage 2) the host checks the arrival pose: out of reach.
    HostAttackGate plain;
    EXPECT_EQ(plain.check(lateSwing(96, 3.0f)), AttackVerdict::TooFar);

    HostAttackGate gate;
    recordRetreat(gate);
    Vector3f seen;
    ASSERT_TRUE(gate.poseAt(kGuard, 96, seen));
    EXPECT_FLOAT_EQ(seen.z, 3.0f);
    EXPECT_EQ(gate.check(lateSwing(96, 3.0f)), AttackVerdict::Accepted);

    // The claimed hit point must be on the rewound body, not the current one.
    HostAttackGate gate2;
    recordRetreat(gate2);
    EXPECT_EQ(gate2.check(lateSwing(96, 5.3f)), AttackVerdict::HitTooFar);
}

TEST(HostLagComp, ARewindNeverReachesPastTheWindow)
{
    HostAttackGate gate;
    recordRetreat(gate);
    // The client claims tick 91 (guard at 0.5 m); the view is clamped to tick 95, where it was at 2.5 m.
    Vector3f clamped;
    ASSERT_TRUE(gate.poseAt(kGuard, gate.rewindTick(91, 100), clamped));
    EXPECT_FLOAT_EQ(clamped.z, 2.5f);
    EXPECT_EQ(gate.check(lateSwing(91, 0.5f)), AttackVerdict::HitTooFar);

    // A faster target, 1 m per tick: at the clamp it was 5 m away, out of reach, though the client saw 1 m.
    HostAttackGate fast;
    for (uint32_t t = 91; t <= 100; ++t)
        fast.recordPose(kGuard, t, Vector3f{ 0.0f, 0.0f, 10.0f - static_cast<float>(100 - t) });
    AttackCheck c = lateSwing(91, 1.0f);
    c.targetPos   = Vector3f{ 0.0f, 0.0f, 10.0f };
    EXPECT_EQ(fast.check(c), AttackVerdict::TooFar);
}

TEST(HostLagComp, LineOfSightUsesTheRewoundPose)
{
    // A wall between the attacker and (3, 1): the guard stood in the open at (0, 3) until tick 97,
    // then stepped behind the wall.
    const Math::AABox3f wall = Math::AABox3f::FromCenterExtents(Vector3f{ 1.5f, 1.5f, 0.5f }, Vector3f{ 0.2f, 2.0f, 0.6f });
    auto                swingAt = [&](uint32_t viewTick, const Vector3f& seenAt) {
        AttackCheck c      = meleeAt(3.0f, viewTick);
        c.hostTick         = 100;
        c.targetPos        = Vector3f{ 3.0f, 0.0f, 1.0f };
        c.request.hitPoint = Vector3f{ seenAt.x, 1.4f, seenAt.z };
        c.solids           = &wall;
        c.solidCount       = 1;
        return c;
    };
    auto record = [](HostAttackGate& g) {
        for (uint32_t t = 95; t <= 100; ++t)
            g.recordPose(kGuard, t, t <= 97 ? Vector3f{ 0.0f, 0.0f, 3.0f } : Vector3f{ 3.0f, 0.0f, 1.0f });
    };

    HostAttackGate plain; // stage 2: the arrival pose is behind the wall
    EXPECT_EQ(plain.check(swingAt(96, Vector3f{ 3.0f, 0.0f, 1.0f })), AttackVerdict::Blocked);

    HostAttackGate gate;
    record(gate);
    EXPECT_EQ(gate.check(swingAt(96, Vector3f{ 0.0f, 0.0f, 2.8f })), AttackVerdict::Accepted);
    HostAttackGate late;
    record(late);
    EXPECT_EQ(late.check(swingAt(99, Vector3f{ 3.0f, 0.0f, 1.0f })), AttackVerdict::Blocked);
}

TEST(HostAttackGate, RangedLineOfSightAlwaysCrossesTheChests)
{
    // Aim slack 2.5 m plus hit slack 1.75 m still overlap when the chests are 3 m apart. A wall
    // at mid-range can sit between the bodies while a collapsed client segment stays entirely
    // on one side (and a segment under 5 cm is treated as clear).
    HostAttackGate      gate;
    const Math::AABox3f wall = Math::AABox3f::FromCenterExtents(Vector3f{ 0.0f, 1.5f, 1.5f }, Vector3f{ 3.0f, 2.0f, 0.15f });
    AttackCheck         shot = rangedAt(3.0f, 100);
    shot.solids              = &wall;
    shot.solidCount          = 1;
    // Both ends sit in the slack overlap, still on the near side of the wall (z=1.35..1.65).
    shot.request.aimOrigin   = Vector3f{ 0.0f, 1.4f, 1.28f };
    shot.request.hitPoint    = Vector3f{ 0.0f, 1.4f, 1.32f };
    EXPECT_EQ(gate.check(shot), AttackVerdict::Blocked);

    // The same collapsed segment with no wall is still accepted: the chests see each other.
    shot.solids     = nullptr;
    shot.solidCount = 0;
    EXPECT_EQ(gate.check(shot), AttackVerdict::Accepted);
}

TEST(HostAttackGate, CooldownAlsoRunsOnTheHostTick)
{
    HostAttackGate gate;
    const uint32_t cd    = gate.rules().meleeCooldownTicks;
    AttackCheck    first = meleeAt(2.0f, 80);
    first.hostTick       = 100;
    EXPECT_EQ(gate.check(first), AttackVerdict::Accepted);

    // Increasing view ticks inside the 20-tick age window, all arriving on the same host tick.
    for (const uint32_t view : { 80u + cd, 80u + 2u * cd, 80u + 3u * cd })
    {
        AttackCheck burst = meleeAt(2.0f, view);
        burst.hostTick    = 100;
        EXPECT_EQ(gate.check(burst), AttackVerdict::Cooldown);
    }

    // Host time has to advance by the cooldown too, even when the view tick has.
    AttackCheck soon = meleeAt(2.0f, 80 + cd);
    soon.hostTick    = 100 + cd - 1;
    EXPECT_EQ(gate.check(soon), AttackVerdict::Cooldown);

    AttackCheck ready = meleeAt(2.0f, 80 + cd);
    ready.hostTick    = 100 + cd;
    EXPECT_EQ(gate.check(ready), AttackVerdict::Accepted);
}

TEST(HostAttackGate, TakedownCooldownStartsOnlyOnceAccepted)
{
    HostAttackGate gate;
    auto           take = [](uint32_t view, uint32_t host) {
        AttackCheck c  = meleeAt(2.0f, view);
        c.request.kind = NetAttackKind::Takedown;
        c.hostTick     = host;
        return c;
    };
    EXPECT_EQ(gate.check(take(100, 102)), AttackVerdict::Accepted);
    // check() must not occupy the slot: a refused facing check would otherwise burn the cooldown.
    EXPECT_EQ(gate.check(take(101, 103)), AttackVerdict::Accepted);
    gate.noteAccepted(kPawn, NetAttackKind::Takedown, 100, 102);
    EXPECT_EQ(gate.check(take(101, 103)), AttackVerdict::Cooldown);
    EXPECT_EQ(gate.check(take(100 + gate.rules().takedownCooldownTicks, 102 + gate.rules().takedownCooldownTicks)), AttackVerdict::Accepted);
}

TEST(HostLagComp, TakedownReachAndLosUseTheArrivalPose)
{
    // A guard who was 4 m away (outside takedownReach 3.25 m) at the view tick, and is now at 2 m.
    auto record = [](HostAttackGate& g, float thenZ, float nowZ) {
        for (uint32_t t = 95; t <= 99; ++t)
            g.recordPose(kGuard, t, Vector3f{ 0.0f, 0.0f, thenZ });
        g.recordPose(kGuard, 100, Vector3f{ 0.0f, 0.0f, nowZ });
    };
    auto take = [](float nowZ, uint32_t viewTick) {
        AttackCheck c      = meleeAt(nowZ, viewTick);
        c.request.kind     = NetAttackKind::Takedown;
        c.hostTick         = 100;
        c.request.hitPoint = Vector3f{ 0.0f, 1.4f, nowZ };
        return c;
    };

    HostAttackGate inRangeNow;
    record(inRangeNow, 4.0f, 2.0f);
    EXPECT_EQ(inRangeNow.check(take(2.0f, 96)), AttackVerdict::Accepted);

    // The reverse: was in reach, has since stepped out. Refuse, and do not start the cooldown.
    HostAttackGate outNow;
    record(outNow, 2.0f, 4.0f);
    EXPECT_EQ(outNow.check(take(4.0f, 96)), AttackVerdict::TooFar);
    AttackCheck nowIn = take(2.0f, 100);
    nowIn.targetPos   = Vector3f{ 0.0f, 0.0f, 2.0f };
    EXPECT_EQ(outNow.check(nowIn), AttackVerdict::Accepted);
    outNow.noteAccepted(kPawn, NetAttackKind::Takedown, 100, 100);
    EXPECT_EQ(outNow.check(take(2.0f, 101)), AttackVerdict::Cooldown);
}

TEST(HostAttackGate, TakedownReachIsHorizontalPlusHeight)
{
    HostAttackGate gate;
    const float    reach = gate.rules().takedownReach;
    const float    cap   = gate.rules().takedownHeight;
    EXPECT_FLOAT_EQ(reach, 3.25f);
    EXPECT_FLOAT_EQ(cap, 1.2f);

    auto take = [](const Vector3f& target) {
        AttackCheck c      = meleeAt(2.0f, 100);
        c.request.kind     = NetAttackKind::Takedown;
        c.targetPos        = target;
        c.request.hitPoint = Vector3f{ target.x, target.y + 1.4f, target.z };
        return c;
    };

    // Horizontal 3.1 m is inside the 3.25 m slack, even though a 3 m 3D cap would refuse it.
    EXPECT_EQ(gate.check(take(Vector3f{ 0.0f, 0.0f, 3.1f })), AttackVerdict::Accepted);
    // A stair step: 2.9 m across, 1.2 m up, 3D about 3.14 m. The facing test allows this.
    EXPECT_EQ(gate.check(take(Vector3f{ 0.0f, 1.2f, 2.9f })), AttackVerdict::Accepted);
    EXPECT_EQ(gate.check(take(Vector3f{ 0.0f, cap + 0.01f, 2.9f })), AttackVerdict::TooFar);
    EXPECT_EQ(gate.check(take(Vector3f{ 0.0f, 0.0f, reach + 0.01f })), AttackVerdict::TooFar);
}

TEST(HostTakedown, AllowedOnlyFromBehindAnUnalertedGuard)
{
    World        world;
    const Entity pawn  = makeBody(world, Vector3f{ 0.0f, 0.0f, 0.0f });
    const Entity calm  = makeGuard(world, Vector3f{ 0.0f, 0.0f, 1.5f }, AI::Alertness::Calm, Vector3f{ 0.0f, 0.0f, 1.0f });
    EXPECT_TRUE(takedownAllowed(world, pawn, calm, 2.5f, 1.2f, -0.2f));
    world.get<AiAgentComponent>(calm)->forward = Vector3f{ 0.0f, 0.0f, -1.0f };
    EXPECT_FALSE(takedownAllowed(world, pawn, calm, 2.5f, 1.2f, -0.2f));
    world.get<AiAgentComponent>(calm)->forward         = Vector3f{ 0.0f, 0.0f, 1.0f };
    world.get<AiAgentComponent>(calm)->aware.alertness = AI::Alertness::Alert;
    EXPECT_FALSE(takedownAllowed(world, pawn, calm, 2.5f, 1.2f, -0.2f));
    const Entity farGuard = makeGuard(world, Vector3f{ 0.0f, 0.0f, 6.0f }, AI::Alertness::Calm, Vector3f{ 0.0f, 0.0f, 1.0f });
    EXPECT_FALSE(takedownAllowed(world, pawn, farGuard, 2.5f, 1.2f, -0.2f));
}

TEST(HostTakedown, ClientPicksTheHunterReplicaItStandsBehind)
{
    World        world;
    const Entity pawn   = makeBody(world, Vector3f{ 0.0f, 0.0f, 0.0f });
    const Entity facing = makeBody(world, Vector3f{ 0.0f, 0.0f, 1.5f }, Math::Quaternion::FromLookRotation(Vector3f{ 0.0f, 0.0f, -1.0f }, Vector3f::Y_AXIS));
    markReplicaActor(world, facing, false);
    EXPECT_FALSE(findReplicaTakedownTarget(world, pawn, true).valid());
    const Entity away = makeBody(world, Vector3f{ 0.5f, 0.0f, 1.5f }, Math::Quaternion::IDENTITY);
    markReplicaActor(world, away, false);
    EXPECT_EQ(findReplicaTakedownTarget(world, pawn, true), away);
    world.get<ReplicaActorComponent>(away)->dead = true;
    EXPECT_FALSE(findReplicaTakedownTarget(world, pawn, true).valid());
    const Entity wolf = makeBody(world, Vector3f{ -0.5f, 0.0f, 1.5f }, Math::Quaternion::IDENTITY);
    markReplicaActor(world, wolf, true);
    EXPECT_FALSE(findReplicaTakedownTarget(world, pawn, true).valid());
}
