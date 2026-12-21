#include <gtest/gtest.h>

#include "Character/Health.h"
#include "Character/HealthComponent.h"
#include "Character/HitReaction.h"
#include "Combat/ArmorComponent.h"
#include "Combat/AttackDef.h"
#include "Combat/CombatSystem.h"
#include "Combat/DefenseComponent.h"
#include "Combat/HitSet.h"
#include "Combat/JumpAttackResolve.h"
#include "Combat/PlayerMode.h"
#include "Combat/PoiseComponent.h"
#include "Combat/SpellCaster.h"
#include "Combat/StatusDot.h"
#include "Combat/StatusEffectComponent.h"
#include "Combat/WeaponHitAdapter.h"
#include "ECS/Components.h"
#include "ECS/World.h"
#include "Math/MathHelper.h"

using namespace Dark;
using namespace Dark::Combat;
using namespace Dark::Math;

namespace
{
    DamageEvent makeHit(float amount, DamageType type = DamageType::Laceration)
    {
        DamageEvent ev{};
        ev.amount   = amount;
        ev.type     = type;
        ev.hitDir   = Vector3f{ 0.0f, 0.0f, 1.0f };
        ev.flags    = DamageFlags::CanBlock | DamageFlags::CanParry;
        return ev;
    }
}

TEST(Combat_KnockbackOverride, ReplacesSeverityShove)
{
    CombatSystem sys;
    Health       hp{ HealthSettings{ 100.0f, 0.0f, 99.0f } };
    HitReaction  hit{};
    DamageEvent  ev          = makeHit(22.0f);
    ev.knockbackMetres       = 2.4f;
    ev.knockbackSeconds      = 0.22f;
    sys.resolveDirect(ev, &hp, &hit, nullptr, nullptr, nullptr, nullptr, nullptr, 100.0f);
    EXPECT_NEAR(hit.settings().knockbackDistance, 2.4f, 1.0e-4f);
    EXPECT_NEAR(hit.settings().knockbackSeconds, 0.22f, 1.0e-4f);
    EXPECT_NEAR(hit.knockbackRemaining(), 2.4f, 1.0e-4f);
}

TEST(Combat_TrueIgnoresArmor, FinalEqualsAmount)
{
    CombatSystem sys;
    Health       hp{ HealthSettings{ 100.0f, 0.0f, 99.0f } };
    ArmorComponent armor{};
    armor.stats.armor = 1000.0f;
    DamageEvent         ev = makeHit(40.0f, DamageType::Laceration);
    ev.flags              = DamageFlags::IgnoresArmor;
    const ResolveResult r = sys.resolveDirect(ev, &hp, nullptr, nullptr, &armor, nullptr, nullptr, nullptr, hp.maxHp());
    EXPECT_TRUE(r.applied);
    EXPECT_FLOAT_EQ(r.finalDamage, 40.0f);
    EXPECT_FLOAT_EQ(hp.hp(), 60.0f);
}

TEST(Combat_HyperbolicArmor_Mid, DrMatchesCurveAndCap)
{
    // A=100, K=100 → DR=0.5 → final=50 from 100.
    EXPECT_NEAR(hyperbolicDamageReduction(100.0f), 0.5f, 1.0e-5f);
    EXPECT_NEAR(mitigatePhysical(100.0f, 100.0f, 0.0f), 50.0f, 1.0e-4f);

    // Cap: huge armor still ≤ 0.75 DR.
    const float drHuge = hyperbolicDamageReduction(1.0e6f);
    EXPECT_NEAR(drHuge, kDamageReductionCap, 1.0e-5f);
    EXPECT_NEAR(mitigatePhysical(100.0f, 1.0e6f, 0.0f), 25.0f, 1.0e-3f);

    CombatSystem sys;
    Health       hp{ HealthSettings{ 200.0f, 0.0f, 99.0f } };
    ArmorComponent armor{};
    armor.stats.armor     = 100.0f;
    DamageEvent         ev = makeHit(100.0f, DamageType::Laceration);
    const ResolveResult r = sys.resolveDirect(ev, &hp, nullptr, nullptr, &armor, nullptr, nullptr, nullptr, hp.maxHp());
    EXPECT_NEAR(r.finalDamage, 50.0f, 1.0e-3f);
}

TEST(Combat_ArmorPen_ReducesA, HigherFinalThanNoPen)
{
    const float noPen = mitigatePhysical(100.0f, 100.0f, 0.0f);
    const float pen   = mitigatePhysical(100.0f, 100.0f, 0.5f); // A_eff=50 → DR=1/3 → ~66.67
    EXPECT_GT(pen, noPen);
    EXPECT_NEAR(pen, 100.0f * (100.0f / (50.0f + 100.0f)), 1.0e-3f);

    CombatSystem sys;
    Health       hpA{ HealthSettings{ 200.0f, 0.0f, 99.0f } };
    Health       hpB{ HealthSettings{ 200.0f, 0.0f, 99.0f } };
    ArmorComponent armor{};
    armor.stats.armor = 100.0f;
    DamageEvent a     = makeHit(100.0f);
    DamageEvent b     = makeHit(100.0f);
    b.armorPen        = 0.5f;
    const float fa    = sys.resolveDirect(a, &hpA, nullptr, nullptr, &armor, nullptr, nullptr, nullptr, 200.0f).finalDamage;
    const float fb    = sys.resolveDirect(b, &hpB, nullptr, nullptr, &armor, nullptr, nullptr, nullptr, 200.0f).finalDamage;
    EXPECT_GT(fb, fa);
}

TEST(Combat_ElementalResist, FireTimesOneMinusR)
{
    ArmorStats stats{};
    stats.resist[static_cast<size_t>(DamageType::Burning)] = 0.40f;
    EXPECT_NEAR(mitigateTyped(100.0f, DamageType::Burning, stats, 0.0f, false), 60.0f, 1.0e-4f);

    CombatSystem sys;
    Health       hp{ HealthSettings{ 100.0f, 0.0f, 99.0f } };
    ArmorComponent armor{};
    armor.stats = stats;
    DamageEvent         ev = makeHit(50.0f, DamageType::Burning);
    const ResolveResult r = sys.resolveDirect(ev, &hp, nullptr, nullptr, &armor, nullptr, nullptr, nullptr, 100.0f);
    EXPECT_NEAR(r.finalDamage, 30.0f, 1.0e-3f);
}

TEST(Combat_ElementalResist, HazardTypesUseResist)
{
    EXPECT_EQ(kDamageTypeCount, 13u);
    const DamageType hazards[] = {
        DamageType::Burning, DamageType::Blinding, DamageType::Electrocution, DamageType::Radiation, DamageType::Asphyxiation, DamageType::Acoustic, DamageType::Poison,
    };
    ArmorStats stats{};
    for (const DamageType type : hazards)
    {
        EXPECT_TRUE(isElemental(type));
        stats.resist[static_cast<size_t>(type)] = 0.25f;
        EXPECT_NEAR(mitigateTyped(100.0f, type, stats, 0.0f, false), 75.0f, 1.0e-4f);
        stats.resist[static_cast<size_t>(type)] = 0.0f;
    }
}

TEST(Combat_IFrame_DropsEvent, AppliedFalse)
{
    CombatSystem sys;
    Health       hp{ HealthSettings{ 100.0f, 0.0f, 99.0f } };
    DefenseComponent def{};
    def.beginIFrame(0.5f);
    DamageEvent ev = makeHit(25.0f);
    const ResolveResult r = sys.resolveDirect(ev, &hp, nullptr, &def, nullptr, nullptr, nullptr, nullptr, 100.0f);
    EXPECT_TRUE(r.iframe);
    EXPECT_FALSE(r.applied);
    EXPECT_FLOAT_EQ(hp.hp(), 100.0f);
}

