// NetActorReplication.cpp — host-authoritative actors: ActorState and PawnDamage (NetworkSystem::)
#include "Network/NetworkSystem.h"
#include "Network/NetworkSystemInternal.h"
#include "Network/Protocol.h"
#include "Core/Log.h"
#include "ECS/World.h"

#include <algorithm>
#include <cmath>

namespace Dark
{
    using namespace NetSysDetail;

    namespace
    {
        // Bounds for values a hostile or corrupt PawnDamage could use to wedge the owner's body.
        constexpr float kMaxStatusSeconds    = 60.0f;
        constexpr float kMaxKnockbackMetres  = 50.0f;
        constexpr float kMaxKnockbackSeconds = 10.0f;
        constexpr float kMaxStatusMagnitude  = 10000.0f;
        constexpr float kMaxHitCoord         = 1.0e6f;

        bool inRange(float v, float lo, float hi)
        {
            return std::isfinite(v) && v >= lo && v <= hi;
        }

        bool pawnDamageValid(const PawnDamagePayload& p)
        {
            return inRange(p.amount, 0.0f, kNetMaxPawnDamage) && inRange(p.poiseDamage, 0.0f, kNetMaxPawnDamage) && inRange(p.armorPen, 0.0f, 1.0f) &&
                   inRange(p.statusMagnitude, 0.0f, kMaxStatusMagnitude) && inRange(p.statusDuration, 0.0f, kMaxStatusSeconds) && inRange(p.knockbackMetres, 0.0f, kMaxKnockbackMetres) &&
                   inRange(p.knockbackSeconds, 0.0f, kMaxKnockbackSeconds) && inRange(p.hx, -kMaxHitCoord, kMaxHitCoord) && inRange(p.hy, -kMaxHitCoord, kMaxHitCoord) &&
                   inRange(p.hz, -kMaxHitCoord, kMaxHitCoord) && inRange(p.dx, -1.5f, 1.5f) && inRange(p.dy, -1.5f, 1.5f) && inRange(p.dz, -1.5f, 1.5f);
        }

        PawnDamagePayload toWire(NetId target, const NetPawnDamage& d)
        {
            PawnDamagePayload p;
            p.targetNetId      = target;
            p.sourceNetId      = d.source;
            p.type             = d.type;
            p.part             = d.part;
            p.statusId         = d.statusId;
            p.teamSource       = d.teamSource;
            p.flags            = d.flags;
            p.skipHitReaction  = d.skipHitReaction ? 1u : 0u;
            p.amount           = d.amount;
            p.poiseDamage      = d.poiseDamage;
            p.armorPen         = d.armorPen;
            p.hx               = d.hitPoint.x;
            p.hy               = d.hitPoint.y;
            p.hz               = d.hitPoint.z;
            p.dx               = d.hitDir.x;
            p.dy               = d.hitDir.y;
            p.dz               = d.hitDir.z;
            p.statusMagnitude  = d.statusMagnitude;
            p.statusDuration   = d.statusDuration;
            p.knockbackMetres  = d.knockbackMetres;
            p.knockbackSeconds = d.knockbackSeconds;
            return p;
        }

        NetPawnDamage fromWire(const PawnDamagePayload& p)
        {
            NetPawnDamage d;
            d.source           = p.sourceNetId;
            d.type             = p.type;
            d.part             = p.part;
            d.statusId         = p.statusId;
            d.teamSource       = p.teamSource;
            d.flags            = p.flags;
            d.skipHitReaction  = p.skipHitReaction != 0;
            d.amount           = p.amount;
            d.poiseDamage      = p.poiseDamage;
            d.armorPen         = p.armorPen;
            d.hitPoint         = Math::Vector3f(p.hx, p.hy, p.hz);
            d.hitDir           = Math::Vector3f(p.dx, p.dy, p.dz);
            d.statusMagnitude  = p.statusMagnitude;
            d.statusDuration   = p.statusDuration;
            d.knockbackMetres  = p.knockbackMetres;
            d.knockbackSeconds = p.knockbackSeconds;
            return d;
        }
    } // namespace

