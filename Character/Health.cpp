#include "Character/Health.h"

#include "Math/MathHelper.h"

#include <cmath>

namespace Dark
{
    Health::Health(HealthSettings settings)
        : m_settings(settings)
    {
        // Non-finite settings fall back to the same floors as negative ones.
        if (!(m_settings.maxHp >= 1.0f) || !std::isfinite(m_settings.maxHp))
            m_settings.maxHp = 1.0f;
        if (!(m_settings.regenPerSec >= 0.0f) || !std::isfinite(m_settings.regenPerSec))
            m_settings.regenPerSec = 0.0f;
        if (!(m_settings.regenDelay >= 0.0f) || !std::isfinite(m_settings.regenDelay))
            m_settings.regenDelay = 0.0f;
        m_hp          = m_settings.maxHp;
        m_sinceDamage = m_settings.regenDelay;
    }

    void Health::reset()
    {
        m_hp          = m_settings.maxHp;
        m_sinceDamage = m_settings.regenDelay;
    }

    void Health::revive(float hp)
    {
        if (!std::isfinite(hp) || hp < 0.0f)
            hp = m_settings.maxHp;
        m_hp          = Math::Clamp(hp, 0.0f, m_settings.maxHp);
        m_sinceDamage = m_settings.regenDelay;
    }

    void Health::restore(float hp, float sinceDamage)
    {
        if (!std::isfinite(hp))
            return;
        if (!std::isfinite(sinceDamage) || sinceDamage < 0.0f)
            sinceDamage = 0.0f;
        m_hp          = Math::Clamp(hp, 0.0f, m_settings.maxHp);
        m_sinceDamage = sinceDamage;
    }

    bool Health::applyDamage(float amount)
    {
        if (!std::isfinite(amount) || amount <= 0.0f || m_hp <= 0.0f)
            return false;
        m_hp -= amount;
        m_sinceDamage = 0.0f;
        if (m_hp > 0.0f)
            return false;
        m_hp = 0.0f;
        return true;
    }

    void Health::heal(float amount)
    {
        if (!std::isfinite(amount) || amount <= 0.0f || m_hp <= 0.0f)
            return;
        m_hp += amount;
        if (m_hp > m_settings.maxHp)
            m_hp = m_settings.maxHp;
    }

    void Health::tick(float dt)
    {
        if (!std::isfinite(dt) || dt < 0.0f)
            dt = 0.0f;
        if (m_hp <= 0.0f)
            return;
        m_sinceDamage += dt;
        if (m_sinceDamage < m_settings.regenDelay || m_hp >= m_settings.maxHp)
            return;
        m_hp += m_settings.regenPerSec * dt;
        if (m_hp > m_settings.maxHp)
            m_hp = m_settings.maxHp;
    }

    float Health::ratio() const
    {
        if (m_settings.maxHp <= 1.0e-6f)
            return 0.0f;
        const float r = m_hp / m_settings.maxHp;
        if (r < 0.0f)
            return 0.0f;
        if (r > 1.0f)
            return 1.0f;
        return r;
    }

} // namespace Dark