TEST(Combat_Block_ArcAndMitigation, OutsideFullInsideReduced)
{
    CombatSystem sys;
    Health       hpIn{ HealthSettings{ 100.0f, 0.0f, 99.0f } };
    Health       hpOut{ HealthSettings{ 100.0f, 0.0f, 99.0f } };
    DefenseComponent def{};
    def.blocking         = true;
    def.blockArcDeg      = 120.0f;
    def.stamina          = 100.0f;
    def.blockStaminaCost = 10.0f;
    ArmorComponent armor{};
    armor.stats.blockMitigation = 0.5f;

    Vector3f facing{ 0.0f, 0.0f, 1.0f }; // look +Z
    // Frontal hit: attacker in front → hitDir +Z (attacker→victim along +Z means attack from -Z... 
    // facing +Z, fromAttacker = -hitDir. For frontal, fromAttacker should align with facing → hitDir = -facing = -Z
    DamageEvent frontal = makeHit(40.0f);
    frontal.hitDir      = Vector3f{ 0.0f, 0.0f, -1.0f };
    DefenseComponent defIn = def;
    const ResolveResult rin = sys.resolveDirect(frontal, &hpIn, nullptr, &defIn, &armor, nullptr, nullptr, &facing, 100.0f);
    EXPECT_TRUE(rin.blocked);
    EXPECT_NEAR(rin.finalDamage, 20.0f, 1.0e-3f); // 40 * 0.5 block, no armor
    EXPECT_NEAR(defIn.stamina, 90.0f, 1.0e-3f);

    DamageEvent rear = makeHit(40.0f);
    rear.hitDir      = Vector3f{ 0.0f, 0.0f, 1.0f }; // from behind
    DefenseComponent defOut = def;
    const ResolveResult rout = sys.resolveDirect(rear, &hpOut, nullptr, &defOut, &armor, nullptr, nullptr, &facing, 100.0f);
    EXPECT_FALSE(rout.blocked);
    EXPECT_NEAR(rout.finalDamage, 40.0f, 1.0e-3f);
    EXPECT_NEAR(defOut.stamina, 100.0f, 1.0e-3f);
}

TEST(Combat_PerfectParry, NegatesAndFlags)
{
    CombatSystem sys;
    Health       hp{ HealthSettings{ 100.0f, 0.0f, 99.0f } };
    DefenseComponent def{};
    def.beginParryWindow(0.2f);
    def.blockArcDeg = 140.0f;
    Vector3f facing{ 0.0f, 0.0f, 1.0f };
    DamageEvent ev = makeHit(50.0f);
    ev.hitDir      = Vector3f{ 0.0f, 0.0f, -1.0f };
    const ResolveResult r = sys.resolveDirect(ev, &hp, nullptr, &def, nullptr, nullptr, nullptr, &facing, 100.0f);
    EXPECT_TRUE(r.parried);
    EXPECT_TRUE(r.applied);
    EXPECT_FLOAT_EQ(r.finalDamage, 0.0f);
    EXPECT_FLOAT_EQ(hp.hp(), 100.0f);
}

TEST(Combat_PoiseBreak_ForcesStagger, SeverityAtLeastCritical)
{
    CombatSystem sys;
    Health       hp{ HealthSettings{ 100.0f, 0.0f, 99.0f } };
    PoiseComponent poise{};
    poise.maxPoise = 20.0f;
    poise.poise    = 20.0f;
    HitReaction hit{};
    DamageEvent ev = makeHit(5.0f); // ~5% → Light, but poise break upgrades
    ev.poiseDamage = 25.0f;
    const ResolveResult r = sys.resolveDirect(ev, &hp, &hit, nullptr, nullptr, &poise, nullptr, nullptr, 100.0f);
    EXPECT_TRUE(r.poiseBroke);
    EXPECT_GE(static_cast<int>(r.severity), static_cast<int>(Severity::Critical));
    EXPECT_TRUE(hit.stunned());
}

TEST(Combat_HitSet_NoDoubleHit, SecondOverlapIgnored)
{
    HitSet set;
    Entity a{ makeEntityID(1, 1) };
    Entity b{ makeEntityID(2, 1) };
    EXPECT_TRUE(set.tryAdd(a));
    EXPECT_FALSE(set.tryAdd(a));
    EXPECT_TRUE(set.tryAdd(b));
    EXPECT_EQ(set.count(), 2u);
    set.clear();
    EXPECT_TRUE(set.tryAdd(a));
}

TEST(Combat_CcDr_SecondHalf_ThirdImmune, DurationsMatchTable)
{
    StatusEffectComponent st{};
    const float d1 = st.applyCc(CcCategory::Stun, 2.0f, true, 1, 1.0f);
    EXPECT_NEAR(d1, 2.0f, 1.0e-4f);
    const float d2 = st.applyCc(CcCategory::Stun, 2.0f, true, 1, 1.0f);
    EXPECT_NEAR(d2, 1.0f, 1.0e-4f);
    const float d3 = st.applyCc(CcCategory::Stun, 2.0f, true, 1, 1.0f);
    EXPECT_NEAR(d3, 0.0f, 1.0e-4f);

    CombatSystem sys;
    Health       hp{ HealthSettings{ 100.0f, 0.0f, 99.0f } };
    StatusEffectComponent st2{};
    DamageEvent ev = makeHit(1.0f);
    ev.flags |= DamageFlags::HardCc;
    ev.statusDuration = 2.0f;
    auto r1 = sys.resolveDirect(ev, &hp, nullptr, nullptr, nullptr, nullptr, &st2, nullptr, 100.0f);
    auto r2 = sys.resolveDirect(ev, &hp, nullptr, nullptr, nullptr, nullptr, &st2, nullptr, 100.0f);
    auto r3 = sys.resolveDirect(ev, &hp, nullptr, nullptr, nullptr, nullptr, &st2, nullptr, 100.0f);
    EXPECT_NEAR(r1.ccDuration, 2.0f, 1.0e-4f);
    EXPECT_NEAR(r2.ccDuration, 1.0f, 1.0e-4f);
    EXPECT_NEAR(r3.ccDuration, 0.0f, 1.0e-4f);
}

TEST(Combat_SeverityBands, NormMapsToExpected)
{
    EXPECT_EQ(severityFromNormalized(0.01f, false, false), Severity::Tick);
    EXPECT_EQ(severityFromNormalized(0.05f, false, false), Severity::Light);
    EXPECT_EQ(severityFromNormalized(0.12f, false, false), Severity::Medium);
    EXPECT_EQ(severityFromNormalized(0.25f, false, false), Severity::Heavy);
    EXPECT_EQ(severityFromNormalized(0.40f, false, false), Severity::Critical);
    EXPECT_EQ(severityFromNormalized(0.05f, true, false), Severity::Critical);
    EXPECT_EQ(severityFromNormalized(0.01f, false, true), Severity::Fatal);

    const HitReactionSettings heavy = hitReactionForSeverity(Severity::Heavy);
    const HitReactionSettings light = hitReactionForSeverity(Severity::Light);
    EXPECT_GT(heavy.stunSeconds, light.stunSeconds);
    EXPECT_GT(heavy.knockbackDistance, light.knockbackDistance);
}

TEST(Spell_InterruptOnHardCc, ChannelCancelled)
{
    SpellDef def{};
    def.windupSeconds    = 0.5f;
    def.channelSeconds   = 1.0f;
    def.releaseSeconds   = 0.05f;
    def.recoverySeconds  = 0.1f;
    def.manaCost         = 10.0f;
    def.commitCostOnRelease = true;
    def.interruptPolicy  = SpellInterruptPolicy::HardCc;
    SpellCaster caster{ def };
    caster.setMana(100.0f, 100.0f);
    SpellCastRequest req{};
    req.origin    = Vector3f{ 0, 0, 0 };
    req.direction = Vector3f{ 0, 0, 1 };
    ASSERT_TRUE(caster.beginCast(req));
    EXPECT_EQ(caster.phase(), SpellPhase::Windup);
    caster.tick(0.6f);
    EXPECT_EQ(caster.phase(), SpellPhase::Channel);
    EXPECT_TRUE(caster.interrupt(true));
    EXPECT_EQ(caster.phase(), SpellPhase::Idle);
    EXPECT_FALSE(caster.interrupt(true)); // already idle
}

TEST(Spell_ProjectileResolvePath, BuildsDamageEvent)
{
    SpellDef def{};
    def.windupSeconds       = 0.0f;
    def.channelSeconds      = 0.0f;
    def.releaseSeconds      = 0.0f;
    def.recoverySeconds     = 0.0f;
    def.manaCost            = 5.0f;
    def.commitCostOnRelease = true;
    def.targeting           = SpellTargeting::Projectile;
    def.damage              = 22.0f;
    def.damageType          = DamageType::Burning;
    def.projectileSpeed     = 50.0f;
    def.range               = 10.0f;
    SpellCaster caster{ def };
    caster.setMana(50.0f, 50.0f);
    SpellCastRequest req{};
    req.caster    = Entity{ makeEntityID(1, 1) };
    req.origin    = Vector3f{ 0, 0, 0 };
    req.direction = Vector3f{ 0, 0, 1 };
    ASSERT_TRUE(caster.beginCast(req));
    caster.tick(0.001f); // windup→release→spawn→recovery
    caster.tick(0.001f);
    EXPECT_TRUE(caster.projectile().alive);
    Entity target{ makeEntityID(2, 1) };
    DamageEvent out{};
    // Place target at projectile position
    ASSERT_TRUE(caster.tryResolveProjectileHit(target, caster.projectile().pos, 1.0f, out));
    EXPECT_EQ(out.target.id(), target.id());
    EXPECT_FLOAT_EQ(out.amount, 22.0f);
    EXPECT_EQ(out.type, DamageType::Burning);
}