    void NetworkSystem::collectActorStates(World& world)
    {
        m_actorOut.clear();
        if (!m_actorReadFn)
            return;
        std::vector<ActorStateEntry> deaths;
        for (const auto& kv : m_netToEntity)
        {
            const NetId  id = kv.first;
            const Entity e{ kv.second };
            NetActorSample s;
            if (!m_actorReadFn(world, e, s, m_actorUser))
            {
                m_actorDead.erase(id);
                continue;
            }
            ActorStateEntry entry;
            entry.netId     = id;
            entry.health    = s.health;
            entry.maxHealth = s.maxHealth;
            entry.vx        = s.planarVelocity.x;
            entry.vz        = s.planarVelocity.z;
            entry.windup    = s.windup;
            entry.flags     = static_cast<uint8_t>((s.dead ? kActorFlagDead : 0) | (s.jumping ? kActorFlagJumping : 0) | (s.staggered ? kActorFlagStaggered : 0));
            if (!std::isfinite(entry.health) || !std::isfinite(entry.maxHealth) || !std::isfinite(entry.vx) || !std::isfinite(entry.vz) || !std::isfinite(entry.windup))
            {
                warnNan("actor state");
                continue;
            }
            m_actorOut.push_back(entry);
            bool& wasDead = m_actorDead[id];
            if (s.dead && !wasDead)
                deaths.push_back(entry);
            wasDead = s.dead;
        }
        // A death is also sent reliably so a lost datagram never leaves a corpse standing on a client.
        for (const ActorStateEntry& entry : deaths)
        {
            uint8_t      buf[kActorStateHeaderBytes + kActorStateEntryBytes];
            PacketWriter w;
            if (!w.begin(buf, sizeof(buf)) || !writeActorStateHeader(w, m_serverTick, 1) || !writeActorStateEntry(w, entry))
                continue;
            for (auto& p : m_peers)
            {
                if (p && p->tokenSeen)
                    p->channel.queueReliable(static_cast<uint8_t>(NetOpcode::ActorState), buf, w.size());
            }
        }
    }

    void NetworkSystem::sendActorStates(Peer& peer)
    {
        // Same chunking as PhysicsState: flush what is pending before setting the next unreliable payload.
        for (size_t first = 0; first < m_actorOut.size(); first += kNetActorsPerPacket)
        {
            const size_t count = std::min<size_t>(kNetActorsPerPacket, m_actorOut.size() - first);
            uint8_t      buf[kActorStateHeaderBytes + kNetActorsPerPacket * kActorStateEntryBytes];
            PacketWriter w;
            if (!w.begin(buf, sizeof(buf)) || !writeActorStateHeader(w, m_serverTick, static_cast<uint8_t>(count)))
                return;
            for (size_t i = 0; i < count; ++i)
            {
                if (!writeActorStateEntry(w, m_actorOut[first + i]))
                    return;
            }
            flushPeer(peer);
            if (!peer.channel.setUnreliable(static_cast<uint8_t>(NetOpcode::ActorState), buf, w.size()))
                return;
        }
    }

    void NetworkSystem::applyActorState(World& world, const uint8_t* payload, uint32_t size)
    {
        PacketReader r;
        uint32_t     serverTick = 0;
        uint8_t      count      = 0;
        if (!payload || !r.begin(payload, size) || !readActorStateHeader(r, serverTick, count))
            return;
        if (count > kNetMaxReplicated)
        {
            warnDrop("actor state count");
            return;
        }
        for (uint8_t i = 0; i < count; ++i)
        {
            ActorStateEntry entry;
            if (!readActorStateEntry(r, entry))
                return;
            const Entity e = entityFor(entry.netId);
            if (!e.valid())
                continue;
            if (!std::isfinite(entry.health) || !std::isfinite(entry.maxHealth) || !std::isfinite(entry.vx) || !std::isfinite(entry.vz) || !std::isfinite(entry.windup))
            {
                warnNan("actor state");
                continue;
            }
            const bool dead = (entry.flags & kActorFlagDead) != 0;
            // Unreliable states can arrive late or out of order. The reliable death copy may share the
            // tick of the last unreliable state; anything older than what was applied is stale.
            auto known = m_actorIn.find(entry.netId);
            if (known != m_actorIn.end())
            {
                const int32_t age = static_cast<int32_t>(serverTick - known->second);
                if (age < 0 || (age == 0 && !dead))
                    continue;
            }
            m_actorIn[entry.netId] = serverTick;
            if (!m_actorApplyFn)
                continue;
            NetActorState state;
            state.tick                   = serverTick;
            state.sample.maxHealth       = std::max(0.0f, entry.maxHealth);
            state.sample.health          = std::clamp(entry.health, 0.0f, state.sample.maxHealth);
            state.sample.planarVelocity  = Math::Vector3f(entry.vx, 0.0f, entry.vz);
            state.sample.windup          = std::max(0.0f, entry.windup);
            state.sample.dead            = dead;
            state.sample.jumping         = (entry.flags & kActorFlagJumping) != 0;
            state.sample.staggered       = (entry.flags & kActorFlagStaggered) != 0;
            m_actorApplyFn(world, e, entry.netId, state, m_actorUser);
        }
    }

