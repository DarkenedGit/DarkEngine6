// NetworkSystem.cpp — façade: ctor, setters, peers, logging helpers
#include "Network/NetworkSystem.h"
#include "Network/NetworkSystemInternal.h"
#include "Network/Protocol.h"
#include "Network/UdpSocket.h"
#include "Core/Log.h"
#include "Core/UUID.h"
#include "ECS/Components.h"
#include "ECS/World.h"

#include <cstring>
#include <memory>
#include <vector>

namespace Dark
{
    using namespace NetSysDetail;

    NetworkSystem::NetworkSystem() = default;

    NetworkSystem::~NetworkSystem()
    {
        // World may already be destroyed in tests that declare NetworkSystem first.
        m_world = nullptr;
        shutdown();
    }

    void NetworkSystem::setTransport(ITransport* transport)
    {
        if (m_role != NetRole::Idle)
        {
            DE_LOG_ERROR(LogCategory::Networking, "NetworkSystem: setTransport while not Idle");
            return;
        }
        closeOwned();
        m_injected = transport;
    }

    void NetworkSystem::setSpawnCallback(NetSpawnFn fn, void* user)
    {
        m_spawnFn   = fn;
        m_spawnUser = user;
    }

    void NetworkSystem::setDespawnCallback(NetDespawnFn fn, void* user)
    {
        m_despawnFn   = fn;
        m_despawnUser = user;
    }

    void NetworkSystem::setPhysicsCallbacks(NetPhysicsReadFn read, NetPhysicsApplyFn apply, void* user)
    {
        m_physReadFn  = read;
        m_physApplyFn = apply;
        m_physUser    = user;
    }

    void NetworkSystem::setActorCallbacks(NetActorReadFn read, NetActorApplyFn apply, void* user)
    {
        m_actorReadFn  = read;
        m_actorApplyFn = apply;
        m_actorUser    = user;
    }

    void NetworkSystem::setPawnDamageCallback(NetPawnDamageFn fn, void* user)
    {
        m_pawnDamageFn   = fn;
        m_pawnDamageUser = user;
    }

    void NetworkSystem::setAttackRequestCallback(NetAttackRequestFn fn, void* user)
    {
        m_attackFn   = fn;
        m_attackUser = user;
    }

    void NetworkSystem::setHitEventCallback(NetHitEventFn fn, void* user)
    {
        m_hitFn   = fn;
        m_hitUser = user;
    }

    void NetworkSystem::setHostTickCallback(NetHostTickFn fn, void* user)
    {
        m_hostTickFn   = fn;
        m_hostTickUser = user;
    }

    void NetworkSystem::setPawnVitalCallback(NetPawnVitalFn fn, void* user)
    {
        m_vitalFn   = fn;
        m_vitalUser = user;
    }

    void NetworkSystem::setAttackRejectCallback(NetAttackRejectFn fn, void* user)
    {
        m_rejectFn   = fn;
        m_rejectUser = user;
    }

    void NetworkSystem::setPeerCallback(NetPeerFn fn, void* user)
    {
        m_peerFn   = fn;
        m_peerUser = user;
    }

    void NetworkSystem::setSceneMode(uint8_t mode)
    {
        m_sceneMode = mode;
    }

    void NetworkSystem::setWantsPawn(bool wants)
    {
        m_wantsPawn = wants ? 1 : 0;
    }

    void NetworkSystem::setPlayerName(const char* name)
    {
        copyNetName(m_name, name);
    }

    bool NetworkSystem::isValid() const
    {
        return transport() != nullptr;
    }

    Address NetworkSystem::boundAddress() const
    {
        ITransport* t = transport();
        return t ? t->localAddress() : Address{};
    }

    uint32_t NetworkSystem::peerCount() const
    {
        if (m_role != NetRole::Host)
            return 0;
        uint32_t n = 0;
        for (const auto& p : m_peers)
            n += (p && p->tokenSeen) ? 1u : 0u;
        return n;
    }

    uint32_t NetworkSystem::hostPeerSlotCount() const
    {
        if (m_role != NetRole::Host)
            return 0;
        uint32_t n = 0;
        for (const auto& p : m_peers)
            n += p ? 1u : 0u;
        return n;
    }

    bool NetworkSystem::isConnected(ClientId id) const
    {
        if (m_role == NetRole::Idle || m_role == NetRole::Joining)
            return false;
        if (id == ClientId::Host && (m_role == NetRole::Host || m_localId != ClientId::Invalid))
            return true;
        const Peer* p = findPeerById(id);
        return p && p->tokenSeen;
    }

    float NetworkSystem::rttMs(ClientId) const
    {
        return 0.f;
    }

