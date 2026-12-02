#pragma once

#include "Math/MathHelper.h"

namespace Dark
{

    // Hip is the lowered rifle. Scoped is a held raise: tighter cone, less kick, slower walk.
    struct AimSettings
    {
        float raiseSeconds      = 0.20f;
        float hipSpreadDeg      = 2.0f;
        float scopedSpreadDeg   = 0.15f;
        float scopedRecoilScale = 0.35f;
        float moveSpeedScale    = 0.50f;
        float hipFovDeg         = 60.0f;
        float scopedFovDeg      = 42.0f;
    };

    class AimStance
    {
    public:
        void tick(float dt, bool wantUp)
        {
            if (dt < 0.0f)
                dt = 0.0f;
            const float dur = m_settings.raiseSeconds;
            if (dur <= 1.0e-4f)
            {
                m_alpha = wantUp ? 1.0f : 0.0f;
                return;
            }
            if (wantUp)
                m_alpha += dt / dur;
            else
                m_alpha -= dt / dur;
            m_alpha = Math::Clamp(m_alpha, 0.0f, 1.0f);
        }

        void reset()
        {
            m_alpha = 0.0f;
        }

        float alpha() const
        {
            return m_alpha;
        }

        float spreadRadians() const
        {
            return Math::Lerp(m_settings.hipSpreadDeg, m_settings.scopedSpreadDeg, m_alpha) * Math::DegToRad;
        }

        float recoilScale() const
        {
            return Math::Lerp(1.0f, m_settings.scopedRecoilScale, m_alpha);
        }

        float speedScale() const
        {
            const float slow = Math::Clamp(m_settings.moveSpeedScale, 0.0f, 1.0f);
            return Math::Lerp(1.0f, slow, m_alpha);
        }

        float fovRadians() const
        {
            return Math::Lerp(m_settings.hipFovDeg, m_settings.scopedFovDeg, m_alpha) * Math::DegToRad;
        }

    private:
        AimSettings m_settings{};
        float       m_alpha = 0.0f;
    };

    // Right mouse and the left trigger are "aim". With the rifle out that scopes.
    // With any other weapon it raises the shield. The shield key still raises the shield.
    // That key wins over scope on the same frame, even when a hit volume keeps the shield down.
    struct AimShieldInput
    {
        bool aimHeld       = false;
        bool shieldHeld    = false;
        bool rifleOut      = false;
        bool shieldBlocked = false;
    };

    struct AimShieldDecision
    {
        bool wantAim    = false;
        bool wantShield = false;
    };

    inline AimShieldDecision decideAimOrShield(const AimShieldInput& in)
    {
        AimShieldDecision out{};
        const bool        shieldUp = in.shieldHeld && !in.shieldBlocked;
        out.wantAim                 = in.aimHeld && in.rifleOut && !in.shieldHeld;
        out.wantShield              = shieldUp || (in.aimHeld && !in.rifleOut && !in.shieldBlocked);
        return out;
    }

} // namespace Dark