TEST(CombatSystem_GodMode, IgnoresDamageHitReactionAndDots)
{
    World world;
    Entity player = world.createEntity();
    Entity attacker = world.createEntity();

    HealthComponent playerHp{};
    playerHp.health = Health{ HealthSettings{ 100.0f, 0.0f, 99.0f } };
    world.emplace<HealthComponent>(player, std::move(playerHp));
    world.emplace<HitReactionComponent>(player);

    HealthComponent attackerHp{};
    attackerHp.health = Health{ HealthSettings{ 40.0f, 0.0f, 99.0f } };
    world.emplace<HealthComponent>(attacker, std::move(attackerHp));

    PlayerModeComponent mode{};
    mode.godMode = true;
    world.emplace<PlayerModeComponent>(player, mode);

    CombatSystem sys;
    DamageEvent ev = makeHit(40.0f);
    ev.source      = attacker;
    ev.target      = player;
    const ResolveResult hit = sys.resolve(world, ev);
    EXPECT_FALSE(hit.applied);
    EXPECT_TRUE(hit.iframe);
    EXPECT_FLOAT_EQ(world.get<HealthComponent>(player)->health.hp(), 100.0f);
    EXPECT_FALSE(world.get<HitReactionComponent>(player)->hit.stunned());
    EXPECT_TRUE(world.get<HealthComponent>(attacker)->health.alive());

    DamageEvent dot = makeHit(12.0f);
    dot.source      = attacker;
    dot.target      = player;
    dot.flags       = DamageFlags::DotTick;
    const ResolveResult dotted = sys.resolve(world, dot);
    EXPECT_FALSE(dotted.applied);
    EXPECT_FLOAT_EQ(world.get<HealthComponent>(player)->health.hp(), 100.0f);
    EXPECT_TRUE(world.get<HealthComponent>(attacker)->health.alive());
}

TEST(CombatSystem_ReaperMode, KillsAttackerWithoutHurtingPlayer)
{
    World world;
    Entity player = world.createEntity();
    Entity attacker = world.createEntity();

    HealthComponent playerHp{};
    playerHp.health = Health{ HealthSettings{ 100.0f, 0.0f, 99.0f } };
    world.emplace<HealthComponent>(player, std::move(playerHp));
    world.emplace<HitReactionComponent>(player);

    HealthComponent attackerHp{};
    attackerHp.health = Health{ HealthSettings{ 40.0f, 0.0f, 99.0f } };
    world.emplace<HealthComponent>(attacker, std::move(attackerHp));
    world.emplace<HitReactionComponent>(attacker);

    PlayerModeComponent mode{};
    mode.reaperMode = true;
    world.emplace<PlayerModeComponent>(player, mode);

    CombatSystem sys;
    DamageEvent ev = makeHit(40.0f);
    ev.source      = attacker;
    ev.target      = player;
    const ResolveResult hit = sys.resolve(world, ev);
    EXPECT_FALSE(hit.applied);
    EXPECT_TRUE(hit.iframe);
    EXPECT_FLOAT_EQ(world.get<HealthComponent>(player)->health.hp(), 100.0f);
    EXPECT_FALSE(world.get<HitReactionComponent>(player)->hit.stunned());
    EXPECT_FALSE(world.get<HealthComponent>(attacker)->health.alive());

    HealthComponent freshHp{};
    freshHp.health = Health{ HealthSettings{ 40.0f, 0.0f, 99.0f } };
    world.emplace<HealthComponent>(attacker, std::move(freshHp));
    DamageEvent sourceless = makeHit(40.0f);
    sourceless.target      = player;
    sys.resolve(world, sourceless);
    EXPECT_FLOAT_EQ(world.get<HealthComponent>(player)->health.hp(), 100.0f);
    EXPECT_TRUE(world.get<HealthComponent>(attacker)->health.alive());
}

TEST(CombatSystem_PlayerModeOff, StillDamages)
{
    World world;
    Entity player = world.createEntity();
    HealthComponent playerHp{};
    playerHp.health = Health{ HealthSettings{ 100.0f, 0.0f, 99.0f } };
    world.emplace<HealthComponent>(player, std::move(playerHp));
    world.emplace<PlayerModeComponent>(player);

    CombatSystem sys;
    DamageEvent ev = makeHit(10.0f, DamageType::Laceration);
    ev.target      = player;
    const ResolveResult r = sys.resolve(world, ev);
    EXPECT_TRUE(r.applied);
    EXPECT_NEAR(world.get<HealthComponent>(player)->health.hp(), 90.0f, 1.0e-3f);
}

TEST(CombatSystem_WorldResolve, UsesHealthComponent)
{
    World world;
    Entity target = world.createEntity();
    HealthComponent hc{};
    hc.health = Health{ HealthSettings{ 80.0f, 0.0f, 99.0f } };
    world.emplace<HealthComponent>(target, std::move(hc));
    world.emplace<ArmorComponent>(target);

    CombatSystem sys;
    DamageEvent ev = makeHit(10.0f, DamageType::Laceration);
    ev.target      = target;
    const ResolveResult r = sys.resolve(world, ev);
    EXPECT_TRUE(r.applied);
    EXPECT_FLOAT_EQ(r.finalDamage, 10.0f);
    EXPECT_NEAR(world.get<HealthComponent>(target)->health.hp(), 70.0f, 1.0e-3f);
}

TEST(AttackDef_Defaults, MeleePayloadFieldsPresent)
{
    AttackDef a{};
    a.damage      = 16.0f;
    a.type        = DamageType::Crush;
    a.poiseDamage = 20.0f;
    a.armorPen    = 0.1f;
    EXPECT_EQ(a.type, DamageType::Crush);
    EXPECT_GT(a.poiseDamage, 0.0f);
    EXPECT_EQ(a.statusId, 0);
    EXPECT_FLOAT_EQ(a.statusDuration, 0.0f);
    EXPECT_FLOAT_EQ(a.statusMagnitude, 0.0f);
}

TEST(Combat_HardCc_StunsWithoutKnockdown, MapsToStunNotKnockdown)
{
    CombatSystem sys;
    Health       hp{ HealthSettings{ 100.0f, 0.0f, 99.0f } };
    StatusEffectComponent st{};
    DamageEvent ev = makeHit(1.0f);
    ev.flags           = DamageFlags::HardCc;
    ev.statusDuration  = 2.0f;
    const ResolveResult r = sys.resolveDirect(ev, &hp, nullptr, nullptr, nullptr, nullptr, &st, nullptr, 100.0f);
    EXPECT_NEAR(r.ccDuration, 2.0f, 1.0e-4f);
    EXPECT_TRUE(st.hasCategory(CcCategory::Stun));
    EXPECT_TRUE(st.hasHardCc());
    EXPECT_FALSE(st.knockedDown());
}

TEST(Combat_KnockdownOnly_AppliesKnockdown, NoHardCcBit)
{
    CombatSystem sys;
    Health       hp{ HealthSettings{ 100.0f, 0.0f, 99.0f } };
    StatusEffectComponent st{};
    HitReaction  hit{};
    DamageEvent ev = makeHit(1.0f);
    ev.flags = DamageFlags::Knockdown;
    const ResolveResult r = sys.resolveDirect(ev, &hp, &hit, nullptr, nullptr, nullptr, &st, nullptr, 100.0f);
    EXPECT_NEAR(r.ccDuration, 1.4f, 1.0e-4f);
    EXPECT_TRUE(st.knockedDown());
    EXPECT_TRUE(st.hasHardCc());
    EXPECT_FALSE(st.hasCategory(CcCategory::Stun));
    EXPECT_TRUE(hit.stunned());
    EXPECT_NEAR(hit.stunRemaining(), 1.4f, 1.0e-4f);
}

