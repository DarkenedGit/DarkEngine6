// NetworkSystemDispatch.cpp — datagram handlers, timeouts, poll/flush (NetworkSystem::)
#include "Network/NetworkSystem.h"
#include "Network/NetworkSystemInternal.h"
#include "Network/Protocol.h"
#include "Network/UdpSocket.h"
#include "Core/Hmac.h"
#include "Core/Log.h"
#include "Core/SecureRandom.h"
#include "Core/UUID.h"
#include "ECS/Components.h"
#include "ECS/World.h"

#include <cstring>
#include <memory>
#include <vector>

namespace Dark
{
    using namespace NetSysDetail;

    void NetworkSystem::handleConnectRequest(const Address& src, const uint8_t* payload, uint32_t size)
    {
        if (m_role != NetRole::Host)
            return;

        PacketReader r;
        ConnectRequestPayload req{};
        if (!payload || !r.begin(payload, size) || !readConnectRequest(r, req))
            return;

        if (req.sceneMode != m_sceneMode)
        {
            sendReject(src, ConnectRejectReason::Mode);
            return;
        }
        if (req.contentHash != m_contentHash)
        {
            sendReject(src, ConnectRejectReason::Content);
            return;
        }

        // No host state until the source echoes a cookie it could only have read at src.
        if (!cookieValid(src, req.cookie))
        {
            const uint64_t cookie = connectCookie(src, static_cast<uint32_t>(m_now / kNetCookieSlotSec));
            if (cookie != 0)
                sendChallenge(src, cookie);
            return;
        }

        const ClientId id = allocateClientId();
        if (id == ClientId::Invalid)
        {
            sendReject(src, ConnectRejectReason::Full);
            return;
        }

        const uint32_t token = newPeerToken();
        if (token == 0)
        {
            DE_LOG_ERROR(LogCategory::Networking, "NetworkSystem: secure RNG failed; ConnectRequest ignored");
            return;
        }

        auto peer         = std::make_unique<Peer>();
        peer->id          = id;
        peer->addr        = src;
        peer->playerId    = UUID{ req.playerId };
        peer->wantsPawn   = req.wantsPawn != 0;
        peer->lastRecvSec = m_now;
        peer->channel.setToken(token);

        Peer* raw = peer.get();
        m_peers.push_back(std::move(peer));
        sendAccept(*raw);
        DE_LOG_INFO(LogCategory::Networking, "NetworkSystem: client {} pending token echo", static_cast<unsigned>(raw->id));
    }

    uint64_t NetworkSystem::connectCookie(const Address& src, uint32_t slot) const
    {
        uint8_t msg[10];
        for (int i = 0; i < 4; ++i)
            msg[i] = static_cast<uint8_t>(src.ipv4 >> (8 * i));
        msg[4] = static_cast<uint8_t>(src.port);
        msg[5] = static_cast<uint8_t>(src.port >> 8);
        for (int i = 0; i < 4; ++i)
            msg[6 + i] = static_cast<uint8_t>(slot >> (8 * i));

        uint8_t mac[kHmacSha256Bytes];
        if (!hmacSha256(m_cookieKey, sizeof(m_cookieKey), msg, sizeof(msg), mac))
            return 0;
        uint64_t cookie = 0;
        for (int i = 0; i < 8; ++i)
            cookie |= static_cast<uint64_t>(mac[i]) << (8 * i);
        return cookie != 0 ? cookie : 1; // 0 means "no cookie" on the wire
    }

    bool NetworkSystem::cookieValid(const Address& src, uint64_t cookie) const
    {
        if (cookie == 0)
            return false;
        const uint32_t slot = static_cast<uint32_t>(m_now / kNetCookieSlotSec);
        if (connectCookie(src, slot) == cookie)
            return true;
        return slot > 0 && connectCookie(src, slot - 1) == cookie;
    }

    void NetworkSystem::admitPeer(World& world, Peer& peer)
    {
        peer.tokenSeen = true;
        queueJoinSpawns(peer, world);
        notifyPeer(peer, NetPeerEvent::Joined);
        DE_LOG_INFO(LogCategory::Networking, "NetworkSystem: client {} joined", static_cast<unsigned>(peer.id));
    }

    uint32_t NetworkSystem::newPeerToken() const
    {
        for (int attempt = 0; attempt < 4; ++attempt)
        {
            uint32_t token = 0;
            if (!secureRandomU32(token))
                return 0;
            if (token == 0)
                continue;
            bool clash = false;
            for (const auto& p : m_peers)
                clash = clash || (p && p->channel.token() == token);
            if (!clash)
                return token;
        }
        return 0;
    }

