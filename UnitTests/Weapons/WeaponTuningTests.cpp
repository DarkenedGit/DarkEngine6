#include <gtest/gtest.h>

#include "Play/HostAttack.h"
#include "Weapons/MeleeWeapon.h"
#include "Weapons/ProjectileWeapon.h"
#include "Weapons/WeaponTuning.h"

#include <fstream>
#include <sstream>
#include <string>

using namespace Dark;

namespace
{
    // Reads the shipped content/weapons/weapons.json from the source tree.
    bool readShippedFile(std::string& out)
    {
        std::ifstream in("content/weapons/weapons.json", std::ios::binary);
        if (!in)
            return false;
        std::ostringstream ss;
        ss << in.rdbuf();
        out = ss.str();
        return true;
    }

    AttackCheck rangedFromSwordHolder(float distance, uint32_t viewTick, uint32_t hostTick, uint32_t leftRifleAt)
    {
        AttackCheck c;
        c.attacker             = 11;
        c.target               = 22;
        c.attackerPos          = Math::Vector3f{ 0.0f, 0.0f, 0.0f };
        c.targetPos            = Math::Vector3f{ 0.0f, 0.0f, distance };
        c.targetAlive          = true;
        c.request.kind         = NetAttackKind::Ranged;
        c.request.aimOrigin    = Math::Vector3f{ 0.0f, 1.4f, 0.0f };
        c.request.aimDir       = Math::Vector3f{ 0.0f, 0.0f, 1.0f };
        c.request.hitPoint     = Math::Vector3f{ 0.0f, 1.4f, distance };
        c.request.amount       = WeaponTuning{}.rifleDamage;
        c.request.tick         = viewTick;
        c.hostTick             = hostTick;
        c.weaponSlot           = NetWeaponSlot::Melee;
        c.riflePutAway         = true;
        c.riflePutAwayTick     = leftRifleAt;
        return c;
    }
} // namespace

TEST(WeaponTuning, ShippedFileHoldsTheBuiltInDefaults)
{
    std::string text;
    ASSERT_TRUE(readShippedFile(text));
    WeaponTuning loaded;
    ASSERT_TRUE(parseWeaponTuning(text, loaded));
    const WeaponTuning defaults;
    EXPECT_FLOAT_EQ(loaded.swordDamage, defaults.swordDamage);
    EXPECT_FLOAT_EQ(loaded.swordRange, defaults.swordRange);
    EXPECT_FLOAT_EQ(loaded.swordReachSlack, defaults.swordReachSlack);
    EXPECT_FLOAT_EQ(loaded.rifleDamage, defaults.rifleDamage);
    EXPECT_FLOAT_EQ(loaded.rifleRange, defaults.rifleRange);
    EXPECT_FLOAT_EQ(loaded.rifleReachSlack, defaults.rifleReachSlack);
    EXPECT_EQ(loaded.rifleFlightTicks, defaults.rifleFlightTicks);
    EXPECT_FLOAT_EQ(loaded.damageTolerance, defaults.damageTolerance);
    EXPECT_EQ(loaded.weaponSwitchGraceTicks, defaults.weaponSwitchGraceTicks);
    EXPECT_EQ(loaded.sharedCooldownTicks, defaults.sharedCooldownTicks);
    EXPECT_EQ(loaded.chargedSpacingTicks, defaults.chargedSpacingTicks);
    EXPECT_FLOAT_EQ(loaded.chargedScale, defaults.chargedScale);
    EXPECT_FLOAT_EQ(loaded.recoilScaleMin, defaults.recoilScaleMin);
    EXPECT_FLOAT_EQ(loaded.recoilScaleMax, defaults.recoilScaleMax);
}

TEST(WeaponTuning, WeaponDescsStartFromTheSameDefaults)
{
    const WeaponTuning defaults;
    EXPECT_FLOAT_EQ(MeleeWeaponDesc{}.damage, defaults.swordDamage);
    EXPECT_FLOAT_EQ(MeleeWeaponDesc{}.range, defaults.swordRange);
    EXPECT_FLOAT_EQ(ProjectileWeaponDesc{}.damage, defaults.rifleDamage);
    EXPECT_FLOAT_EQ(ProjectileWeaponDesc{}.maxRange, defaults.rifleRange);
    EXPECT_FLOAT_EQ(HostWeaponStats{}.chargedScale, defaults.chargedScale);
}

TEST(WeaponTuning, MissingFieldsKeepTheDefaults)
{
    WeaponTuning t;
    ASSERT_TRUE(parseWeaponTuning(R"({"version":1,"weapons":[{"id":"rifle"}]})", t));
    const WeaponTuning defaults;
    EXPECT_EQ(t.rifleFlightTicks, defaults.rifleFlightTicks);
    EXPECT_FLOAT_EQ(t.rifleDamage, defaults.rifleDamage);
    EXPECT_EQ(t.sharedCooldownTicks, defaults.sharedCooldownTicks);
}