TEST(Combat_KnockdownAndHardCc_AppliesKnockdown, LongHitReactionStun)
{
    CombatSystem sys;
    Health       hp{ HealthSettings{ 100.0f, 0.0f, 99.0f } };
    StatusEffectComponent st{};
    HitReaction  hit{};
    DamageEvent ev = makeHit(32.0f);
    ev.flags            = DamageFlags::HardCc | DamageFlags::Knockdown;
    ev.statusDuration   = 1.4f;
    ev.statusMagnitude  = 3.5f;
    const ResolveResult r = sys.resolveDirect(ev, &hp, &hit, nullptr, nullptr, nullptr, &st, nullptr, 100.0f);
    EXPECT_NEAR(r.ccDuration, 1.4f, 1.0e-4f);
    EXPECT_TRUE(st.knockedDown());
    EXPECT_TRUE(st.hasHardCc());
    EXPECT_FALSE(st.hasCategory(CcCategory::Stun));
    EXPECT_TRUE(hit.stunned());
    EXPECT_NEAR(hit.stunRemaining(), 1.4f, 1.0e-4f);
    EXPECT_NEAR(hit.settings().knockbackDistance, 3.5f, 1.0e-4f);
    EXPECT_NEAR(hit.settings().knockbackSeconds, 0.22f, 1.0e-4f);
    EXPECT_TRUE(hit.settings().horizontalOnly);

    StatusEffectComponent stSoft{};
    HitReaction           hitSoft{};
    Health                hpSoft{ HealthSettings{ 100.0f, 0.0f, 99.0f } };
    DamageEvent mixed = makeHit(1.0f);
    mixed.flags = DamageFlags::SoftCc | DamageFlags::Knockdown;
    const ResolveResult rm = sys.resolveDirect(mixed, &hpSoft, &hitSoft, nullptr, nullptr, nullptr, &stSoft, nullptr, 100.0f);
    EXPECT_TRUE(stSoft.knockedDown());
    EXPECT_FALSE(stSoft.hasCategory(CcCategory::Root));
    EXPECT_NEAR(rm.ccDuration, 1.4f, 1.0e-4f);
    EXPECT_NEAR(hitSoft.settings().knockbackDistance, 2.4f, 1.0e-4f);
}

TEST(Combat_KnockdownDr_IndependentOfStun, ThirdImmuneInWindow)
{
    CombatSystem sys;
    Health       hp{ HealthSettings{ 100.0f, 0.0f, 99.0f } };
    StatusEffectComponent st{};
    DamageEvent stun = makeHit(1.0f);
    stun.flags          = DamageFlags::HardCc;
    stun.statusDuration = 2.0f;
    EXPECT_NEAR(sys.resolveDirect(stun, &hp, nullptr, nullptr, nullptr, nullptr, &st, nullptr, 100.0f).ccDuration, 2.0f, 1.0e-4f);
    EXPECT_NEAR(sys.resolveDirect(stun, &hp, nullptr, nullptr, nullptr, nullptr, &st, nullptr, 100.0f).ccDuration, 1.0f, 1.0e-4f);
    EXPECT_NEAR(sys.resolveDirect(stun, &hp, nullptr, nullptr, nullptr, nullptr, &st, nullptr, 100.0f).ccDuration, 0.0f, 1.0e-4f);

    HitReaction hit{};
    DamageEvent kd = makeHit(32.0f);
    kd.flags          = DamageFlags::Knockdown;
    kd.statusDuration = 1.4f;
    const ResolveResult k1 = sys.resolveDirect(kd, &hp, &hit, nullptr, nullptr, nullptr, &st, nullptr, 100.0f);
    EXPECT_NEAR(k1.ccDuration, 1.4f, 1.0e-4f);
    EXPECT_TRUE(st.knockedDown());
    EXPECT_NEAR(hit.stunRemaining(), 1.4f, 1.0e-4f);

    const ResolveResult k2 = sys.resolveDirect(kd, &hp, &hit, nullptr, nullptr, nullptr, &st, nullptr, 100.0f);
    EXPECT_NEAR(k2.ccDuration, 0.7f, 1.0e-4f);
    EXPECT_NEAR(hit.stunRemaining(), 0.7f, 1.0e-4f);

    const ResolveResult k3 = sys.resolveDirect(kd, &hp, &hit, nullptr, nullptr, nullptr, &st, nullptr, 100.0f);
    EXPECT_NEAR(k3.ccDuration, 0.0f, 1.0e-4f);
    // Fully DR'd knockdown still flinches from the damage (32/100 → Heavy, not a 1.4 s knockdown).
    EXPECT_EQ(k3.severity, Severity::Heavy);
    EXPECT_TRUE(hit.stunned());
    EXPECT_NEAR(hit.stunRemaining(), hitReactionForSeverity(Severity::Heavy).stunSeconds, 1.0e-4f);
    EXPECT_EQ(st.dr[static_cast<int>(CcCategory::Knockdown)].applications, 3);
    EXPECT_EQ(st.dr[static_cast<int>(CcCategory::Stun)].applications, 3);
}

TEST(Combat_BlockedPounce_ChipNoCcNoStun, DrUnchanged)
{
    CombatSystem sys;
    Health       hp{ HealthSettings{ 100.0f, 0.0f, 99.0f } };
    DefenseComponent def{};
    def.blocking    = true;
    def.stamina     = 100.0f;
    ArmorComponent armor{};
    HitReaction hit{};
    StatusEffectComponent st{};
    Vector3f facing{ 0.0f, 0.0f, 1.0f };

    DamageEvent ev = makeHit(32.0f);
    ev.flags           = DamageFlags::CanBlock | DamageFlags::HardCc | DamageFlags::Knockdown;
    ev.hitDir          = Vector3f{ 0.0f, 0.0f, -1.0f };
    ev.statusDuration  = 1.4f;
    ev.statusMagnitude = 2.4f;

    const ResolveResult r = sys.resolveDirect(ev, &hp, &hit, &def, &armor, nullptr, &st, &facing, 100.0f);
    EXPECT_TRUE(r.blocked);
    EXPECT_NEAR(r.finalDamage, 32.0f * 0.7f, 1.0e-3f);
    EXPECT_NEAR(r.ccDuration, 0.0f, 1.0e-4f);
    EXPECT_FALSE(hit.stunned());
    EXPECT_FALSE(st.knockedDown());
    EXPECT_FALSE(st.hasCategory(CcCategory::Stun));
    EXPECT_EQ(st.dr[static_cast<int>(CcCategory::Knockdown)].applications, 0);
    EXPECT_EQ(st.dr[static_cast<int>(CcCategory::Stun)].applications, 0);

    def.blocking = false;
    HitReaction hit2{};
    const ResolveResult r2 = sys.resolveDirect(ev, &hp, &hit2, &def, &armor, nullptr, &st, &facing, 100.0f);
    EXPECT_FALSE(r2.blocked);
    EXPECT_NEAR(r2.ccDuration, 1.4f, 1.0e-4f);
    EXPECT_TRUE(st.knockedDown());
    EXPECT_TRUE(hit2.stunned());
    EXPECT_EQ(st.dr[static_cast<int>(CcCategory::Knockdown)].applications, 1);
}

TEST(Combat_Parry_StillFullNegate, KnockdownFlagsDropped)
{
    CombatSystem sys;
    Health       hp{ HealthSettings{ 100.0f, 0.0f, 99.0f } };
    DefenseComponent def{};
    def.beginParryWindow(0.2f);
    def.blockArcDeg = 140.0f;
    HitReaction hit{};
    StatusEffectComponent st{};
    Vector3f facing{ 0.0f, 0.0f, 1.0f };
    DamageEvent ev = makeHit(50.0f);
    ev.flags          = DamageFlags::CanParry | DamageFlags::HardCc | DamageFlags::Knockdown;
    ev.hitDir         = Vector3f{ 0.0f, 0.0f, -1.0f };
    ev.statusDuration = 1.4f;
    ev.statusId       = static_cast<uint8_t>(StatusId::Poison);
    const ResolveResult r = sys.resolveDirect(ev, &hp, &hit, &def, nullptr, nullptr, &st, &facing, 100.0f);
    EXPECT_TRUE(r.parried);
    EXPECT_TRUE(r.applied);
    EXPECT_FLOAT_EQ(r.finalDamage, 0.0f);
    EXPECT_FLOAT_EQ(r.ccDuration, 0.0f);
    EXPECT_FLOAT_EQ(hp.hp(), 100.0f);
    EXPECT_FALSE(hit.stunned());
    EXPECT_FALSE(st.knockedDown());
    EXPECT_FALSE(st.has(StatusId::Poison));
    EXPECT_EQ(st.dr[static_cast<int>(CcCategory::Knockdown)].applications, 0);
}