    bool NetworkSystem::sendPawnDamage(World& world, Entity pawn, const NetPawnDamage& damage)
    {
        if (m_role != NetRole::Host || !pawn.valid() || !world.alive(pawn))
            return false;
        const NetworkedComponent* nc = world.get<NetworkedComponent>(pawn);
        if (!nc || nc->netId == NULL_NET_ID || nc->owner == ClientId::Host || nc->owner == ClientId::Invalid || !isPawnPrefab(nc->prefab))
            return false;
        Peer* peer = findPeerById(nc->owner);
        if (!peer || !peer->tokenSeen)
            return false;
        const PawnDamagePayload p = toWire(nc->netId, damage);
        if (!pawnDamageValid(p))
        {
            warnNan("pawn damage");
            return false;
        }
        uint8_t      buf[kPawnDamageBytes];
        PacketWriter w;
        if (!w.begin(buf, sizeof(buf)) || !writePawnDamage(w, p))
            return false;
        return peer->channel.queueReliable(static_cast<uint8_t>(NetOpcode::PawnDamage), buf, w.size());
    }

    void NetworkSystem::applyPawnDamage(World& world, const uint8_t* payload, uint32_t size)
    {
        PacketReader      r;
        PawnDamagePayload p;
        if (!payload || !r.begin(payload, size) || !readPawnDamage(r, p))
            return;
        // Only the local pawn: the host never decides another player's body here.
        const Entity pawn = localPawn();
        if (!pawn.valid() || p.targetNetId == NULL_NET_ID || p.targetNetId != netIdFor(pawn))
        {
            warnDrop("pawn damage target");
            return;
        }
        if (!pawnDamageValid(p))
        {
            warnNan("pawn damage");
            return;
        }
        if (m_pawnDamageFn)
            m_pawnDamageFn(world, pawn, fromWire(p), m_pawnDamageUser);
    }


    bool NetworkSystem::sendPawnVital(World& world, Entity pawn, float hp)
    {
        if (m_role != NetRole::Client || !pawn.valid() || !world.alive(pawn) || !std::isfinite(hp) || hp < 0.0f)
            return false;
        const NetworkedComponent* nc = world.get<NetworkedComponent>(pawn);
        if (!nc || nc->netId == NULL_NET_ID || !isPawnPrefab(nc->prefab))
            return false;
        Peer* server = nullptr;
        for (auto& p : m_peers)
        {
            if (p && p->tokenSeen)
            {
                server = p.get();
                break;
            }
        }
        if (!server)
            return false;
        const float clamped = std::min(hp, kNetMaxPawnVitalHp);
        PawnVitalPayload payload;
        payload.netId = nc->netId;
        payload.hp    = clamped;
        uint8_t      buf[kPawnVitalBytes];
        PacketWriter w;
        if (!w.begin(buf, sizeof(buf)) || !writePawnVital(w, payload))
            return false;
        if (!server->channel.queueReliable(static_cast<uint8_t>(NetOpcode::PawnVital), buf, w.size()))
            return false;
        m_pawnVitalSent = true;
        m_pawnVitalHp   = clamped;
        return true;
    }

    bool NetworkSystem::reportPawnVital(World& world, Entity pawn, float hp)
    {
        if (!std::isfinite(hp) || hp < 0.0f)
            return false;
        const float clamped = std::min(hp, kNetMaxPawnVitalHp);
        const bool  dead    = clamped <= 0.0f;
        const bool  wasDead = m_pawnVitalSent && m_pawnVitalHp <= 0.0f;
        const bool  first   = !m_pawnVitalSent;
        const bool  life    = m_pawnVitalSent && dead != wasDead;
        const bool  amount  = m_pawnVitalSent && !dead && !wasDead && std::fabs(clamped - m_pawnVitalHp) >= kNetPawnVitalEpsilon;
        if (!first && !life && !amount)
            return false;
        return sendPawnVital(world, pawn, clamped);
    }

    void NetworkSystem::applyPawnVital(World& world, Peer& peer, const uint8_t* payload, uint32_t size)
    {
        PacketReader     r;
        PawnVitalPayload p;
        auto drop = [&](const char* why) {
            ++m_vitalsDropped;
            warnDrop(why);
        };
        if (!payload || !r.begin(payload, size) || !readPawnVital(r, p))
        {
            drop("pawn vital size");
            return;
        }
        if (!peer.tokenSeen || p.netId == NULL_NET_ID || !std::isfinite(p.hp) || p.hp < 0.0f || p.hp > kNetMaxPawnVitalHp)
        {
            drop("pawn vital values");
            return;
        }
        const Entity pawn = entityFor(p.netId);
        if (!pawn.valid() || !world.alive(pawn))
        {
            drop("pawn vital target");
            return;
        }
        const NetworkedComponent* nc = world.get<NetworkedComponent>(pawn);
        if (!nc || nc->owner != peer.id || !isPawnPrefab(nc->prefab))
        {
            drop("pawn vital owner");
            return;
        }
        if (m_vitalFn)
            m_vitalFn(world, pawn, p.hp, m_vitalUser);
    }

} // namespace Dark
