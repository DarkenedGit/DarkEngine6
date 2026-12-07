// NetAttackReplication.cpp — client attacks on host actors: AttackRequest and HitEvent (NetworkSystem::)
#include "Network/NetworkSystem.h"
#include "Network/NetworkSystemInternal.h"
#include "Network/Protocol.h"
#include "Core/Log.h"
#include "ECS/World.h"

#include <cmath>

namespace Dark
{
    using namespace NetSysDetail;

    namespace
    {
        constexpr float kMaxCoord = 1.0e6f;

        bool inRange(float v, float lo, float hi)
        {
            return std::isfinite(v) && v >= lo && v <= hi;
        }

        bool coordOk(float x, float y, float z)
        {
            return inRange(x, -kMaxCoord, kMaxCoord) && inRange(y, -kMaxCoord, kMaxCoord) && inRange(z, -kMaxCoord, kMaxCoord);
        }

        bool kindOk(uint8_t kind)
        {
            return kind > static_cast<uint8_t>(NetAttackKind::None) && kind < static_cast<uint8_t>(NetAttackKind::Count);
        }

        bool attackRequestValid(const AttackRequestPayload& p)
        {
            if (!kindOk(p.kind) || !coordOk(p.ox, p.oy, p.oz) || !coordOk(p.hx, p.hy, p.hz) || !inRange(p.amount, 0.0f, kNetMaxAttackDamage))
                return false;
            if (!inRange(p.ax, -1.5f, 1.5f) || !inRange(p.ay, -1.5f, 1.5f) || !inRange(p.az, -1.5f, 1.5f))
                return false;
            const float len2 = p.ax * p.ax + p.ay * p.ay + p.az * p.az;
            return len2 >= 0.81f && len2 <= 1.21f;
        }

        bool hitEventValid(const HitEventPayload& p)
        {
            return kindOk(p.kind) && inRange(p.amount, 0.0f, kNetMaxPawnDamage) && inRange(p.health, 0.0f, kNetMaxPawnDamage * 100.0f) && coordOk(p.hx, p.hy, p.hz) &&
                   inRange(p.dx, -1.5f, 1.5f) && inRange(p.dy, -1.5f, 1.5f) && inRange(p.dz, -1.5f, 1.5f);
        }

        AttackRequestPayload toWire(NetId target, const NetAttackRequest& r)
        {
            AttackRequestPayload p;
            p.kind        = static_cast<uint8_t>(r.kind);
            p.part        = r.part;
            p.flags       = r.flags;
            p.seq         = r.seq;
            p.targetNetId = target;
            p.tick        = r.tick;
            p.ox = r.aimOrigin.x;
            p.oy = r.aimOrigin.y;
            p.oz = r.aimOrigin.z;
            p.ax = r.aimDir.x;
            p.ay = r.aimDir.y;
            p.az = r.aimDir.z;
            p.hx = r.hitPoint.x;
            p.hy = r.hitPoint.y;
            p.hz = r.hitPoint.z;
            p.amount = r.amount;
            return p;
        }

        NetAttackRequest fromWire(const AttackRequestPayload& p)
        {
            NetAttackRequest r;
            r.kind      = static_cast<NetAttackKind>(p.kind);
            r.part      = p.part;
            r.flags     = p.flags;
            r.seq       = p.seq;
            r.tick      = p.tick;
            r.aimOrigin = Math::Vector3f(p.ox, p.oy, p.oz);
            r.aimDir    = Math::Vector3f(p.ax, p.ay, p.az);
            r.hitPoint  = Math::Vector3f(p.hx, p.hy, p.hz);
            r.amount    = p.amount;
            return r;
        }
    } // namespace

    bool NetworkSystem::sendAttackRequest(World& world, Entity target, const NetAttackRequest& request)
    {
        Peer* server = nullptr;
        for (auto& p : m_peers)
        {
            if (p && p->tokenSeen)
            {
                server = p.get();
                break;
            }
        }
        if (m_role != NetRole::Client || !server || !m_hasRecvTick || !target.valid() || !world.alive(target))
            return false;
        const NetworkedComponent* nc = world.get<NetworkedComponent>(target);
        if (!nc || nc->netId == NULL_NET_ID || isPawnPrefab(nc->prefab) || !localPawn().valid())
            return false;
        NetAttackRequest stamped = request;
        // The tick of the world the player saw: the interpolated render tick, else the newest snapshot.
        stamped.tick = m_hasRenderTick && m_renderTick > 0.0 ? static_cast<uint32_t>(m_renderTick) : m_latestRecvTick;
        const AttackRequestPayload p = toWire(nc->netId, stamped);
        if (!attackRequestValid(p))
        {
            warnNan("attack request");
            return false;
        }
        uint8_t      buf[kAttackRequestBytes];
        PacketWriter w;
        if (!w.begin(buf, sizeof(buf)) || !writeAttackRequest(w, p))
            return false;
        return server->channel.queueReliable(static_cast<uint8_t>(NetOpcode::AttackRequest), buf, w.size());
    }