TEST(Combat_IFrame_DropsKnockdown, EventDropped)
{
    CombatSystem sys;
    Health       hp{ HealthSettings{ 100.0f, 0.0f, 99.0f } };
    DefenseComponent def{};
    def.beginIFrame(0.5f);
    HitReaction hit{};
    StatusEffectComponent st{};
    DamageEvent ev = makeHit(32.0f);
    ev.flags    = DamageFlags::CanBlock | DamageFlags::HardCc | DamageFlags::Knockdown;
    ev.statusId = static_cast<uint8_t>(StatusId::Poison);
    const ResolveResult r = sys.resolveDirect(ev, &hp, &hit, &def, nullptr, nullptr, &st, nullptr, 100.0f);
    EXPECT_TRUE(r.iframe);
    EXPECT_FALSE(r.applied);
    EXPECT_FLOAT_EQ(hp.hp(), 100.0f);
    EXPECT_FLOAT_EQ(r.ccDuration, 0.0f);
    EXPECT_FALSE(hit.stunned());
    EXPECT_FALSE(st.knockedDown());
    EXPECT_FALSE(st.has(StatusId::Poison));
}

TEST(Combat_HyperArmor_SkipsHitReactionKeepsCc, KnockdownApplied)
{
    CombatSystem sys;
    Health       hp{ HealthSettings{ 100.0f, 0.0f, 99.0f } };
    PoiseComponent poise{};
    poise.hyperArmor = true;
    HitReaction hit{};
    StatusEffectComponent st{};
    DamageEvent ev = makeHit(32.0f);
    ev.flags          = DamageFlags::Knockdown;
    ev.statusDuration = 1.4f;
    const ResolveResult r = sys.resolveDirect(ev, &hp, &hit, nullptr, nullptr, &poise, &st, nullptr, 100.0f);
    EXPECT_TRUE(r.applied);
    EXPECT_NEAR(r.ccDuration, 1.4f, 1.0e-4f);
    EXPECT_TRUE(st.knockedDown());
    EXPECT_TRUE(st.hasHardCc());
    EXPECT_FALSE(hit.stunned());
}

TEST(Combat_KnockedDown_SkipsBlockAndParry, FullDamageNoChip)
{
    CombatSystem sys;
    Health       hp{ HealthSettings{ 100.0f, 0.0f, 99.0f } };
    DefenseComponent def{};
    def.blocking         = true;
    def.stamina          = 100.0f;
    def.blockStaminaCost = 12.0f;
    ArmorComponent armor{};
    HitReaction hit{};
    StatusEffectComponent st{};
    Vector3f facing{ 0.0f, 0.0f, 1.0f };

    DamageEvent kd = makeHit(1.0f);
    kd.flags  = DamageFlags::Knockdown;
    kd.hitDir = Vector3f{ 0.0f, 0.0f, -1.0f };
    ASSERT_TRUE(sys.resolveDirect(kd, &hp, &hit, &def, &armor, nullptr, &st, &facing, 100.0f).ccDuration > 0.0f);
    ASSERT_TRUE(st.knockedDown());
    EXPECT_NEAR(def.stamina, 100.0f, 1.0e-3f);

    DamageEvent blockedLooking = makeHit(40.0f);
    blockedLooking.flags  = DamageFlags::CanBlock;
    blockedLooking.hitDir = Vector3f{ 0.0f, 0.0f, -1.0f };
    const ResolveResult rb = sys.resolveDirect(blockedLooking, &hp, &hit, &def, &armor, nullptr, &st, &facing, 100.0f);
    EXPECT_FALSE(rb.blocked);
    EXPECT_NEAR(rb.finalDamage, 40.0f, 1.0e-3f);
    EXPECT_NEAR(def.stamina, 100.0f, 1.0e-3f);

    def.beginParryWindow(0.2f);
    DamageEvent parryLooking = makeHit(10.0f);
    parryLooking.flags  = DamageFlags::CanParry;
    parryLooking.hitDir = Vector3f{ 0.0f, 0.0f, -1.0f };
    const float hpBefore = hp.hp();
    const ResolveResult rp = sys.resolveDirect(parryLooking, &hp, &hit, &def, &armor, nullptr, &st, &facing, 100.0f);
    EXPECT_FALSE(rp.parried);
    EXPECT_NEAR(rp.finalDamage, 10.0f, 1.0e-3f);
    EXPECT_NEAR(hp.hp(), hpBefore - 10.0f, 1.0e-3f);
    EXPECT_TRUE(def.inParryWindow());

    def.beginIFrame(0.5f);
    DamageEvent iframeHit = makeHit(8.0f);
    iframeHit.flags  = DamageFlags::CanBlock | DamageFlags::CanParry;
    iframeHit.hitDir = Vector3f{ 0.0f, 0.0f, -1.0f };
    const float hpIframe = hp.hp();
    const ResolveResult ri = sys.resolveDirect(iframeHit, &hp, &hit, &def, &armor, nullptr, &st, &facing, 100.0f);
    EXPECT_TRUE(ri.iframe);
    EXPECT_FALSE(ri.applied);
    EXPECT_FLOAT_EQ(hp.hp(), hpIframe);
}

TEST(Combat_ResolveJumpAttackEvents_AppliesViaWorld, CountsApplied)
{
    World world;
    Entity target = world.createEntity();
    HealthComponent hc{};
    hc.health = Health{ HealthSettings{ 80.0f, 0.0f, 99.0f } };
    world.emplace<HealthComponent>(target, std::move(hc));
    world.emplace<StatusEffectComponent>(target);
    world.emplace<HitReactionComponent>(target);

    CombatSystem sys;
    DamageEvent events[2]{};
    events[0]                = makeHit(5.0f, DamageType::Laceration);
    events[0].target         = target;
    events[0].flags          = DamageFlags::HardCc;
    events[0].statusDuration = 1.2f;
    events[1]                = makeHit(10.0f, DamageType::Laceration);
    events[1].target         = target;
    events[1].flags          = DamageFlags::Knockdown;
    events[1].statusDuration = 1.4f;

    EXPECT_EQ(resolveJumpAttackEvents(world, sys, events, 2), 2);
    EXPECT_NEAR(world.get<HealthComponent>(target)->health.hp(), 65.0f, 1.0e-3f);
    EXPECT_TRUE(world.get<StatusEffectComponent>(target)->knockedDown());
    EXPECT_TRUE(world.get<StatusEffectComponent>(target)->hasCategory(CcCategory::Stun));
    EXPECT_NEAR(world.get<HitReactionComponent>(target)->hit.stunRemaining(), 1.4f, 1.0e-4f);

    EXPECT_EQ(resolveJumpAttackEvents(world, sys, events, 0), 0);
    EXPECT_EQ(resolveJumpAttackEvents(world, sys, nullptr, 0), 0);

    DamageEvent bad{};
    EXPECT_EQ(resolveJumpAttackEvents(world, sys, &bad, 1), 0);
}

TEST(CombatSystem_DotTick_DamagesNoFlinchNoCc, SeverityForcedTick)
{
    CombatSystem sys;
    Health       hp{ HealthSettings{ 100.0f, 0.0f, 99.0f } };
    HitReaction  hit{};
    StatusEffectComponent st{};
    DamageEvent ev = makeHit(10.0f, DamageType::Laceration);
    ev.flags          = DamageFlags::DotTick | DamageFlags::HardCc;
    ev.statusDuration = 2.0f;
    const ResolveResult r = sys.resolveDirect(ev, &hp, &hit, nullptr, nullptr, nullptr, &st, nullptr, 100.0f);
    EXPECT_TRUE(r.applied);
    EXPECT_FALSE(r.blocked);
    EXPECT_FALSE(r.iframe);
    EXPECT_FLOAT_EQ(hp.hp(), 90.0f);
    EXPECT_EQ(r.severity, Severity::Tick);
    EXPECT_FALSE(hit.stunned());
    EXPECT_FALSE(st.hasHardCc());
    EXPECT_FALSE(st.hasCategory(CcCategory::Stun));
    EXPECT_EQ(st.dr[static_cast<int>(CcCategory::Stun)].applications, 0);
}