    void NetworkSystem::onConnectAccept(Peer& peer, const uint8_t* payload, uint32_t size)
    {
        PacketReader r;
        ConnectAcceptPayload acc{};
        if (!payload || !r.begin(payload, size) || !readConnectAccept(r, acc))
            return;

        if (acc.clientId == 0 || acc.clientId >= static_cast<uint8_t>(kNetMaxClients) || acc.connToken == 0)
            return;

        m_localId      = static_cast<ClientId>(acc.clientId);
        m_sessionToken = acc.connToken;
        m_echoTick     = acc.serverTick;
        peer.channel.setToken(acc.connToken);
        peer.tokenSeen = true;
        m_role         = NetRole::Client;
        DE_LOG_INFO(LogCategory::Networking, "NetworkSystem: became client {}", acc.clientId);
    }

    void NetworkSystem::onConnectReject(const uint8_t* payload, uint32_t size)
    {
        uint8_t reason = 0;
        if (payload && size >= 1)
            reason = payload[0];
        DE_LOG_ERROR(LogCategory::Networking, "NetworkSystem: ConnectReject reason {}", reason);
        closeOwned();
        resetToIdle();
    }

    void NetworkSystem::onConnectChallenge(const uint8_t* payload, uint32_t size)
    {
        PacketReader r;
        uint64_t     cookie = 0;
        if (!payload || !r.begin(payload, size) || !readConnectChallenge(r, cookie) || cookie == 0)
            return;
        m_joinCookie = cookie;
        sendConnectRequest();
    }

    void NetworkSystem::handleJoinPacket(World& world, Peer& peer, const uint8_t* data, uint32_t size)
    {
        const ParsedDatagram parsed = parseDatagram(data, size);
        if (!parsed.headerOk)
        {
            warnDrop("truncated");
            return;
        }
        if (parsed.header.magic != kNetMagic)
        {
            if (m_lastMagicWarnSec < 0.0 || (m_now - m_lastMagicWarnSec) >= 1.f)
            {
                m_lastMagicWarnSec = m_now;
                DE_LOG_WARN(LogCategory::Networking, "NetworkSystem: unknown magic");
            }
            ++m_packetsDropped;
            return;
        }
        if (!parsed.framed)
        {
            warnDrop("bad frame");
            return;
        }
        if (parsed.header.version != kNetProtocolVersion)
        {
            warnDrop("version");
            return;
        }

        peer.lastRecvSec = m_now;
        if (!peer.channel.receive(data, size))
        {
            warnDrop("receive");
            return;
        }

        if (!peer.channel.hasUnreliable())
            return;

        const uint8_t op = peer.channel.unreliableOpcode();
        if (op == static_cast<uint8_t>(NetOpcode::ConnectAccept))
        {
            onConnectAccept(peer, peer.channel.unreliablePayload().data(), static_cast<uint32_t>(peer.channel.unreliablePayload().size()));
            if (m_role == NetRole::Client)
                applyDelivered(world, peer);
        }
        else if (op == static_cast<uint8_t>(NetOpcode::ConnectChallenge))
            onConnectChallenge(peer.channel.unreliablePayload().data(), static_cast<uint32_t>(peer.channel.unreliablePayload().size()));
        else if (op == static_cast<uint8_t>(NetOpcode::ConnectReject))
            onConnectReject(peer.channel.unreliablePayload().data(), static_cast<uint32_t>(peer.channel.unreliablePayload().size()));
    }