TEST(WeaponTuning, BadValuesKeepTheDefaultsAndBadJsonIsRejected)
{
    const WeaponTuning defaults;
    WeaponTuning       t;
    ASSERT_TRUE(parseWeaponTuning(R"({"weapons":[{"id":"rifle","damage":-3,"flightTicks":2.5},{"id":"sword","range":"far"}],
                                      "hostAttack":{"damageTolerance":-1,"sharedCooldownTicks":"x"}})",
                                  t));
    EXPECT_FLOAT_EQ(t.rifleDamage, defaults.rifleDamage);
    EXPECT_EQ(t.rifleFlightTicks, defaults.rifleFlightTicks);
    EXPECT_FLOAT_EQ(t.swordRange, defaults.swordRange);
    EXPECT_FLOAT_EQ(t.damageTolerance, defaults.damageTolerance);
    EXPECT_EQ(t.sharedCooldownTicks, defaults.sharedCooldownTicks);

    WeaponTuning unchanged;
    unchanged.rifleFlightTicks = defaults.rifleFlightTicks + 1;
    EXPECT_FALSE(parseWeaponTuning("not json", unchanged));
    EXPECT_FALSE(parseWeaponTuning("[1,2]", unchanged));
    EXPECT_EQ(unchanged.rifleFlightTicks, defaults.rifleFlightTicks + 1);
}

TEST(WeaponTuning, ANonDefaultFlightWindowInTheJsonChangesTheGate)
{
    const WeaponTuning defaults;
    // A short flight window from the file: a round that landed 20 ticks after the rifle was put away.
    WeaponTuning tuning;
    ASSERT_TRUE(parseWeaponTuning(R"({"weapons":[{"id":"rifle","flightTicks":12}]})", tuning));
    ASSERT_NE(tuning.rifleFlightTicks, defaults.rifleFlightTicks);

    HostAttackGate fromFile;
    fromFile.setTuning(tuning);
    EXPECT_EQ(fromFile.rules().rangedFlightTicks, tuning.rifleFlightTicks);
    AttackCheck shot = rangedFromSwordHolder(40.0f, 100, 102, 102 - 20);
    EXPECT_EQ(fromFile.check(shot), AttackVerdict::WrongWeapon);

    HostAttackGate builtIn;
    builtIn.setTuning(defaults);
    EXPECT_EQ(builtIn.check(shot), AttackVerdict::Accepted);
}

TEST(WeaponTuning, NonDefaultToleranceAndCooldownInTheJsonChangeTheGate)
{
    WeaponTuning tuning;
    ASSERT_TRUE(parseWeaponTuning(R"({"hostAttack":{"damageTolerance":0.5,"sharedCooldownTicks":3},
                                      "weapons":[{"id":"sword","damage":10,"reachSlack":0.1}]})",
                                  tuning));
    HostAttackGate gate;
    gate.setTuning(tuning);
    HostWeaponStats stats;
    stats.meleeDamage = tuning.swordDamage;
    gate.setWeapons(stats);
    EXPECT_FLOAT_EQ(gate.damageFor(NetAttackKind::Melee, false), tuning.swordDamage);
    EXPECT_FLOAT_EQ(gate.rules().meleeReach, tuning.swordRange + tuning.swordReachSlack);

    auto swing = [&](uint32_t tick, float amount) {
        AttackCheck c;
        c.attacker         = 11;
        c.target           = 22;
        c.targetPos        = Math::Vector3f{ 0.0f, 0.0f, 2.0f };
        c.targetAlive      = true;
        c.request.kind     = NetAttackKind::Melee;
        c.request.hitPoint = Math::Vector3f{ 0.0f, 1.4f, 1.7f };
        c.request.amount   = amount;
        c.request.tick     = tick;
        c.hostTick         = tick + 2;
        return c;
    };
    const uint32_t cd = tuning.sharedCooldownTicks;
    // 40% over the sword damage is inside the file's 50% tolerance.
    EXPECT_EQ(gate.check(swing(100, tuning.swordDamage * 1.4f)), AttackVerdict::Accepted);
    // The shared cooldown from the file is 3 ticks.
    EXPECT_EQ(gate.check(swing(100 + cd - 1, tuning.swordDamage)), AttackVerdict::Cooldown);
    EXPECT_EQ(gate.check(swing(100 + cd, tuning.swordDamage)), AttackVerdict::Accepted);
    // 60% over is refused.
    EXPECT_EQ(gate.check(swing(100 + 2 * cd, tuning.swordDamage * 1.6f)), AttackVerdict::DamageMismatch);

    // The same claim against the built-in sword damage and 10% tolerance is refused.
    HostAttackGate builtIn;
    EXPECT_EQ(builtIn.check(swing(300, WeaponTuning{}.swordDamage * 1.4f)), AttackVerdict::DamageMismatch);
}

TEST(WeaponTuning, RecoilClampAppliesBothOrNeither)
{
    WeaponTuning tuned;
    ASSERT_TRUE(parseWeaponTuning(R"({"recoilClamp":{"min":0.25,"max":0.9}})", tuned));
    EXPECT_FLOAT_EQ(tuned.recoilScaleMin, 0.25f);
    EXPECT_FLOAT_EQ(tuned.recoilScaleMax, 0.9f);

    WeaponTuning inverted;
    ASSERT_TRUE(parseWeaponTuning(R"({"recoilClamp":{"min":1.5,"max":0.2}})", inverted));
    EXPECT_FLOAT_EQ(inverted.recoilScaleMin, 0.10f);
    EXPECT_FLOAT_EQ(inverted.recoilScaleMax, 1.0f);

    WeaponTuning partial;
    ASSERT_TRUE(parseWeaponTuning(R"({"recoilClamp":{"min":0.2}})", partial));
    EXPECT_FLOAT_EQ(partial.recoilScaleMin, 0.10f);
    EXPECT_FLOAT_EQ(partial.recoilScaleMax, 1.0f);
}
