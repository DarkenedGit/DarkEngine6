#pragma once

#include "Weapons/Weapon.h"

namespace Dark
{

    // Viewport-local aim marks. No ImGui. reticleX/Y are pixels, origin top-left, Y down.
    struct AimHudState
    {
        bool       valid         = false;
        float      reticleX      = 0.0f;
        float      reticleY      = 0.0f;
        float      adsAlpha      = 0.0f;
        WeaponKind weapon        = WeaponKind::Melee;
        bool       throwableSlot = false;
        float      steadyMeter   = 1.0f;
        bool       showSteady    = false;
        // Vignette draws either way. The crosshair, weapon cells, and steady bar need this.
        bool       showReticle   = true;
    };

} // namespace Dark
