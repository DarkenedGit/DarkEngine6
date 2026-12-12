#include "Weapons/ProjectileWeapon.h"

#include "Weapons/AimCone.h"
#include "Weapons/WeaponTuning.h"
#include "Assets/AssetManager.h"
#include "Audio/SoundClip.h"
#include "Character/SkillLimits.h"
#include "Math/MathDefines.h"
#include "Math/MathHelper.h"

namespace Dark
{
    using Math::Vector3f;

    namespace
    {
        Vector3f normalizeOr(const Vector3f& v, const Vector3f& fallback)
        {
            if (v.MagnitudeSqrd() < 1.0e-8f)
                return fallback;
            Vector3f n = v;
            n.Normalize();
            return n;
        }
    } // namespace

    ProjectileWeapon::ProjectileWeapon()
        : ProjectileWeapon(ProjectileWeaponDesc{})
    {
    }

    ProjectileWeapon::ProjectileWeapon(const ProjectileWeaponDesc& desc)
    {
        setDesc(desc);
    }

    void ProjectileWeapon::setDesc(const ProjectileWeaponDesc& desc)
    {
        m_desc = desc;
        if (m_desc.maxLive < 1)
            m_desc.maxLive = 1;
        if (m_desc.radius < 0.01f)
            m_desc.radius = 0.01f;
        if (m_desc.maxRange < 1.0f)
            m_desc.maxRange = 1.0f;
        if (m_desc.recoilPitchDeg < 0.0f)
            m_desc.recoilPitchDeg = 0.0f;
        if (m_desc.recoilYawDeg < 0.0f)
            m_desc.recoilYawDeg = 0.0f;
        m_pendingRecoil = {};
        m_shots.resize(m_desc.maxLive);
        for (LiveProjectile& s : m_shots)
            s.alive = false;
        m_impact.setDesc(m_desc.impactParticles);
        m_impact.stop(true);
    }

    void ProjectileWeapon::setImpactDesc(const ParticleEmitterDesc& desc)
    {
        m_desc.impactParticles = desc;
        m_impact.setDesc(desc);
        m_impact.stop(false);
    }

    void ProjectileWeapon::setAudio(Audio::AudioSystem* audio, AssetManager* assets, AssetID fireClip, AssetID hitClip, const Audio::SoundStimulus& fireStimulus, const Audio::SoundStimulus& hitStimulus, EntityID source)
    {
        m_audio         = audio;
        m_assets        = assets;
        m_fireClipId    = fireClip;
        m_hitClipId     = hitClip;
        m_fireStimulus  = fireStimulus;
        m_hitStimulus   = hitStimulus;
        m_source        = source;
    }

    void ProjectileWeapon::playFire(const Vector3f& origin, const Vector3f& aim)
    {
        if (!m_audio || !m_assets || m_fireClipId == NULL_ASSET)
            return;
        const auto clip = m_assets->getAs<Audio::SoundClip>(m_fireClipId);
        if (!clip)
            return;
        // Volume 0 still reports. play() alerts before the mixer accepts the voice.
        Audio::PlayDesc desc{};
        desc.spatial  = true;
        desc.position = origin;
        desc.volume   = m_desc.fireVolume;
        desc.sourceId = m_source;
        desc.stimulus = m_fireStimulus;
        desc.aim      = aim;
        m_audio->play(clip, desc);
    }

    void ProjectileWeapon::playHit(const Vector3f& point)
    {
        if (!m_audio || !m_assets || m_hitClipId == NULL_ASSET)
            return;
        const auto clip = m_assets->getAs<Audio::SoundClip>(m_hitClipId);
        if (!clip)
            return;
        Audio::PlayDesc desc{};
        desc.spatial  = true;
        desc.position = point;
        desc.volume   = m_desc.hitVolume;
        desc.sourceId = m_source;
        desc.stimulus = m_hitStimulus;
        m_audio->play(clip, desc);
    }

    void ProjectileWeapon::applyHit(const WeaponHit& hit, const Vector3f& fallbackDir, float damageScale, bool charged)
    {
        const float scale = damageScale > 0.0f ? damageScale : 1.0f;
        WeaponHit out = hit;
        out.damage    = m_desc.damage * scale;
        out.weapon    = WeaponKind::Projectile;
        out.charged   = charged;
        out.direction = normalizeOr(fallbackDir, Vector3f{ 0.0f, 0.0f, 1.0f });
        if (out.normal.MagnitudeSqrd() < 1.0e-8f)
            out.normal = normalizeOr(-fallbackDir, Vector3f{ 0.0f, 1.0f, 0.0f });

        m_impact.desc().direction = out.normal;
        m_impact.setTransform(out.point);
        m_impact.emitBurst(m_desc.impactBurst);
        playHit(out.point);
        emitHit(out);
    }

    bool ProjectileWeapon::resolveHitscan(const Vector3f& origin, const Vector3f& dir, const WeaponWorldQuery& world, float damageScale, bool charged)
    {
        const float range = m_desc.maxRange > 0.0f ? m_desc.maxRange : world.maxRange;
        WeaponHit   hit{};
        if (!weaponRaycastClosest(world, Math::Ray3f{ origin, dir }, range, hit))
            return false;
        applyHit(hit, dir, damageScale, charged);
        return true;
    }