TEST(CombatSystem_DotTick_KillForcesFatal, NoFlinchNoCc)
{
    CombatSystem sys;
    Health       hp{ HealthSettings{ 5.0f, 0.0f, 99.0f } };
    HitReaction  hit{};
    StatusEffectComponent st{};
    DamageEvent ev = makeHit(10.0f, DamageType::Laceration);
    ev.flags          = DamageFlags::DotTick | DamageFlags::HardCc;
    ev.statusDuration = 2.0f;
    const ResolveResult r = sys.resolveDirect(ev, &hp, &hit, nullptr, nullptr, nullptr, &st, nullptr, hp.maxHp());
    EXPECT_TRUE(r.applied);
    EXPECT_TRUE(r.killed);
    EXPECT_EQ(r.severity, Severity::Fatal);
    EXPECT_FALSE(hp.alive());
    EXPECT_FALSE(hit.stunned());
    EXPECT_FALSE(st.hasHardCc());
    EXPECT_EQ(st.dr[static_cast<int>(CcCategory::Stun)].applications, 0);
}

TEST(CombatSystem_DotTick_IgnoresBlockAndIFrame, FullMitigatedNoCc)
{
    CombatSystem sys;
    Health       hp{ HealthSettings{ 100.0f, 0.0f, 99.0f } };
    DefenseComponent def{};
    def.blocking    = true;
    def.stamina     = 100.0f;
    def.beginIFrame(0.5f);
    def.beginParryWindow(0.2f);
    def.blockArcDeg = 140.0f;
    ArmorComponent armor{};
    HitReaction hit{};
    StatusEffectComponent st{};
    Vector3f facing{ 0.0f, 0.0f, 1.0f };

    DamageEvent ev = makeHit(10.0f, DamageType::Laceration);
    ev.flags  = DamageFlags::DotTick | DamageFlags::CanBlock | DamageFlags::CanParry | DamageFlags::HardCc;
    ev.hitDir = Vector3f{ 0.0f, 0.0f, -1.0f };
    ev.statusDuration = 2.0f;

    const ResolveResult r = sys.resolveDirect(ev, &hp, &hit, &def, &armor, nullptr, &st, &facing, 100.0f);
    EXPECT_TRUE(r.applied);
    EXPECT_FALSE(r.iframe);
    EXPECT_FALSE(r.blocked);
    EXPECT_FALSE(r.parried);
    EXPECT_NEAR(r.finalDamage, 10.0f, 1.0e-3f);
    EXPECT_FLOAT_EQ(hp.hp(), 90.0f);
    EXPECT_NEAR(def.stamina, 100.0f, 1.0e-3f);
    EXPECT_FALSE(hit.stunned());
    EXPECT_FALSE(st.hasHardCc());
    EXPECT_EQ(r.severity, Severity::Tick);
    EXPECT_TRUE(def.inParryWindow());
}

TEST(CombatSystem_WorldResolve_DotTickSelfSourceDamages, SelfFilterSkipped)
{
    World world;
    Entity target = world.createEntity();
    HealthComponent hc{};
    hc.health = Health{ HealthSettings{ 80.0f, 0.0f, 99.0f } };
    world.emplace<HealthComponent>(target, std::move(hc));

    CombatSystem sys;
    DamageEvent selfHit = makeHit(10.0f, DamageType::Laceration);
    selfHit.source      = target;
    selfHit.target      = target;
    const ResolveResult filtered = sys.resolve(world, selfHit);
    EXPECT_TRUE(filtered.filtered);
    EXPECT_FALSE(filtered.applied);
    EXPECT_NEAR(world.get<HealthComponent>(target)->health.hp(), 80.0f, 1.0e-3f);

    DamageEvent dot = selfHit;
    dot.flags       = DamageFlags::DotTick;
    const ResolveResult r = sys.resolve(world, dot);
    EXPECT_TRUE(r.applied);
    EXPECT_FALSE(r.filtered);
    EXPECT_EQ(r.severity, Severity::Tick);
    EXPECT_NEAR(world.get<HealthComponent>(target)->health.hp(), 70.0f, 1.0e-3f);
}

TEST(CombatSystem_StatusIdPoison_OnHit, AppliesNamedStatusNoCcFlags)
{
    CombatSystem sys;
    Health       hp{ HealthSettings{ 100.0f, 0.0f, 99.0f } };
    StatusEffectComponent st{};
    DamageEvent ev = makeHit(1.0f, DamageType::Laceration);
    ev.flags          = DamageFlags::None;
    ev.statusId       = static_cast<uint8_t>(StatusId::Poison);
    ev.statusDuration = 8.0f;
    ev.statusMagnitude = 1.0f;
    const ResolveResult r = sys.resolveDirect(ev, &hp, nullptr, nullptr, nullptr, nullptr, &st, nullptr, 100.0f);
    EXPECT_TRUE(r.applied);
    EXPECT_TRUE(st.has(StatusId::Poison));
    EXPECT_NEAR(st.remaining(StatusId::Poison), 8.0f, 1.0e-4f);
    EXPECT_FALSE(st.hasHardCc());
    EXPECT_EQ(st.dr[static_cast<int>(CcCategory::Stun)].applications, 0);
}

TEST(CombatSystem_StatusIdPoison_ZeroDurationUsesCatalogDefault, RemainingEight)
{
    CombatSystem sys;
    Health       hp{ HealthSettings{ 100.0f, 0.0f, 99.0f } };
    StatusEffectComponent st{};
    DamageEvent ev = makeHit(1.0f, DamageType::Laceration);
    ev.flags           = DamageFlags::None;
    ev.statusId        = static_cast<uint8_t>(StatusId::Poison);
    ev.statusDuration  = 0.0f;
    ev.statusMagnitude = 0.0f;
    const ResolveResult r = sys.resolveDirect(ev, &hp, nullptr, nullptr, nullptr, nullptr, &st, nullptr, 100.0f);
    EXPECT_TRUE(r.applied);
    EXPECT_TRUE(st.has(StatusId::Poison));
    EXPECT_NEAR(st.remaining(StatusId::Poison), 8.0f, 1.0e-4f);
    EXPECT_NEAR(r.ccDuration, 8.0f, 1.0e-4f);
}

TEST(CombatSystem_StatusIdPoison_FlagsHardCc_DoesNotApplyStun, NamedStatusWins)
{
    CombatSystem sys;
    Health       hp{ HealthSettings{ 100.0f, 0.0f, 99.0f } };
    StatusEffectComponent st{};
    HitReaction  hit{};
    DamageEvent ev = makeHit(1.0f, DamageType::Laceration);
    ev.flags          = DamageFlags::HardCc;
    ev.statusId       = static_cast<uint8_t>(StatusId::Poison);
    ev.statusDuration = 8.0f;
    const ResolveResult r = sys.resolveDirect(ev, &hp, &hit, nullptr, nullptr, nullptr, &st, nullptr, 100.0f);
    EXPECT_TRUE(r.applied);
    EXPECT_TRUE(st.has(StatusId::Poison));
    EXPECT_FALSE(st.hasCategory(CcCategory::Stun));
    EXPECT_FALSE(st.hasHardCc());
    EXPECT_EQ(st.dr[static_cast<int>(CcCategory::Stun)].applications, 0);
    EXPECT_FALSE(hit.stunned());
}

TEST(CombatSystem_StatusIdPoison_FlagsKnockdown_NoSlide, NamedStatusWins)
{
    CombatSystem sys;
    Health       hp{ HealthSettings{ 100.0f, 0.0f, 99.0f } };
    StatusEffectComponent st{};
    HitReaction  hit{};
    DamageEvent ev = makeHit(1.0f, DamageType::Laceration);
    ev.flags          = DamageFlags::Knockdown;
    ev.statusId       = static_cast<uint8_t>(StatusId::Poison);
    ev.statusDuration = 8.0f;
    const ResolveResult r = sys.resolveDirect(ev, &hp, &hit, nullptr, nullptr, nullptr, &st, nullptr, 100.0f);
    EXPECT_TRUE(r.applied);
    EXPECT_TRUE(st.has(StatusId::Poison));
    EXPECT_FALSE(st.knockedDown());
    EXPECT_FALSE(st.hasHardCc());
    EXPECT_EQ(st.dr[static_cast<int>(CcCategory::Knockdown)].applications, 0);
    EXPECT_FALSE(hit.stunned());
    EXPECT_EQ(r.severity, Severity::Tick);
}