    void NetworkSystem::handleConnectedPacket(World& world, Peer& peer, const uint8_t* data, uint32_t size)
    {
        const ParsedDatagram parsed = parseDatagram(data, size);
        if (!parsed.headerOk)
        {
            warnDrop("truncated");
            return;
        }
        if (parsed.header.magic != kNetMagic)
        {
            if (m_lastMagicWarnSec < 0.0 || (m_now - m_lastMagicWarnSec) >= 1.f)
            {
                m_lastMagicWarnSec = m_now;
                DE_LOG_WARN(LogCategory::Networking, "NetworkSystem: unknown magic");
            }
            ++m_packetsDropped;
            return;
        }
        if (!parsed.framed)
        {
            warnDrop("bad frame");
            return;
        }

        // ConnectRequest carries no token, so it never refreshes lastRecvSec. Until the pending
        // peer expires (kNetJoinTimeoutSec after the first request), each retry gets one Accept
        // with the same token: one reply per request, no host-side timer.
        if (parsed.hasUnreliable && parsed.opcode == static_cast<uint8_t>(NetOpcode::ConnectRequest) && m_role == NetRole::Host)
        {
            if (!peer.tokenSeen)
                sendAccept(peer);
            return;
        }

        if (parsed.header.version != kNetProtocolVersion)
        {
            warnDrop("version");
            return;
        }

        const uint32_t token = peer.channel.token();
        if (token == 0 || parsed.header.connToken != token)
        {
            warnDrop("token");
            return;
        }
        if (!peer.tokenSeen)
        {
            if (m_role == NetRole::Host)
                admitPeer(world, peer);
            else
                peer.tokenSeen = true;
        }

        peer.lastRecvSec = m_now;
        if (!peer.channel.receive(data, size))
        {
            warnDrop("receive");
            return;
        }

        if (peer.channel.pendingOverflow())
        {
            DE_LOG_ERROR(LogCategory::Networking, "NetworkSystem: pending overflow, dropping peer {}", static_cast<unsigned>(peer.id));
            dropPeer(peer, true, true, kNetDisconnectUser);
            return;
        }

        applyDelivered(world, peer);
    }

    void NetworkSystem::handleDatagram(World& world, const Address& src, const uint8_t* data, uint32_t size)
    {
        const ParsedDatagram probe = parseDatagram(data, size);
        if (probe.framed && probe.hasUnreliable && probe.opcode == static_cast<uint8_t>(NetOpcode::Beacon))
            return; // listen-only on browse(); never mix with session, never reply

        Peer* peer = findPeerByAddr(src);
        if (peer)
        {
            if (m_role == NetRole::Joining)
                handleJoinPacket(world, *peer, data, size);
            else
                handleConnectedPacket(world, *peer, data, size);
            return;
        }

        const ParsedDatagram parsed = parseDatagram(data, size);
        if (!parsed.headerOk)
        {
            warnDrop("truncated");
            return;
        }
        if (parsed.header.magic != kNetMagic)
        {
            if (m_lastMagicWarnSec < 0.0 || (m_now - m_lastMagicWarnSec) >= 1.f)
            {
                m_lastMagicWarnSec = m_now;
                DE_LOG_WARN(LogCategory::Networking, "NetworkSystem: unknown magic");
            }
            ++m_packetsDropped;
            return;
        }
        if (!parsed.framed || !parsed.hasUnreliable)
        {
            warnDrop("unknown source");
            return;
        }

        if (parsed.opcode != static_cast<uint8_t>(NetOpcode::ConnectRequest))
            return;

        if (m_role != NetRole::Host)
            return;

        if (parsed.header.version != kNetProtocolVersion)
        {
            sendReject(src, ConnectRejectReason::Version);
            return;
        }

        handleConnectRequest(src, parsed.payload, parsed.payloadSize);
    }

    void NetworkSystem::checkPeerTimeouts()
    {
        if (m_role != NetRole::Host && m_role != NetRole::Client)
            return;

        for (int i = static_cast<int>(m_peers.size()) - 1; i >= 0; --i)
        {
            Peer* p = m_peers[static_cast<size_t>(i)].get();
            if (!p)
                continue;
            // A pending peer keeps its token for the client's whole join window: the client
            // commits to the first Accept it reads and stops retrying, so dropping the slot
            // sooner can leave it holding a token the host no longer has.
            const bool  pending = m_role == NetRole::Host && !p->tokenSeen;
            const float limit   = pending ? kNetJoinTimeoutSec : kNetPeerTimeoutSec;
            if ((m_now - p->lastRecvSec) < limit)
                continue;
            if (pending)
            {
                // Never verified: no Left event and no Disconnect burst to a possibly spoofed address.
                dropPeer(*p, false, false, kNetDisconnectTimeout);
                continue;
            }
            DE_LOG_WARN(LogCategory::Networking, "NetworkSystem: peer {} timed out", static_cast<unsigned>(p->id));
            dropPeer(*p, m_role == NetRole::Host, true, kNetDisconnectTimeout);
            if (m_role == NetRole::Idle)
                return;
        }
    }

    void NetworkSystem::checkPendingOverflow()
    {
        for (int i = static_cast<int>(m_peers.size()) - 1; i >= 0; --i)
        {
            Peer* p = m_peers[static_cast<size_t>(i)].get();
            if (!p || !p->channel.pendingOverflow())
                continue;
            DE_LOG_ERROR(LogCategory::Networking, "NetworkSystem: pending overflow, dropping peer {}", static_cast<unsigned>(p->id));
            dropPeer(*p, m_role == NetRole::Host, true, kNetDisconnectUser);
            if (m_role == NetRole::Idle)
                return;
        }
    }

