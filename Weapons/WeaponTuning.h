#pragma once

#include <cstdint>
#include <string_view>

namespace Dark
{

    // Weapon and host-attack tuning from content/weapons/weapons.json. The member initializers are
    // the one built-in default set: a field the file lacks, or a value it gives that is not usable,
    // keeps the value here. The shipped file holds the same numbers.
    struct WeaponTuning
    {
        // Sword (melee).
        float swordDamage     = 16.0f;
        float swordRange      = 2.7f;  // metres
        float swordReachSlack = 0.8f;  // added to swordRange for the host reach check
        // Rifle (ranged).
        float rifleDamage     = 24.0f;
        float rifleRange      = 90.0f; // metres
        float rifleReachSlack = 2.0f;  // added to rifleRange for the host reach check
        // Ranged only. Host ticks (20 Hz) after the reported hand left the rifle during which a
        // Ranged request still passes the weapon check: a round can be in the air up to maxLife.
        uint32_t rifleFlightTicks = 55; // 2.75 s
        // Host attack checks, shared by both weapons.
        float    damageTolerance        = 0.10f; // a claim above the host's value by more than this fraction is refused
        uint32_t weaponSwitchGraceTicks = 10;    // 0.50 s: either kind passes after any slot change
        uint32_t sharedCooldownTicks    = 6;     // 0.30 s: one clock for melee and ranged
        uint32_t chargedSpacingTicks    = 7;     // 0.35 s: a charged attack needs this since the last attack
        float    chargedScale           = 1.85f; // charged damage multiplier
        // Rifle recoil scale after the skill scalar and the scope multiply. Wider than the Shoot
        // skill floor so an authored scoped scale of 0.35 is not lifted back up.
        float recoilScaleMin = 0.10f;
        float recoilScaleMax = 1.0f;
    };

    constexpr const char* kWeaponTuningPath = "weapons/weapons.json";

    // Parses the file text. False (and `out` unchanged) when the text is not a JSON object.
    // Missing or unusable fields keep their value in `out`; each one is logged.
    bool parseWeaponTuning(std::string_view jsonText, WeaponTuning& out);
    // Reads content/weapons/weapons.json from the content roots. False when it is missing or not a
    // JSON object; `out` is then unchanged.
    bool loadWeaponTuning(WeaponTuning& out);
    // The tuning loaded once from the content roots, or the built-in defaults when there is no file.
    const WeaponTuning& weaponTuning();

} // namespace Dark