    uint64_t NetworkSystem::reliableResends() const
    {
        uint64_t n = m_reliableResends;
        for (const auto& p : m_peers)
        {
            if (p)
                n += p->channel.resends();
        }
        return n;
    }

    void NetworkSystem::logAddress(const char* prefix, const Address& addr) const
    {
        const uint32_t ip = addr.ipv4;
        DE_LOG_INFO(LogCategory::Networking, "{} {}.{}.{}.{}:{}", prefix, (ip >> 24) & 255u, (ip >> 16) & 255u, (ip >> 8) & 255u, ip & 255u, addr.port);
    }

    void NetworkSystem::warnDrop(const char* why)
    {
        ++m_packetsDropped;
        if (m_lastDropWarnSec < 0.0 || (m_now - m_lastDropWarnSec) >= 1.f)
        {
            m_lastDropWarnSec = m_now;
            DE_LOG_WARN(LogCategory::Networking, "NetworkSystem: dropped packet ({})", why);
        }
    }

    void NetworkSystem::warnNan(const char* why)
    {
        if (m_lastNanWarnSec < 0.0 || (m_now - m_lastNanWarnSec) >= 1.f)
        {
            m_lastNanWarnSec = m_now;
            DE_LOG_WARN(LogCategory::Networking, "NetworkSystem: non-finite pose ({})", why);
        }
    }

    void NetworkSystem::resetToIdle()
    {
        const NetRole previous = m_role;
        m_role                 = NetRole::Idle;
        m_localId              = ClientId::Invalid;
        m_peers.clear();
        m_rates.clear();
        m_sessionToken     = 0;
        m_joinCookie       = 0;
        std::memset(m_cookieKey, 0, sizeof(m_cookieKey));
        m_serverTick       = 0;
        m_echoTick         = 0;
        m_joinTimeoutAccum = 0.f;
        m_joinRetryAccum   = 0.f;
        m_netAccum         = 0.f;
        // Every stored timestamp is relative to m_now, so they restart together.
        m_now              = 0.0;
        m_lastMagicWarnSec = -1.0;
        m_lastDropWarnSec  = -1.0;
        m_lastNanWarnSec   = -1.0;
        m_serverAddr       = {};
        m_playerId         = UUID{ 0ull };
        m_latestRecvTick   = 0;
        m_hasRecvTick      = false;
        m_pawnVitalSent    = false;
        m_pawnVitalHp      = 0.f;
        m_vitalsDropped    = 0;
        resetRenderClock();
        if (previous == NetRole::Client)
            destroyRemoteReplicas();
        else if (previous == NetRole::Host)
            parkHostReplicas();
        else
            clearReplicaMaps();
        drainInjected();
    }

    NetworkSystem::Peer* NetworkSystem::findPeerByAddr(const Address& addr)
    {
        for (auto& p : m_peers)
        {
            if (p && p->addr == addr)
                return p.get();
        }
        return nullptr;
    }

    const NetworkSystem::Peer* NetworkSystem::findPeerByAddr(const Address& addr) const
    {
        for (const auto& p : m_peers)
        {
            if (p && p->addr == addr)
                return p.get();
        }
        return nullptr;
    }

    NetworkSystem::Peer* NetworkSystem::findPeerById(ClientId id)
    {
        for (auto& p : m_peers)
        {
            if (p && p->id == id)
                return p.get();
        }
        return nullptr;
    }

    const NetworkSystem::Peer* NetworkSystem::findPeerById(ClientId id) const
    {
        for (const auto& p : m_peers)
        {
            if (p && p->id == id)
                return p.get();
        }
        return nullptr;
    }

    ClientId NetworkSystem::allocateClientId() const
    {
        for (uint8_t i = 1; i < static_cast<uint8_t>(kNetMaxClients); ++i)
        {
            const ClientId id = static_cast<ClientId>(i);
            if (!findPeerById(id))
                return id;
        }
        return ClientId::Invalid;
    }

    void NetworkSystem::erasePeer(Peer* peer)
    {
        for (size_t i = 0; i < m_peers.size(); ++i)
        {
            if (m_peers[i].get() == peer)
            {
                m_reliableResends += m_peers[i]->channel.resends();
                m_peers.erase(m_peers.begin() + static_cast<std::ptrdiff_t>(i));
                return;
            }
        }
    }

    void NetworkSystem::notifyPeer(const Peer& peer, NetPeerEvent event)
    {
        if (!m_peerFn)
            return;
        NetPeerInfo info;
        info.id        = peer.id;
        info.addr      = peer.addr;
        info.playerId  = peer.playerId;
        info.wantsPawn = peer.wantsPawn;
        m_peerFn(info, event, m_peerUser);
    }

} // namespace Dark