    bool ProjectileWeapon::spawnShot(const Vector3f& origin, const Vector3f& velocity, float damageScale, bool charged)
    {
        int free = -1;
        int oldest = 0;
        float oldestAge = -1.0f;
        for (int i = 0; i < static_cast<int>(m_shots.size()); ++i)
        {
            LiveProjectile& s = m_shots[static_cast<size_t>(i)];
            if (!s.alive)
            {
                free = i;
                break;
            }
            if (s.age > oldestAge)
            {
                oldestAge = s.age;
                oldest    = i;
            }
        }
        const int idx = free >= 0 ? free : oldest;
        LiveProjectile& s = m_shots[static_cast<size_t>(idx)];
        s.position     = origin;
        s.prevPosition = origin;
        s.velocity     = velocity;
        s.age          = 0.0f;
        s.traveled     = 0.0f;
        s.damageScale  = damageScale > 0.0f ? damageScale : 1.0f;
        s.charged      = charged;
        s.alive        = true;
        return true;
    }

    bool ProjectileWeapon::fire(const WeaponFireRequest& req, const WeaponWorldQuery& world)
    {
        if (m_cooldown > 0.0f)
            return false;
        Vector3f    dir  = normalizeOr(req.direction, Vector3f{ 0.0f, 0.0f, 1.0f });
        if (req.spreadRadians > 1.0e-5f)
        {
            const float radius = std::sqrt(Math::RandF(0.0f, 1.0f)) * req.spreadRadians;
            const float around = Math::RandF(0.0f, Math::TwoPi);
            dir                = deflectAimDirection(dir, std::cos(around) * radius, std::sin(around) * radius);
        }
        const float    cool = clampSkill(req.cooldownScale, kCooldownScaleMin, kCooldownScaleMax);
        startCooldown((m_desc.cooldown > 0.0f ? m_desc.cooldown : 0.0f) * cool);
        playFire(req.origin, dir);
        punchRecoil(req.recoilScale);
        const float scale = req.damageScale > 0.0f ? req.damageScale : 1.0f;

        if (isInstant())
        {
            resolveHitscan(req.origin, dir, world, scale, req.charged);
            return true;
        }

        spawnShot(req.origin, dir * m_desc.speed, scale, req.charged);
        return true;
    }

    void ProjectileWeapon::setRecoilDegrees(float pitchDeg, float yawDeg)
    {
        m_desc.recoilPitchDeg = pitchDeg < 0.0f ? 0.0f : pitchDeg;
        m_desc.recoilYawDeg   = yawDeg < 0.0f ? 0.0f : yawDeg;
    }

    RecoilKick ProjectileWeapon::takeRecoil()
    {
        const RecoilKick k = m_pendingRecoil;
        m_pendingRecoil    = {};
        return k;
    }

    void ProjectileWeapon::punchRecoil(float recoilScale)
    {
        // Per shot. m_desc stays authored so the next scale-1 shot is not permanently reduced.
        // The weapon clamp is wider than the Shoot skill floor. Skill still clamps before this.
        const WeaponTuning& tune = weaponTuning();
        const float         kick = clampSkill(recoilScale, tune.recoilScaleMin, tune.recoilScaleMax);
        const float pitchDeg = m_desc.recoilPitchDeg * kick;
        const float yawDeg   = m_desc.recoilYawDeg * kick;
        m_pendingRecoil.pitch = pitchDeg * Math::DegToRad;
        if (yawDeg > 0.0f)
            m_pendingRecoil.yaw = Math::RandF(-yawDeg, yawDeg) * Math::DegToRad;
        else
            m_pendingRecoil.yaw = 0.0f;
    }

    void ProjectileWeapon::tickShot(LiveProjectile& shot, float dt, const WeaponWorldQuery& world)
    {
        if (!shot.alive || dt <= 0.0f)
            return;

        shot.prevPosition = shot.position;
        shot.velocity.y -= m_desc.gravity * dt;
        const Vector3f delta = shot.velocity * dt;

        WeaponHit hit{};
        if (weaponSweepClosest(world, shot.position, delta, m_desc.radius, hit))
        {
            shot.alive = false;
            applyHit(hit, shot.velocity, shot.damageScale, shot.charged);
            return;
        }

        shot.position += delta;
        shot.age += dt;
        shot.traveled += delta.Magnitude();
        if (shot.age >= m_desc.maxLife || shot.traveled >= m_desc.maxRange)
            shot.alive = false;
    }

    void ProjectileWeapon::tick(float dt, const WeaponWorldQuery& world)
    {
        tickCooldown(dt);
        for (LiveProjectile& s : m_shots)
        {
            if (s.alive)
                tickShot(s, dt, world);
        }
        m_impact.update(dt);
    }

    void ProjectileWeapon::clear()
    {
        m_cooldown = 0.0f;
        m_pendingRecoil = {};
        for (LiveProjectile& s : m_shots)
            s.alive = false;
        m_impact.stop(true);
    }

    void ProjectileWeapon::restoreShots(const std::vector<LiveProjectile>& shots)
    {
        const size_t cap = m_desc.maxLive > 0 ? static_cast<size_t>(m_desc.maxLive) : 0;
        m_shots.assign(cap, LiveProjectile{});
        size_t slot = 0;
        for (const LiveProjectile& shot : shots)
        {
            if (!shot.alive || slot >= cap)
                continue;
            m_shots[slot] = shot;
            ++slot;
        }
    }

} // namespace Dark