    void NetworkSystem::poll(World& world, float dt)
    {
        bindWorld(world);
        if (dt < 0.f)
            dt = 0.f;
        if (m_browsing)
            pollBrowse(dt);

        if (m_role == NetRole::Idle)
            return;
        ITransport* t = transport();
        if (!t)
            return;

        m_now += dt;

        if (m_role == NetRole::Host)
            assignIdleNetIds(world);

        // Rate-limited and empty datagrams cost a read but not budget, so one flooding source
        // cannot starve real peers of the accepted-datagram budget.
        uint32_t accepted = 0;
        uint32_t reads    = 0;
        while (accepted < kNetRecvBudget && reads < kNetRecvReadCap)
        {
            Address  src{};
            uint8_t  buf[kNetMaxPayload];
            uint32_t n = 0;
            if (!t->recvFrom(src, buf, sizeof(buf), n))
                break;
            ++reads;
            if (!allowPacket(src))
                continue;
            if (n == 0)
            {
                warnDrop("empty");
                continue;
            }
            ++accepted;
            ++m_packetsIn;
            m_bytesIn += n;
            handleDatagram(world, src, buf, n);
            if (m_role == NetRole::Idle)
                break;
        }
        if (accepted == kNetRecvBudget || reads == kNetRecvReadCap)
            DE_LOG_WARN(LogCategory::Networking, "NetworkSystem: recv budget hit ({} accepted, {} reads)", accepted, reads);

        if (m_role == NetRole::Joining)
        {
            m_joinRetryAccum += dt;
            m_joinTimeoutAccum += dt;
            if (m_joinRetryAccum >= kNetConnectRetrySec)
            {
                m_joinRetryAccum = 0.f;
                sendConnectRequest();
            }
            if (m_role == NetRole::Joining && m_joinTimeoutAccum >= kNetJoinTimeoutSec)
                failJoin("timeout");
        }

        checkPeerTimeouts();
        checkPendingOverflow();
    }

    void NetworkSystem::flush(World& world, float dt)
    {
        bindWorld(world);
        if (m_role == NetRole::Idle)
            return;
        if (!transport())
            return;

        if (dt < 0.f)
            dt = 0.f;

        if (m_role == NetRole::Joining)
        {
            for (auto& p : m_peers)
            {
                if (p)
                    flushPeer(*p);
            }
            return;
        }

        if (m_role == NetRole::Host)
            assignIdleNetIds(world);

        // Writeback after onUpdate so local pawn motion is not overwritten this frame.
        if (m_role == NetRole::Client)
        {
            advanceRenderClock(dt);
            writeInterp(world);
        }

        m_netAccum += dt;
        const float interval = 1.f / kNetTickHz;
        uint32_t    steps    = 0;
        while (m_netAccum >= interval && steps < 2)
        {
            m_netAccum -= interval;
            ++steps;
            if (m_role == NetRole::Host)
            {
                ++m_serverTick;
                if (m_hostTickFn)
                    m_hostTickFn(world, m_serverTick, m_hostTickUser);
            }

            if (m_role == NetRole::Host)
            {
                collectPhysicsStates(world);
                collectActorStates(world);
            }

            // Every peer gets the same snapshot for a tick, so it is built once, on the first peer that needs it.
            uint8_t  snapshot[kNetMaxPayload];
            uint32_t snapshotSize  = 0;
            bool     snapshotBuilt = false;
            bool     snapshotOk    = false;

            for (auto& p : m_peers)
            {
                if (!p)
                    continue;
                if (m_role == NetRole::Host && !p->tokenSeen)
                    continue;
                if (m_role == NetRole::Host)
                {
                    if (!snapshotBuilt)
                    {
                        snapshotOk    = buildSnapshot(world, snapshot, sizeof(snapshot), snapshotSize);
                        snapshotBuilt = true;
                    }
                    if (snapshotOk)
                        sendSnapshot(*p, snapshot, snapshotSize);
                    sendPhysicsStates(*p);
                    sendActorStates(*p);
                }
                else if (localPawn().valid())
                    sendPawnState(*p, world);
                else
                    sendHeartbeat(*p, m_echoTick);
                flushPeer(*p);
            }
        }

        for (auto& p : m_peers)
        {
            if (p && (m_role != NetRole::Host || p->tokenSeen))
                flushPeer(*p);
        }

        checkPendingOverflow();

        if (m_beaconing)
            tickBeacon(dt);
    }

} // namespace Dark