TEST(CombatSystem_StatusIdKnockdown_PlaysHitReactionSlide, CatalogIdNoFlag)
{
    CombatSystem sys;
    Health       hp{ HealthSettings{ 100.0f, 0.0f, 99.0f } };
    StatusEffectComponent st{};
    HitReaction  hit{};
    DamageEvent ev = makeHit(1.0f, DamageType::Laceration);
    ev.flags    = DamageFlags::None;
    ev.statusId = static_cast<uint8_t>(StatusId::Knockdown);
    const ResolveResult r = sys.resolveDirect(ev, &hp, &hit, nullptr, nullptr, nullptr, &st, nullptr, 100.0f);
    EXPECT_GT(r.ccDuration, 0.0f);
    EXPECT_TRUE(st.knockedDown());
    EXPECT_TRUE(st.hasHardCc());
    EXPECT_TRUE(hit.stunned());
    EXPECT_NEAR(hit.settings().knockbackDistance, 2.4f, 1.0e-4f);
    EXPECT_NEAR(hit.settings().knockbackSeconds, 0.22f, 1.0e-4f);
    EXPECT_TRUE(hit.settings().horizontalOnly);
}

TEST(CombatSystem_StatusIdZero_StillMapsHardCc, JumpAttackShapedEvent)
{
    CombatSystem sys;
    Health       hp{ HealthSettings{ 100.0f, 0.0f, 99.0f } };
    StatusEffectComponent st{};
    HitReaction  hit{};
    DamageEvent ev = makeHit(32.0f);
    ev.statusId        = 0;
    ev.flags           = DamageFlags::CanBlock | DamageFlags::HardCc | DamageFlags::Knockdown;
    ev.statusDuration  = 1.4f;
    ev.statusMagnitude = 2.4f;
    const ResolveResult r = sys.resolveDirect(ev, &hp, &hit, nullptr, nullptr, nullptr, &st, nullptr, 100.0f);
    EXPECT_NEAR(r.ccDuration, 1.4f, 1.0e-4f);
    EXPECT_TRUE(st.knockedDown());
    EXPECT_TRUE(hit.stunned());
    EXPECT_NEAR(hit.stunRemaining(), 1.4f, 1.0e-4f);
    EXPECT_NEAR(hit.settings().knockbackDistance, 2.4f, 1.0e-4f);
    EXPECT_FALSE(st.has(StatusId::Poison));
}

TEST(Combat_BlockedHit_NoPoison, BlockedSkipsApplyStatus)
{
    CombatSystem sys;
    Health       hp{ HealthSettings{ 100.0f, 0.0f, 99.0f } };
    DefenseComponent def{};
    def.blocking = true;
    def.stamina  = 100.0f;
    ArmorComponent armor{};
    HitReaction hit{};
    StatusEffectComponent st{};
    Vector3f facing{ 0.0f, 0.0f, 1.0f };

    DamageEvent ev = makeHit(32.0f);
    ev.flags           = DamageFlags::CanBlock;
    ev.hitDir          = Vector3f{ 0.0f, 0.0f, -1.0f };
    ev.statusId        = static_cast<uint8_t>(StatusId::Poison);
    ev.statusDuration  = 8.0f;
    ev.statusMagnitude = 1.0f;

    const ResolveResult r = sys.resolveDirect(ev, &hp, &hit, &def, &armor, nullptr, &st, &facing, 100.0f);
    EXPECT_TRUE(r.blocked);
    EXPECT_NEAR(r.finalDamage, 32.0f * 0.7f, 1.0e-3f);
    EXPECT_FALSE(st.has(StatusId::Poison));
    EXPECT_FLOAT_EQ(st.remaining(StatusId::Poison), 0.0f);
    EXPECT_FALSE(hit.stunned());
}

TEST(CombatSystem_IgniteDotTick_UsesFireResist, HarvestAndResolve)
{
    World world;
    Entity target = world.createEntity();
    HealthComponent hc{};
    hc.health = Health{ HealthSettings{ 100.0f, 0.0f, 99.0f } };
    world.emplace<HealthComponent>(target, std::move(hc));
    ArmorComponent armor{};
    armor.stats.resist[static_cast<size_t>(DamageType::Burning)] = 0.5f;
    world.emplace<ArmorComponent>(target, armor);
    world.emplace<StatusEffectComponent>(target);
    ASSERT_GT(world.get<StatusEffectComponent>(target)->applyStatus(StatusId::Ignite, 0.0f, 0.0f), 0.0f);
    TransformComponent xf{};
    xf.position = Vector3f{ 3.0f, 1.0f, 4.0f };
    world.emplace<TransformComponent>(target, xf);

    world.get<StatusEffectComponent>(target)->tick(1.0f);
    CombatSystem sys;
    EXPECT_EQ(harvestAndResolveDots(world, sys), 1);
    EXPECT_NEAR(world.get<HealthComponent>(target)->health.hp(), 99.0f, 1.0e-3f);
    EXPECT_TRUE(world.get<StatusEffectComponent>(target)->has(StatusId::Ignite));
    EXPECT_NEAR(world.get<StatusEffectComponent>(target)->remaining(StatusId::Ignite), 5.0f, 1.0e-4f);
    EXPECT_FALSE(world.get<StatusEffectComponent>(target)->hasHardCc());
}

TEST(Status_HarvestAndResolve_StunDoesNotPausePoison, TwoPawnsOneHarvest)
{
    World world;
    Entity poisoned = world.createEntity();
    Entity stunned  = world.createEntity();

    HealthComponent hpA{};
    hpA.health = Health{ HealthSettings{ 100.0f, 0.0f, 99.0f } };
    world.emplace<HealthComponent>(poisoned, std::move(hpA));
    world.emplace<StatusEffectComponent>(poisoned);
    world.emplace<TransformComponent>(poisoned);

    HealthComponent hpB{};
    hpB.health = Health{ HealthSettings{ 100.0f, 0.0f, 99.0f } };
    world.emplace<HealthComponent>(stunned, std::move(hpB));
    world.emplace<StatusEffectComponent>(stunned);
    world.emplace<TransformComponent>(stunned);

    ASSERT_GT(world.get<StatusEffectComponent>(poisoned)->applyStatus(StatusId::Poison, 8.0f, 1.0f), 0.0f);
    ASSERT_GT(world.get<StatusEffectComponent>(stunned)->applyCc(CcCategory::Stun, 1.2f, true, 0, 0.0f), 0.0f);
    EXPECT_TRUE(world.get<StatusEffectComponent>(stunned)->hasHardCc());
    EXPECT_FALSE(world.get<StatusEffectComponent>(poisoned)->hasHardCc());

    world.get<StatusEffectComponent>(poisoned)->tick(1.0f);
    world.get<StatusEffectComponent>(stunned)->tick(1.0f);

    CombatSystem sys;
    EXPECT_EQ(harvestAndResolveDots(world, sys), 1);
    EXPECT_NEAR(world.get<HealthComponent>(poisoned)->health.hp(), 96.0f, 1.0e-3f);
    EXPECT_NEAR(world.get<HealthComponent>(stunned)->health.hp(), 100.0f, 1.0e-3f);
    EXPECT_TRUE(world.get<StatusEffectComponent>(poisoned)->has(StatusId::Poison));
    EXPECT_TRUE(world.get<StatusEffectComponent>(stunned)->hasHardCc());
    EXPECT_FALSE(world.get<StatusEffectComponent>(stunned)->has(StatusId::Poison));
}

TEST(Status_HarvestAndResolve_StunOnSamePawnDoesNotPausePoison, OneHarvestFourHp)
{
    World world;
    Entity pawn = world.createEntity();
    HealthComponent hp{};
    hp.health = Health{ HealthSettings{ 100.0f, 0.0f, 99.0f } };
    world.emplace<HealthComponent>(pawn, std::move(hp));
    world.emplace<StatusEffectComponent>(pawn);
    world.emplace<TransformComponent>(pawn);

    StatusEffectComponent* st = world.get<StatusEffectComponent>(pawn);
    ASSERT_GT(st->applyStatus(StatusId::Poison, 8.0f, 1.0f), 0.0f);
    ASSERT_GT(st->applyCc(CcCategory::Stun, 1.2f, true, 0, 0.0f), 0.0f);
    EXPECT_TRUE(st->hasHardCc());
    EXPECT_TRUE(st->has(StatusId::Poison));

    st->tick(1.0f);
    CombatSystem sys;
    EXPECT_EQ(harvestAndResolveDots(world, sys), 1);
    EXPECT_NEAR(world.get<HealthComponent>(pawn)->health.hp(), 96.0f, 1.0e-3f);
    EXPECT_TRUE(st->has(StatusId::Poison));
    EXPECT_TRUE(st->hasHardCc());
}