    void NetworkSystem::applyAttackRequest(World& world, Peer& peer, const uint8_t* payload, uint32_t size)
    {
        PacketReader         r;
        AttackRequestPayload p;
        auto drop = [&](const char* why) {
            ++m_attacksDropped;
            warnDrop(why);
            // A numbered request gets an answer, so the client can drop its prediction now.
            if (p.seq != 0 && peer.tokenSeen)
                sendAttackReject(peer.id, p.seq, kAttackRejectDropped);
        };
        if (!payload || !r.begin(payload, size) || !readAttackRequest(r, p))
        {
            p.seq = 0; // a short payload's number is not trusted
            drop("attack request size");
            return;
        }
        if (!peer.tokenSeen || !attackRequestValid(p))
        {
            drop("attack request values");
            return;
        }
        // A view older than the window, or from the future, cannot be checked against this world.
        const int32_t age = static_cast<int32_t>(m_serverTick - p.tick);
        if (age < 0 || age > static_cast<int32_t>(kNetMaxAttackAgeTicks))
        {
            drop("attack request tick");
            return;
        }
        Entity attacker{};
        for (const auto& kv : m_entityToNet)
        {
            const Entity              e{ kv.first };
            const NetworkedComponent* nc = world.get<NetworkedComponent>(e);
            if (nc && nc->owner == peer.id && isPawnPrefab(nc->prefab) && world.alive(e))
            {
                attacker = e;
                break;
            }
        }
        const Entity              target = entityFor(p.targetNetId);
        const NetworkedComponent* tnc    = target.valid() ? world.get<NetworkedComponent>(target) : nullptr;
        if (!attacker.valid() || !tnc || !world.alive(target) || isPawnPrefab(tnc->prefab))
        {
            drop("attack request target");
            return;
        }
        if (m_attackFn)
            m_attackFn(world, peer.id, attacker, target, fromWire(p), m_serverTick, m_attackUser);
    }

    bool NetworkSystem::broadcastHitEvent(World& world, Entity target, Entity source, const NetHitEvent& hit)
    {
        if (m_role != NetRole::Host || !target.valid())
            return false;
        const NetId targetId = netIdFor(target);
        if (targetId == NULL_NET_ID)
            return false;
        HitEventPayload p;
        p.targetNetId = targetId;
        p.sourceNetId = source.valid() && world.alive(source) ? netIdFor(source) : NULL_NET_ID;
        p.kind        = static_cast<uint8_t>(hit.kind);
        p.part        = hit.part;
        p.result      = hit.result;
        p.seq         = hit.seq;
        p.amount      = hit.amount;
        p.health      = hit.health;
        p.hx = hit.hitPoint.x;
        p.hy = hit.hitPoint.y;
        p.hz = hit.hitPoint.z;
        p.dx = hit.hitDir.x;
        p.dy = hit.hitDir.y;
        p.dz = hit.hitDir.z;
        if (!hitEventValid(p))
        {
            warnNan("hit event");
            return false;
        }
        uint8_t      buf[kHitEventBytes];
        PacketWriter w;
        if (!w.begin(buf, sizeof(buf)) || !writeHitEvent(w, p))
            return false;
        bool sent = false;
        for (auto& peer : m_peers)
        {
            if (peer && peer->tokenSeen)
                sent = peer->channel.queueReliable(static_cast<uint8_t>(NetOpcode::HitEvent), buf, w.size()) || sent;
        }
        return sent;
    }

    void NetworkSystem::applyHitEvent(World& world, const uint8_t* payload, uint32_t size)
    {
        PacketReader    r;
        HitEventPayload p;
        if (!payload || !r.begin(payload, size) || !readHitEvent(r, p))
            return;
        if (!hitEventValid(p))
        {
            warnNan("hit event");
            return;
        }
        const Entity target = entityFor(p.targetNetId);
        if (!target.valid() || !world.alive(target))
            return;
        const Entity source = p.sourceNetId != NULL_NET_ID ? entityFor(p.sourceNetId) : Entity{};
        if (!m_hitFn)
            return;
        NetHitEvent hit;
        hit.kind     = static_cast<NetAttackKind>(p.kind);
        hit.part     = p.part;
        hit.result   = p.result;
        hit.seq      = p.seq;
        hit.amount   = p.amount;
        hit.health   = p.health;
        hit.hitPoint = Math::Vector3f(p.hx, p.hy, p.hz);
        hit.hitDir   = Math::Vector3f(p.dx, p.dy, p.dz);
        m_hitFn(world, target, source.valid() && world.alive(source) ? source : Entity{}, hit, m_hitUser);
    }

    bool NetworkSystem::sendAttackReject(ClientId to, uint8_t seq, uint8_t verdict)
    {
        if (m_role != NetRole::Host || seq == 0)
            return false;
        Peer* peer = findPeerById(to);
        if (!peer || !peer->tokenSeen)
            return false;
        AttackRejectPayload p;
        p.seq     = seq;
        p.verdict = verdict;
        uint8_t      buf[kAttackRejectBytes];
        PacketWriter w;
        if (!w.begin(buf, sizeof(buf)) || !writeAttackReject(w, p))
            return false;
        return peer->channel.queueReliable(static_cast<uint8_t>(NetOpcode::AttackReject), buf, w.size());
    }

    void NetworkSystem::applyAttackReject(World& world, const uint8_t* payload, uint32_t size)
    {
        PacketReader        r;
        AttackRejectPayload p;
        if (!payload || !r.begin(payload, size) || !readAttackReject(r, p) || p.seq == 0)
            return;
        if (m_rejectFn)
            m_rejectFn(world, p.seq, p.verdict, m_rejectUser);
    }

} // namespace Dark