TEST(CombatSystem_HarvestAndResolveDots_CompactsChillWithoutHealth, ExpiryTurnsOff)
{
    World world;
    Entity target = world.createEntity();
    world.emplace<StatusEffectComponent>(target);
    ASSERT_GT(world.get<StatusEffectComponent>(target)->applyStatus(StatusId::Chill, 0.0f, 0.0f), 0.0f);
    world.get<StatusEffectComponent>(target)->tick(6.1f);
    EXPECT_FALSE(world.get<StatusEffectComponent>(target)->has(StatusId::Chill));
    EXPECT_EQ(world.get<StatusEffectComponent>(target)->count, 1);

    CombatSystem sys;
    EXPECT_EQ(harvestAndResolveDots(world, sys), 0);
    EXPECT_EQ(world.get<StatusEffectComponent>(target)->count, 0);
    EXPECT_FALSE(world.get<StatusEffectComponent>(target)->has(StatusId::Chill));
    EXPECT_FLOAT_EQ(world.get<StatusEffectComponent>(target)->moveSpeedScale(), 1.0f);
}

TEST(CombatSystem_ShockApplied_HitReactionHitch, NoStunDr)
{
    CombatSystem sys;
    Health       hp{ HealthSettings{ 100.0f, 0.0f, 99.0f } };
    StatusEffectComponent st{};
    HitReaction  hit{};
    DamageEvent ev = makeHit(1.0f, DamageType::Laceration);
    ev.flags    = DamageFlags::None;
    ev.statusId = static_cast<uint8_t>(StatusId::Shock);
    const ResolveResult r = sys.resolveDirect(ev, &hp, &hit, nullptr, nullptr, nullptr, &st, nullptr, 100.0f);
    EXPECT_GT(r.ccDuration, 0.0f);
    EXPECT_TRUE(st.has(StatusId::Shock));
    EXPECT_FALSE(st.hasHardCc());
    EXPECT_FALSE(st.hasCategory(CcCategory::Stun));
    EXPECT_EQ(st.dr[static_cast<int>(CcCategory::Stun)].applications, 0);
    EXPECT_TRUE(hit.stunned());
    EXPECT_NEAR(hit.stunRemaining(), 0.25f, 1.0e-4f);
    EXPECT_NEAR(hit.settings().knockbackDistance, 0.0f, 1.0e-4f);
    EXPECT_NEAR(hit.settings().knockbackSeconds, 0.0f, 1.0e-4f);
    EXPECT_NEAR(hit.knockbackRemaining(), 0.0f, 1.0e-4f);
}

TEST(CombatSystem_ShockApplied_HyperArmorNoHitch, StatusKept)
{
    CombatSystem sys;
    Health       hp{ HealthSettings{ 100.0f, 0.0f, 99.0f } };
    PoiseComponent poise{};
    poise.hyperArmor = true;
    StatusEffectComponent st{};
    HitReaction  hit{};
    DamageEvent ev = makeHit(1.0f, DamageType::Laceration);
    ev.flags    = DamageFlags::None;
    ev.statusId = static_cast<uint8_t>(StatusId::Shock);
    const ResolveResult r = sys.resolveDirect(ev, &hp, &hit, nullptr, nullptr, &poise, &st, nullptr, 100.0f);
    EXPECT_GT(r.ccDuration, 0.0f);
    EXPECT_TRUE(st.has(StatusId::Shock));
    EXPECT_FALSE(st.hasHardCc());
    EXPECT_EQ(st.dr[static_cast<int>(CcCategory::Stun)].applications, 0);
    EXPECT_FALSE(hit.stunned());
}

TEST(CombatSystem_ShockRefresh_NoSecondHitch, SnapshotHadShock)
{
    CombatSystem sys;
    Health       hp{ HealthSettings{ 100.0f, 0.0f, 99.0f } };
    StatusEffectComponent st{};
    HitReaction  hit{};
    DamageEvent ev = makeHit(1.0f, DamageType::Laceration);
    ev.flags    = DamageFlags::None;
    ev.statusId = static_cast<uint8_t>(StatusId::Shock);

    ASSERT_GT(sys.resolveDirect(ev, &hp, &hit, nullptr, nullptr, nullptr, &st, nullptr, 100.0f).ccDuration, 0.0f);
    EXPECT_NEAR(hit.stunRemaining(), 0.25f, 1.0e-4f);
    hit.tick(0.10f);
    EXPECT_NEAR(hit.stunRemaining(), 0.15f, 1.0e-3f);

    const ResolveResult r2 = sys.resolveDirect(ev, &hp, &hit, nullptr, nullptr, nullptr, &st, nullptr, 100.0f);
    EXPECT_GT(r2.ccDuration, 0.0f);
    EXPECT_TRUE(st.has(StatusId::Shock));
    EXPECT_NEAR(st.remaining(StatusId::Shock), 3.0f, 1.0e-4f);
    EXPECT_NEAR(hit.stunRemaining(), 0.15f, 1.0e-3f);
    EXPECT_EQ(st.dr[static_cast<int>(CcCategory::Stun)].applications, 0);
    EXPECT_FALSE(st.hasHardCc());
}

TEST(Spell_ProjectileCopiesStatusId, DamageEventGetsDefPayload)
{
    SpellDef def{};
    EXPECT_EQ(def.statusId, 0);
    def.windupSeconds       = 0.0f;
    def.channelSeconds      = 0.0f;
    def.releaseSeconds      = 0.0f;
    def.recoverySeconds     = 0.0f;
    def.manaCost            = 5.0f;
    def.commitCostOnRelease = true;
    def.targeting           = SpellTargeting::Projectile;
    def.damage              = 22.0f;
    def.damageType          = DamageType::Burning;
    def.projectileSpeed     = 50.0f;
    def.range               = 10.0f;
    def.statusId            = static_cast<uint8_t>(StatusId::Poison);
    def.statusDuration      = 8.0f;
    def.statusMagnitude     = 1.0f;
    SpellCaster caster{ def };
    caster.setMana(50.0f, 50.0f);
    SpellCastRequest req{};
    req.caster    = Entity{ makeEntityID(1, 1) };
    req.origin    = Vector3f{ 0, 0, 0 };
    req.direction = Vector3f{ 0, 0, 1 };
    ASSERT_TRUE(caster.beginCast(req));
    caster.tick(0.001f);
    caster.tick(0.001f);
    EXPECT_TRUE(caster.projectile().alive);
    EXPECT_EQ(caster.projectile().statusId, static_cast<uint8_t>(StatusId::Poison));
    EXPECT_FLOAT_EQ(caster.projectile().statusDuration, 8.0f);
    EXPECT_FLOAT_EQ(caster.projectile().statusMagnitude, 1.0f);
    Entity target{ makeEntityID(2, 1) };
    DamageEvent out{};
    ASSERT_TRUE(caster.tryResolveProjectileHit(target, caster.projectile().pos, 1.0f, out));
    EXPECT_EQ(out.statusId, static_cast<uint8_t>(StatusId::Poison));
    EXPECT_FLOAT_EQ(out.statusDuration, 8.0f);
    EXPECT_FLOAT_EQ(out.statusMagnitude, 1.0f);
    EXPECT_EQ(out.target.id(), target.id());
}

TEST(AttackDef_WeaponHitAdapterCopiesStatus, CopiesIdDurationMagnitude)
{
    AttackDef def{};
    def.statusId        = static_cast<uint8_t>(StatusId::Poison);
    def.statusDuration  = 8.0f;
    def.statusMagnitude = 1.0f;
    WeaponHit hit{};
    hit.damage       = 10.0f;
    hit.targetEntity = Entity{ makeEntityID(2, 1) };
    hit.point        = Vector3f{ 1.0f, 2.0f, 3.0f };
    hit.direction    = Vector3f{ 0.0f, 0.0f, 1.0f };
    const Entity src{ makeEntityID(1, 1) };
    const DamageEvent ev = damageEventFromWeaponHit(hit, src, &def);
    EXPECT_EQ(ev.statusId, static_cast<uint8_t>(StatusId::Poison));
    EXPECT_FLOAT_EQ(ev.statusDuration, 8.0f);
    EXPECT_FLOAT_EQ(ev.statusMagnitude, 1.0f);
    EXPECT_EQ(ev.source.id(), src.id());
    EXPECT_EQ(ev.target.id(), hit.targetEntity.id());

    AttackDef zero{};
    const DamageEvent evZero = damageEventFromWeaponHit(hit, src, &zero);
    EXPECT_EQ(evZero.statusId, 0);
    EXPECT_FLOAT_EQ(evZero.statusDuration, 0.0f);
    EXPECT_FLOAT_EQ(evZero.statusMagnitude, 0.0f);
}
