#include <gtest/gtest.h>

#include "ECS/World.h"
#include "Network/FakeTransport.h"
#include "Network/NetworkSystem.h"
#include "Network/Packet.h"
#include "Network/Protocol.h"
#include "Network/Reliability.h"

#include <cstdint>
#include <cstring>
#include <memory>
#include <vector>

using namespace Dark;

namespace
{
    Address makeAddr(uint8_t a, uint8_t b, uint8_t c, uint8_t d, uint16_t port)
    {
        Address addr;
        addr.ipv4 = (uint32_t(a) << 24) | (uint32_t(b) << 16) | (uint32_t(c) << 8) | uint32_t(d);
        addr.port = port;
        return addr;
    }

    const Address kHostAddr   = makeAddr(10, 0, 0, 1, 26160);
    const Address kClientAddr = makeAddr(10, 0, 0, 2, 0);

    void pump(NetworkSystem& a, NetworkSystem& b, World& w, float dt = 0.f, int n = 8)
    {
        for (int i = 0; i < n; ++i)
        {
            a.poll(w, dt);
            b.poll(w, dt);
            a.flush(w, dt);
            b.flush(w, dt);
        }
    }

    bool handshake(NetworkSystem& host, NetworkSystem& client, World& w)
    {
        if (!host.host(9999))
            return false;
        if (!client.join(kHostAddr))
            return false;
        pump(host, client, w);
        return host.role() == NetRole::Host && client.role() == NetRole::Client && host.peerCount() == 1u;
    }

    uint16_t nextSeq(uint16_t& seq)
    {
        ++seq;
        if (seq == 0)
            seq = 1;
        return seq;
    }

    bool writeConnectRequestDatagram(uint8_t* buf, uint32_t cap, uint32_t& outSize, uint8_t version, uint8_t sceneMode, uint16_t& seq, uint64_t cookie = 0)
    {
        PacketWriter w;
        if (!w.begin(buf, cap))
            return false;
        DatagramHeader h{};
        h.magic         = kNetMagic;
        h.version       = version;
        h.headerFlags   = 0;
        h.headerSize    = kNetHeaderSize;
        h.seq           = nextSeq(seq);
        h.connToken     = 0;
        h.reliableCount = 0;
        if (!writeDatagramHeader(w, h))
            return false;
        ConnectRequestPayload p{};
        p.sceneMode = sceneMode;
        p.wantsPawn = 1;
        p.cookie    = cookie;
        if (!w.writeU8(static_cast<uint8_t>(NetOpcode::ConnectRequest)) || !writeConnectRequest(w, p))
            return false;
        outSize = w.size();
        return true;
    }

    bool writeTokenDatagram(uint8_t* buf, uint32_t cap, uint32_t& outSize, uint32_t token, uint16_t& seq, int opcode = -1, uint8_t arg = 0)
    {
        PacketWriter w;
        if (!w.begin(buf, cap))
            return false;
        DatagramHeader h{};
        h.magic      = kNetMagic;
        h.version    = kNetProtocolVersion;
        h.headerSize = kNetHeaderSize;
        h.seq        = nextSeq(seq);
        h.connToken  = token;
        if (!writeDatagramHeader(w, h))
            return false;
        if (opcode >= 0 && (!w.writeU8(static_cast<uint8_t>(opcode)) || !w.writeU8(arg)))
            return false;
        outSize = w.size();
        return true;
    }

    struct Replies
    {
        uint32_t             total      = 0; // datagrams that were not beacons
        uint32_t             accepts    = 0;
        uint32_t             challenges = 0;
        uint32_t             largest    = 0; // bytes, largest non-beacon datagram
        ConnectAcceptPayload lastAccept{};
        uint64_t             lastCookie = 0;
    };

    Replies drainReplies(FakeTransport& t)
    {
        Replies  out;
        Address  src{};
        uint8_t  in[kNetMaxPayload]{};
        uint32_t got = 0;
        while (t.recvFrom(src, in, sizeof(in), got))
        {
            PacketReader   r;
            DatagramHeader h{};
            uint8_t        op = 0;
            const bool     simple = r.begin(in, got) && readDatagramHeader(r, h) && h.reliableCount == 0 && r.readU8(op);
            if (simple && op == static_cast<uint8_t>(NetOpcode::Beacon))
                continue;
            ++out.total;
            out.largest = got > out.largest ? got : out.largest;
            if (!simple)
                continue;
            if (op == static_cast<uint8_t>(NetOpcode::ConnectAccept) && readConnectAccept(r, out.lastAccept))
                ++out.accepts;
            else if (op == static_cast<uint8_t>(NetOpcode::ConnectChallenge) && readConnectChallenge(r, out.lastCookie))
                ++out.challenges;
        }
        return out;
    }

    // Reads every queued datagram; returns how many were not beacons, and the last ConnectAccept seen.
    uint32_t drainAccepts(FakeTransport& t, ConnectAcceptPayload& lastAccept, uint32_t& acceptCount)
    {
        uint32_t total = 0;
        acceptCount    = 0;
        Address  src{};
        uint8_t  in[kNetMaxPayload]{};
        uint32_t got = 0;
        while (t.recvFrom(src, in, sizeof(in), got))
        {
            PacketReader   r;
            DatagramHeader h{};
            uint8_t        op = 0;
            const bool     simple = r.begin(in, got) && readDatagramHeader(r, h) && h.reliableCount == 0 && r.readU8(op);
            if (simple && op == static_cast<uint8_t>(NetOpcode::Beacon))
                continue; // LAN broadcast, not addressed to this source
            ++total;
            if (!simple)
                continue;
            if (op != static_cast<uint8_t>(NetOpcode::ConnectAccept))
                continue;
            ConnectAcceptPayload acc{};
            if (readConnectAccept(r, acc))
            {
                lastAccept = acc;
                ++acceptCount;
            }
        }
        return total;
    }

    bool sendRawConnect(FakeTransport& t, uint16_t& seq, uint64_t cookie = 0)
    {
        uint8_t  buf[kNetMaxPayload]{};
        uint32_t n = 0;
        return writeConnectRequestDatagram(buf, sizeof(buf), n, kNetProtocolVersion, 0, seq, cookie) && t.sendTo(kHostAddr, buf, n);
    }

    // Cookieless request, read the ConnectChallenge, then send the request that echoes it.
    // Leaves the host's ConnectAccept queued on t after the next host.poll().
    bool sendCookiedConnect(FakeTransport& t, NetworkSystem& host, World& w, uint16_t& seq)
    {
        if (!sendRawConnect(t, seq))
            return false;
        host.poll(w, 0.f);
        const Replies r = drainReplies(t);
        return r.challenges == 1 && r.lastCookie != 0 && sendRawConnect(t, seq, r.lastCookie);
    }

    struct PeerLog
    {
        std::vector<NetPeerEvent> events;
        std::vector<ClientId>     ids;
        std::vector<bool>         wantsPawn;
    };

    void peerCb(const NetPeerInfo& info, NetPeerEvent event, void* user)
    {
        auto* log = static_cast<PeerLog*>(user);
        log->events.push_back(event);
        log->ids.push_back(info.id);
        log->wantsPawn.push_back(info.wantsPawn);
    }
} // namespace

TEST(Protocol, ConnectAndSpawnRoundTripNewFields)
{
    ConnectRequestPayload connect{};
    connect.wantsPawn   = 1;
    connect.sceneMode   = 0;
    connect.contentHash = 0x1122334455667788ull;
    uint8_t cbuf[kConnectRequestBytes];
    PacketWriter cw;
    ASSERT_TRUE(cw.begin(cbuf, sizeof(cbuf)));
    ASSERT_TRUE(writeConnectRequest(cw, connect));
    EXPECT_EQ(cw.size(), kConnectRequestBytes);
    PacketReader cr;
    ASSERT_TRUE(cr.begin(cbuf, cw.size()));
    ConnectRequestPayload connectOut{};
    ASSERT_TRUE(readConnectRequest(cr, connectOut));
    EXPECT_EQ(connectOut.contentHash, connect.contentHash);

    SpawnPayload spawn{};
    spawn.netId          = 7;
    spawn.prefab         = 1;
    spawn.archetypeIndex = 42;
    spawn.px             = 1.5f;
    uint8_t sbuf[kSpawnBytes];
    PacketWriter sw;
    ASSERT_TRUE(sw.begin(sbuf, sizeof(sbuf)));
    ASSERT_TRUE(writeSpawn(sw, spawn));
    EXPECT_EQ(sw.size(), kSpawnBytes);
    PacketReader sr;
    ASSERT_TRUE(sr.begin(sbuf, sw.size()));
    SpawnPayload spawnOut{};
    ASSERT_TRUE(readSpawn(sr, spawnOut));
    EXPECT_EQ(spawnOut.netId, 7u);
    EXPECT_EQ(spawnOut.archetypeIndex, 42);
    EXPECT_FLOAT_EQ(spawnOut.px, 1.5f);
}

TEST(Session, ContentHashMismatchRejects)
{
    FakeHub       hub;
    FakeTransport tHost(hub, kHostAddr);
    FakeTransport tClient(hub, kClientAddr);
    NetworkSystem host;
    NetworkSystem client;
    host.setTransport(&tHost);
    client.setTransport(&tClient);
    host.setContentHash(1);
    client.setContentHash(2);

    World w;
    EXPECT_FALSE(handshake(host, client, w));
    EXPECT_EQ(host.peerCount(), 0u);
    EXPECT_EQ(client.role(), NetRole::Idle);
}

TEST(Session, MatchingContentHashConnects)
{
    FakeHub       hub;
    FakeTransport tHost(hub, kHostAddr);
    FakeTransport tClient(hub, kClientAddr);
    NetworkSystem host;
    NetworkSystem client;
    host.setTransport(&tHost);
    client.setTransport(&tClient);
    host.setContentHash(9);
    client.setContentHash(9);

    World w;
    EXPECT_TRUE(handshake(host, client, w));
}

TEST(Session, HandshakeWithoutRealBind)
{
    FakeHub       hub;
    FakeTransport tHost(hub, kHostAddr);
    FakeTransport tClient(hub, kClientAddr);
    NetworkSystem host;
    NetworkSystem client;
    host.setTransport(&tHost);
    client.setTransport(&tClient);

    World w;
    ASSERT_TRUE(handshake(host, client, w));
    EXPECT_EQ(host.boundAddress(), kHostAddr);
    EXPECT_EQ(client.boundAddress(), kClientAddr);
    EXPECT_EQ(host.localClientId(), ClientId::Host);
    EXPECT_NE(client.localClientId(), ClientId::Host);
    EXPECT_NE(client.localClientId(), ClientId::Invalid);
    EXPECT_TRUE(host.isValid());
    EXPECT_TRUE(client.isValid());
    EXPECT_TRUE(host.isConnected(client.localClientId()));
}

TEST(Session, HostJoinWhileNotIdleReturnsFalse)
{
    FakeHub       hub;
    FakeTransport tHost(hub, kHostAddr);
    FakeTransport tClient(hub, kClientAddr);
    NetworkSystem host;
    NetworkSystem client;
    host.setTransport(&tHost);
    client.setTransport(&tClient);

    ASSERT_TRUE(host.host());
    EXPECT_EQ(host.role(), NetRole::Host);
    EXPECT_FALSE(host.host());
    EXPECT_FALSE(host.join(kClientAddr));
    EXPECT_EQ(host.role(), NetRole::Host);

    ASSERT_TRUE(client.join(kHostAddr));
    EXPECT_EQ(client.role(), NetRole::Joining);
    EXPECT_FALSE(client.join(kHostAddr));
    EXPECT_FALSE(client.host());
    EXPECT_EQ(client.role(), NetRole::Joining);
}

TEST(Session, JoinTimeoutWithSyntheticDt)
{
    FakeHub       hub;
    FakeTransport tClient(hub, kClientAddr);
    NetworkSystem client;
    client.setTransport(&tClient);

    World w;
    ASSERT_TRUE(client.join(kHostAddr));
    EXPECT_EQ(client.role(), NetRole::Joining);

    client.poll(w, 4.9f);
    EXPECT_EQ(client.role(), NetRole::Joining);

    client.poll(w, 0.2f);
    EXPECT_EQ(client.role(), NetRole::Idle);
    EXPECT_EQ(client.localClientId(), ClientId::Invalid);
}

TEST(Session, JoinedLeftCallbackOrder)
{
    FakeHub       hub;
    FakeTransport tHost(hub, kHostAddr);
    FakeTransport tClient(hub, kClientAddr);
    NetworkSystem host;
    NetworkSystem client;
    host.setTransport(&tHost);
    client.setTransport(&tClient);
    client.setWantsPawn(true);

    PeerLog log;
    host.setPeerCallback(peerCb, &log);

    World w;
    ASSERT_TRUE(handshake(host, client, w));
    ASSERT_EQ(log.events.size(), 1u);
    EXPECT_EQ(log.events[0], NetPeerEvent::Joined);
    EXPECT_EQ(log.ids[0], client.localClientId());
    EXPECT_TRUE(log.wantsPawn[0]);

    client.disconnect();
    EXPECT_EQ(client.role(), NetRole::Idle);
    host.poll(w, 0.f);
    ASSERT_EQ(log.events.size(), 2u);
    EXPECT_EQ(log.events[1], NetPeerEvent::Left);
    EXPECT_EQ(log.ids[1], log.ids[0]);
    EXPECT_EQ(host.peerCount(), 0u);
    EXPECT_EQ(host.role(), NetRole::Host);
}

TEST(Session, ModeMismatchReject)
{
    FakeHub       hub;
    FakeTransport tHost(hub, kHostAddr);
    FakeTransport tClient(hub, kClientAddr);
    NetworkSystem host;
    NetworkSystem client;
    host.setTransport(&tHost);
    client.setTransport(&tClient);
    host.setSceneMode(0);
    client.setSceneMode(1);

    World w;
    ASSERT_TRUE(host.host());
    ASSERT_TRUE(client.join(kHostAddr));
    pump(host, client, w);
    EXPECT_EQ(client.role(), NetRole::Idle);
    EXPECT_EQ(host.role(), NetRole::Host);
    EXPECT_EQ(host.peerCount(), 0u);
}

TEST(Session, VersionMismatchReject)
{
    FakeHub       hub;
    FakeTransport tHost(hub, kHostAddr);
    FakeTransport tAttacker(hub, makeAddr(10, 0, 0, 3, 1));
    NetworkSystem host;
    host.setTransport(&tHost);

    World w;
    ASSERT_TRUE(host.host());

    uint8_t  buf[kNetMaxPayload]{};
    uint32_t n   = 0;
    uint16_t seq = 0;
    ASSERT_TRUE(writeConnectRequestDatagram(buf, sizeof(buf), n, /*version*/ 99, /*sceneMode*/ 0, seq));
    ASSERT_TRUE(tAttacker.sendTo(kHostAddr, buf, n));

    host.poll(w, 0.f);
    EXPECT_EQ(host.peerCount(), 0u);

    Address  src{};
    uint8_t  in[kNetMaxPayload]{};
    uint32_t got = 0;
    ASSERT_TRUE(tAttacker.recvFrom(src, in, sizeof(in), got));
    EXPECT_EQ(src, kHostAddr);

    PacketReader r;
    DatagramHeader h{};
    ASSERT_TRUE(r.begin(in, got));
    ASSERT_TRUE(readDatagramHeader(r, h));
    EXPECT_EQ(h.magic, kNetMagic);
    EXPECT_EQ(h.version, kNetProtocolVersion);
    uint8_t op = 0;
    ASSERT_TRUE(r.readU8(op));
    EXPECT_EQ(op, static_cast<uint8_t>(NetOpcode::ConnectReject));
    uint8_t reason = 0;
    ASSERT_TRUE(r.readU8(reason));
    EXPECT_EQ(reason, static_cast<uint8_t>(ConnectRejectReason::Version));
}

TEST(Session, HostRejectsWhenFull)
{
    FakeHub hub;
    FakeTransport tHost(hub, kHostAddr);
    NetworkSystem host;
    host.setTransport(&tHost);

    World w;
    ASSERT_TRUE(host.host());

    std::vector<std::unique_ptr<FakeTransport>> transports;
    std::vector<std::unique_ptr<NetworkSystem>> clients;
    transports.reserve(kNetMaxClients);
    clients.reserve(kNetMaxClients);

    const uint32_t remoteCap = kNetMaxClients - 1;
    for (uint32_t i = 0; i < remoteCap; ++i)
    {
        const Address addr = makeAddr(10, 0, 0, static_cast<uint8_t>(2 + i), 0);
        transports.push_back(std::make_unique<FakeTransport>(hub, addr));
        clients.push_back(std::make_unique<NetworkSystem>());
        clients.back()->setTransport(transports.back().get());
        ASSERT_TRUE(clients.back()->join(kHostAddr));
        pump(host, *clients.back(), w, 0.f, 6);
        ASSERT_EQ(clients.back()->role(), NetRole::Client) << "remote " << i;
        ASSERT_EQ(host.peerCount(), i + 1);
    }

    EXPECT_EQ(host.peerCount(), remoteCap);

    const Address extraAddr = makeAddr(10, 0, 0, static_cast<uint8_t>(2 + remoteCap), 0);
    FakeTransport tExtra(hub, extraAddr);
    NetworkSystem extra;
    extra.setTransport(&tExtra);
    ASSERT_TRUE(extra.join(kHostAddr));
    pump(host, extra, w, 0.f, 6);
    EXPECT_EQ(extra.role(), NetRole::Idle);
    EXPECT_EQ(host.peerCount(), remoteCap);
    EXPECT_EQ(host.role(), NetRole::Host);
}

TEST(Session, HostDrainsStaleInboxBeforeSession)
{
    FakeHub       hub;
    FakeTransport tHost(hub, kHostAddr);
    FakeTransport tClient(hub, kClientAddr);
    NetworkSystem host;
    NetworkSystem client;
    host.setTransport(&tHost);
    client.setTransport(&tClient);

    World w;
    ASSERT_TRUE(client.join(kHostAddr));
    EXPECT_EQ(client.role(), NetRole::Joining);
    ASSERT_TRUE(host.host());
    host.poll(w, 0.f);
    EXPECT_EQ(host.peerCount(), 0u);
    EXPECT_EQ(host.role(), NetRole::Host);
    EXPECT_EQ(client.role(), NetRole::Joining);
}

TEST(Session, JoinDrainsStaleAcceptFromPriorSession)
{
    FakeHub       hub;
    FakeTransport tHost(hub, kHostAddr);
    FakeTransport tClient(hub, kClientAddr);
    NetworkSystem host;
    NetworkSystem client;
    host.setTransport(&tHost);
    client.setTransport(&tClient);

    World w;
    ASSERT_TRUE(handshake(host, client, w));
    client.disconnect();
    host.disconnect();
    EXPECT_EQ(client.role(), NetRole::Idle);

    uint8_t  buf[kNetMaxPayload]{};
    uint32_t n   = 0;
    uint16_t seq = 0;
    PacketWriter wPkt;
    ASSERT_TRUE(wPkt.begin(buf, sizeof(buf)));
    DatagramHeader h{};
    h.magic         = kNetMagic;
    h.version       = kNetProtocolVersion;
    h.headerSize    = kNetHeaderSize;
    h.seq           = nextSeq(seq);
    h.connToken     = 0xDEADBEEFu;
    ASSERT_TRUE(writeDatagramHeader(wPkt, h));
    ASSERT_TRUE(wPkt.writeU8(static_cast<uint8_t>(NetOpcode::ConnectAccept)));
    ConnectAcceptPayload acc{};
    acc.clientId   = 1;
    acc.connToken  = 0xDEADBEEFu;
    acc.netTickHz  = 20;
    acc.maxClients = 8;
    acc.serverTick = 0;
    ASSERT_TRUE(writeConnectAccept(wPkt, acc));
    n = wPkt.size();
    ASSERT_TRUE(tHost.sendTo(kClientAddr, buf, n));

    ASSERT_TRUE(client.join(kHostAddr));
    EXPECT_EQ(client.role(), NetRole::Joining);
    client.poll(w, 0.f);
    EXPECT_EQ(client.role(), NetRole::Joining);
    EXPECT_EQ(client.localClientId(), ClientId::Invalid);
}

TEST(Session, ShutdownIdempotentAndDoesNotDeleteInjected)
{
    FakeHub       hub;
    FakeTransport tHost(hub, kHostAddr);
    NetworkSystem host;
    host.setTransport(&tHost);
    ASSERT_TRUE(host.host());
    host.shutdown();
    EXPECT_EQ(host.role(), NetRole::Idle);
    host.shutdown();
    EXPECT_EQ(host.role(), NetRole::Idle);
    EXPECT_TRUE(host.isValid());
    ASSERT_TRUE(host.host());
    EXPECT_EQ(host.role(), NetRole::Host);
}

TEST(SessionSecurity, UnverifiedConnectRequestGetsOnlyAccept)
{
    PeerLog       log; // outlives host: ~NetworkSystem fires Left callbacks
    FakeHub       hub;
    FakeTransport tHost(hub, kHostAddr);
    FakeTransport tSpoof(hub, makeAddr(10, 0, 0, 9, 4000));
    NetworkSystem host;
    host.setTransport(&tHost);
    host.setPeerCallback(peerCb, &log);

    World  w;
    Entity e = w.createEntity();
    ASSERT_TRUE(host.host());
    ASSERT_TRUE(host.registerEntity(w, e, NetPrefab::Cube));

    uint16_t seq = 0;
    ASSERT_TRUE(sendCookiedConnect(tSpoof, host, w, seq));
    for (int i = 0; i < 10; ++i)
    {
        host.poll(w, 0.1f);
        host.flush(w, 0.1f);
    }

    ConnectAcceptPayload acc{};
    uint32_t             accepts = 0;
    const uint32_t       total   = drainAccepts(tSpoof, acc, accepts);
    EXPECT_EQ(accepts, 1u);
    EXPECT_EQ(total, 1u) << "no spawns, snapshots or accept retries before the token echo";
    EXPECT_TRUE(log.events.empty());
    EXPECT_EQ(host.peerCount(), 0u);
    EXPECT_FALSE(host.isConnected(static_cast<ClientId>(acc.clientId)));
}

TEST(SessionSecurity, TokenEchoAdmitsPeer)
{
    PeerLog       log; // outlives host: ~NetworkSystem fires Left callbacks
    FakeHub       hub;
    FakeTransport tHost(hub, kHostAddr);
    FakeTransport tRaw(hub, makeAddr(10, 0, 0, 9, 4000));
    NetworkSystem host;
    host.setTransport(&tHost);
    host.setPeerCallback(peerCb, &log);

    World w;
    ASSERT_TRUE(host.host());
    uint16_t seq = 0;
    ASSERT_TRUE(sendCookiedConnect(tRaw, host, w, seq));
    host.poll(w, 0.f);
    ConnectAcceptPayload acc{};
    uint32_t             accepts = 0;
    drainAccepts(tRaw, acc, accepts);
    ASSERT_EQ(accepts, 1u);

    uint8_t  buf[kNetMaxPayload]{};
    uint32_t n = 0;
    ASSERT_TRUE(writeTokenDatagram(buf, sizeof(buf), n, acc.connToken ^ 1u, seq));
    ASSERT_TRUE(tRaw.sendTo(kHostAddr, buf, n));
    host.poll(w, 0.f);
    EXPECT_TRUE(log.events.empty()) << "wrong token must not admit";

    ASSERT_TRUE(writeTokenDatagram(buf, sizeof(buf), n, acc.connToken, seq));
    ASSERT_TRUE(tRaw.sendTo(kHostAddr, buf, n));
    host.poll(w, 0.f);
    ASSERT_EQ(log.events.size(), 1u);
    EXPECT_EQ(log.events[0], NetPeerEvent::Joined);
    EXPECT_EQ(host.peerCount(), 1u);
}

TEST(SessionSecurity, RepeatedConnectRequestsDoNotKeepPendingPeerAlive)
{
    PeerLog       log; // outlives host: ~NetworkSystem fires Left callbacks
    FakeHub       hub;
    FakeTransport tHost(hub, kHostAddr);
    NetworkSystem host;
    host.setTransport(&tHost);
    host.setPeerCallback(peerCb, &log);

    World w;
    ASSERT_TRUE(host.host());

    // kNetMaxClients - 1 sources re-send a ConnectRequest every 0.5 s until just before
    // kNetJoinTimeoutSec, then stop. Without a token echo they must expire kNetJoinTimeoutSec
    // after the first request, not after the last.
    std::vector<std::unique_ptr<FakeTransport>> spoofs;
    std::vector<uint16_t>                       seqs(kNetMaxClients - 1, 0);
    for (uint32_t i = 0; i < kNetMaxClients - 1; ++i)
        spoofs.push_back(std::make_unique<FakeTransport>(hub, makeAddr(10, 0, 1, static_cast<uint8_t>(i + 1), 5000)));
    // Each source reads its cookie once (it can receive), then never echoes the token.
    std::vector<uint64_t> cookies(kNetMaxClients - 1, 0);
    for (uint32_t i = 0; i < spoofs.size(); ++i)
    {
        ASSERT_TRUE(sendRawConnect(*spoofs[i], seqs[i]));
        host.poll(w, 0.f);
        cookies[i] = drainReplies(*spoofs[i]).lastCookie;
        ASSERT_NE(cookies[i], 0u);
    }
    const int steps = static_cast<int>(kNetJoinTimeoutSec / 0.5f) - 1;
    for (int step = 0; step < steps; ++step)
    {
        for (uint32_t i = 0; i < spoofs.size(); ++i)
            ASSERT_TRUE(sendRawConnect(*spoofs[i], seqs[i], cookies[i]));
        host.poll(w, 0.5f);
        host.flush(w, 0.f);
    }
    spoofs.clear();
    // First cookie request arrived at 0.5 s; step just past 0.5 s + kNetJoinTimeoutSec.
    host.poll(w, 0.5f + kNetJoinTimeoutSec - 0.5f * static_cast<float>(steps) + 0.1f);

    FakeTransport tClient(hub, kClientAddr);
    NetworkSystem client;
    client.setTransport(&tClient);
    ASSERT_TRUE(client.join(kHostAddr));
    pump(host, client, w);
    EXPECT_EQ(client.role(), NetRole::Client);
    EXPECT_EQ(host.peerCount(), 1u);
    ASSERT_EQ(log.events.size(), 1u);
}

TEST(SessionSecurity, AcceptHeldPastPeerTimeoutStillJoins)
{
    PeerLog       log; // outlives host: ~NetworkSystem fires Left callbacks
    FakeHub       hub;
    FakeTransport tHost(hub, kHostAddr);
    FakeTransport tClient(hub, kClientAddr);
    NetworkSystem host;
    NetworkSystem client;
    host.setTransport(&tHost);
    client.setTransport(&tClient);
    host.setPeerCallback(peerCb, &log);

    World w;
    ASSERT_TRUE(host.host());
    ASSERT_TRUE(client.join(kHostAddr));
    // Let the ConnectChallenge through; the client answers it with a cookie ConnectRequest.
    host.poll(w, 0.f);
    host.flush(w, 0.f);
    client.poll(w, 0.f);

    // Every host datagram is withheld until just past kNetPeerTimeoutSec; the client keeps retrying.
    std::vector<std::vector<uint8_t>> held;
    const int steps = static_cast<int>((kNetPeerTimeoutSec + 0.3f) / 0.1f);
    for (int i = 0; i < steps; ++i)
    {
        client.poll(w, 0.1f);
        client.flush(w, 0.1f);
        host.poll(w, 0.1f);
        host.flush(w, 0.1f);
        Address  src{};
        uint8_t  in[kNetMaxPayload]{};
        uint32_t got = 0;
        while (tClient.recvFrom(src, in, sizeof(in), got))
            held.emplace_back(in, in + got);
    }
    ASSERT_GE(held.size(), 2u);
    ASSERT_EQ(client.role(), NetRole::Joining);

    // The oldest Accept lands first, then the newest.
    hub.send(kHostAddr, kClientAddr, held.front().data(), static_cast<uint32_t>(held.front().size()));
    hub.send(kHostAddr, kClientAddr, held.back().data(), static_cast<uint32_t>(held.back().size()));
    pump(host, client, w, 0.1f, 30);

    EXPECT_EQ(client.role(), NetRole::Client);
    EXPECT_EQ(host.peerCount(), 1u);
    EXPECT_TRUE(host.isConnected(client.localClientId()));
    ASSERT_FALSE(log.events.empty());
    EXPECT_EQ(log.events.front(), NetPeerEvent::Joined);
}

TEST(SessionSecurity, PeersGetDistinctTokens)
{
    PeerLog       log; // outlives host: ~NetworkSystem fires Left callbacks
    FakeHub       hub;
    FakeTransport tHost(hub, kHostAddr);
    FakeTransport tA(hub, makeAddr(10, 0, 0, 7, 4000));
    FakeTransport tB(hub, makeAddr(10, 0, 0, 8, 4000));
    NetworkSystem host;
    host.setTransport(&tHost);

    World w;
    ASSERT_TRUE(host.host());
    uint16_t seqA = 0;
    uint16_t seqB = 0;
    ASSERT_TRUE(sendCookiedConnect(tA, host, w, seqA));
    ASSERT_TRUE(sendCookiedConnect(tB, host, w, seqB));
    host.poll(w, 0.f);

    ConnectAcceptPayload a{};
    ConnectAcceptPayload b{};
    uint32_t             na = 0;
    uint32_t             nb = 0;
    drainAccepts(tA, a, na);
    drainAccepts(tB, b, nb);
    ASSERT_EQ(na, 1u);
    ASSERT_EQ(nb, 1u);
    EXPECT_NE(a.connToken, 0u);
    EXPECT_NE(b.connToken, 0u);
    EXPECT_NE(a.connToken, b.connToken);
}

TEST(SessionSecurity, SpoofedDisconnectWithAnotherPeersTokenIsDropped)
{
    PeerLog       log; // outlives host: ~NetworkSystem fires Left callbacks
    FakeHub       hub;
    FakeTransport tHost(hub, kHostAddr);
    FakeTransport tVictim(hub, kClientAddr);
    FakeTransport tAttacker(hub, makeAddr(10, 0, 0, 9, 4000));
    NetworkSystem host;
    NetworkSystem victim;
    host.setTransport(&tHost);
    victim.setTransport(&tVictim);
    host.setPeerCallback(peerCb, &log);

    World w;
    ASSERT_TRUE(handshake(host, victim, w));

    // The attacker completes its own join, so it knows a valid token.
    uint16_t seq = 0;
    ASSERT_TRUE(sendCookiedConnect(tAttacker, host, w, seq));
    host.poll(w, 0.f);
    ConnectAcceptPayload acc{};
    uint32_t             accepts = 0;
    drainAccepts(tAttacker, acc, accepts);
    ASSERT_EQ(accepts, 1u);
    uint8_t  buf[kNetMaxPayload]{};
    uint32_t n = 0;
    ASSERT_TRUE(writeTokenDatagram(buf, sizeof(buf), n, acc.connToken, seq));
    ASSERT_TRUE(tAttacker.sendTo(kHostAddr, buf, n));
    host.poll(w, 0.f);
    ASSERT_EQ(host.peerCount(), 2u);

    // Disconnect forged from the victim's address with the attacker's token.
    uint16_t forgedSeq = 1000;
    for (int i = 0; i < 3; ++i)
    {
        ASSERT_TRUE(writeTokenDatagram(buf, sizeof(buf), n, acc.connToken, forgedSeq, static_cast<int>(NetOpcode::Disconnect), kNetDisconnectUser));
        hub.send(kClientAddr, kHostAddr, buf, n);
    }
    host.poll(w, 0.f);
    EXPECT_EQ(host.peerCount(), 2u);
    EXPECT_TRUE(host.isConnected(victim.localClientId()));
}

TEST(SessionSecurity, RateTableFreesIdleSlots)
{
    PeerLog       log; // outlives host: ~NetworkSystem fires Left callbacks
    FakeHub       hub;
    FakeTransport tHost(hub, kHostAddr);
    NetworkSystem host;
    host.setTransport(&tHost);

    World w;
    ASSERT_TRUE(host.host());
    {
        std::vector<std::unique_ptr<FakeTransport>> junk;
        for (uint32_t i = 0; i < 80; ++i)
        {
            junk.push_back(std::make_unique<FakeTransport>(hub, makeAddr(10, 0, 2, static_cast<uint8_t>(i + 1), 6000)));
            const uint8_t b = 0;
            ASSERT_TRUE(junk.back()->sendTo(kHostAddr, &b, 1));
        }
        for (int i = 0; i < 4; ++i)
            host.poll(w, 0.f);
    }
    host.poll(w, kNetRateSlotIdleSec + 0.1f);

    FakeTransport tClient(hub, kClientAddr);
    NetworkSystem client;
    client.setTransport(&tClient);
    ASSERT_TRUE(client.join(kHostAddr));
    pump(host, client, w);
    EXPECT_EQ(client.role(), NetRole::Client);
    EXPECT_EQ(host.peerCount(), 1u);
}

TEST(SessionSecurity, RateLimitedDatagramsDoNotSpendRecvBudget)
{
    PeerLog       log; // outlives host: ~NetworkSystem fires Left callbacks
    FakeHub       hub;
    FakeTransport tHost(hub, kHostAddr);
    FakeTransport tFlood(hub, makeAddr(10, 0, 3, 1, 7000));
    FakeTransport tRaw(hub, makeAddr(10, 0, 3, 2, 7000));
    NetworkSystem host;
    host.setTransport(&tHost);

    World w;
    ASSERT_TRUE(host.host());
    const uint8_t junk = 0;
    for (uint32_t i = 0; i < kNetMaxPktPerSec; ++i)
        ASSERT_TRUE(tFlood.sendTo(kHostAddr, &junk, 1));
    for (int i = 0; i < 16; ++i)
        host.poll(w, 0.f);

    // The flooder is now over its per-second limit; everything else it sends is rate-dropped.
    for (uint32_t i = 0; i < 2 * kNetRecvBudget; ++i)
        ASSERT_TRUE(tFlood.sendTo(kHostAddr, &junk, 1));
    uint16_t seq = 0;
    ASSERT_TRUE(sendRawConnect(tRaw, seq));
    host.poll(w, 0.f);

    EXPECT_EQ(drainReplies(tRaw).challenges, 1u) << "a real ConnectRequest behind rate-dropped junk is handled the same poll";
}

TEST(Protocol, ConnectRequestCarriesCookieAndChallengeIsSmaller)
{
    EXPECT_EQ(kNetProtocolVersion, 3);
    static_assert(kConnectChallengeBytes < kConnectRequestBytes, "a challenge must never be larger than the request");

    ConnectRequestPayload req{};
    req.cookie = 0x0102030405060708ull;
    uint8_t      buf[kConnectRequestBytes];
    PacketWriter w;
    ASSERT_TRUE(w.begin(buf, sizeof(buf)));
    ASSERT_TRUE(writeConnectRequest(w, req));
    EXPECT_EQ(w.size(), kConnectRequestBytes);
    PacketReader          r;
    ConnectRequestPayload out{};
    ASSERT_TRUE(r.begin(buf, w.size()));
    ASSERT_TRUE(readConnectRequest(r, out));
    EXPECT_EQ(out.cookie, req.cookie);
}

TEST(SessionCookie, CookielessRequestGetsSmallChallengeAndNoState)
{
    PeerLog       log; // outlives host: ~NetworkSystem fires Left callbacks
    FakeHub       hub;
    FakeTransport tHost(hub, kHostAddr);
    FakeTransport tSpoof(hub, makeAddr(10, 0, 0, 9, 4000));
    NetworkSystem host;
    host.setTransport(&tHost);
    host.setPeerCallback(peerCb, &log);

    World  w;
    Entity e = w.createEntity();
    ASSERT_TRUE(host.host());
    ASSERT_TRUE(host.registerEntity(w, e, NetPrefab::Cube));

    uint8_t  buf[kNetMaxPayload]{};
    uint32_t requestSize = 0;
    uint16_t seq         = 0;
    ASSERT_TRUE(writeConnectRequestDatagram(buf, sizeof(buf), requestSize, kNetProtocolVersion, 0, seq));
    ASSERT_TRUE(tSpoof.sendTo(kHostAddr, buf, requestSize));
    for (int i = 0; i < 10; ++i)
    {
        host.poll(w, 0.1f);
        host.flush(w, 0.1f);
    }

    const Replies r = drainReplies(tSpoof);
    EXPECT_EQ(r.total, 1u);
    EXPECT_EQ(r.challenges, 1u);
    EXPECT_EQ(r.accepts, 0u) << "no client id or token before the cookie echo";
    EXPECT_LT(r.largest, requestSize) << "reply to an unverified source must be smaller than its request";
    EXPECT_TRUE(log.events.empty());
    EXPECT_EQ(host.peerCount(), 0u);
}

TEST(SessionCookie, SpoofedRequestsCannotFillTheLobby)
{
    PeerLog       log; // outlives host: ~NetworkSystem fires Left callbacks
    FakeHub       hub;
    FakeTransport tHost(hub, kHostAddr);
    NetworkSystem host;
    host.setTransport(&tHost);
    host.setPeerCallback(peerCb, &log);

    World w;
    ASSERT_TRUE(host.host());

    // One more spoofed source than there are remote slots; they never read their replies.
    std::vector<std::unique_ptr<FakeTransport>> spoofs;
    std::vector<uint16_t>                       seqs(kNetMaxClients, 0);
    for (uint32_t i = 0; i < kNetMaxClients; ++i)
        spoofs.push_back(std::make_unique<FakeTransport>(hub, makeAddr(10, 0, 1, static_cast<uint8_t>(i + 1), 5000)));
    auto spoofAll = [&]
    {
        for (uint32_t i = 0; i < spoofs.size(); ++i)
            sendRawConnect(*spoofs[i], seqs[i]);
    };
    spoofAll();
    host.poll(w, 0.f);

    FakeTransport tClient(hub, kClientAddr);
    NetworkSystem client;
    client.setTransport(&tClient);
    ASSERT_TRUE(client.join(kHostAddr));
    for (int i = 0; i < 8; ++i)
    {
        spoofAll();
        pump(host, client, w, 0.f, 1);
    }
    EXPECT_EQ(client.role(), NetRole::Client);
    EXPECT_EQ(host.peerCount(), 1u);
    ASSERT_EQ(log.events.size(), 1u);
}

TEST(SessionCookie, CookieIsBoundToTheSourceAddress)
{
    FakeHub       hub;
    FakeTransport tHost(hub, kHostAddr);
    FakeTransport tA(hub, makeAddr(10, 0, 0, 7, 4000));
    FakeTransport tB(hub, makeAddr(10, 0, 0, 7, 4001));
    NetworkSystem host;
    host.setTransport(&tHost);

    World w;
    ASSERT_TRUE(host.host());
    uint16_t seq = 0;
    ASSERT_TRUE(sendRawConnect(tA, seq));
    host.poll(w, 0.f);
    const uint64_t cookieA = drainReplies(tA).lastCookie;
    ASSERT_NE(cookieA, 0u);

    ASSERT_TRUE(sendRawConnect(tB, seq, cookieA));
    host.poll(w, 0.f);
    const Replies r = drainReplies(tB);
    EXPECT_EQ(r.accepts, 0u);
    EXPECT_EQ(r.challenges, 1u);
    EXPECT_NE(r.lastCookie, cookieA);
    EXPECT_EQ(host.peerCount(), 0u);
}

TEST(SessionCookie, ForgedCookieIsChallenged)
{
    FakeHub       hub;
    FakeTransport tHost(hub, kHostAddr);
    FakeTransport tRaw(hub, makeAddr(10, 0, 0, 9, 4000));
    NetworkSystem host;
    host.setTransport(&tHost);

    World w;
    ASSERT_TRUE(host.host());
    uint16_t seq = 0;
    ASSERT_TRUE(sendRawConnect(tRaw, seq, 0x0123456789ABCDEFull));
    host.poll(w, 0.f);
    const Replies r = drainReplies(tRaw);
    EXPECT_EQ(r.accepts, 0u);
    EXPECT_EQ(r.challenges, 1u);
}

TEST(SessionCookie, CookieLastsOneMoreSlotThenExpires)
{
    FakeHub       hub;
    FakeTransport tHost(hub, kHostAddr);
    FakeTransport tFresh(hub, makeAddr(10, 0, 0, 7, 4000));
    FakeTransport tStale(hub, makeAddr(10, 0, 0, 8, 4000));
    NetworkSystem host;
    host.setTransport(&tHost);

    World w;
    ASSERT_TRUE(host.host());
    uint16_t seq = 0;
    ASSERT_TRUE(sendRawConnect(tFresh, seq));
    ASSERT_TRUE(sendRawConnect(tStale, seq));
    host.poll(w, 0.f);
    const uint64_t fresh = drainReplies(tFresh).lastCookie;
    const uint64_t stale = drainReplies(tStale).lastCookie;
    ASSERT_NE(fresh, 0u);
    ASSERT_NE(stale, 0u);

    host.poll(w, kNetCookieSlotSec + 0.1f);
    ASSERT_TRUE(sendRawConnect(tFresh, seq, fresh));
    host.poll(w, 0.f);
    EXPECT_EQ(drainReplies(tFresh).accepts, 1u) << "previous slot's cookie is still valid";

    host.poll(w, kNetCookieSlotSec);
    ASSERT_TRUE(sendRawConnect(tStale, seq, stale));
    host.poll(w, 0.f);
    const Replies r = drainReplies(tStale);
    EXPECT_EQ(r.accepts, 0u) << "a cookie two slots old is expired";
    EXPECT_EQ(r.challenges, 1u);
}

TEST(SessionCookie, NewHostSessionUsesNewKey)
{
    FakeHub       hub;
    FakeTransport tHost(hub, kHostAddr);
    FakeTransport tRaw(hub, makeAddr(10, 0, 0, 9, 4000));
    NetworkSystem host;
    host.setTransport(&tHost);

    World w;
    ASSERT_TRUE(host.host());
    uint16_t seq = 0;
    ASSERT_TRUE(sendRawConnect(tRaw, seq));
    host.poll(w, 0.f);
    const uint64_t first = drainReplies(tRaw).lastCookie;
    ASSERT_NE(first, 0u);

    host.disconnect();
    ASSERT_TRUE(host.host());
    ASSERT_TRUE(sendRawConnect(tRaw, seq, first));
    host.poll(w, 0.f);
    const Replies r = drainReplies(tRaw);
    EXPECT_EQ(r.accepts, 0u);
    EXPECT_EQ(r.challenges, 1u);
    EXPECT_NE(r.lastCookie, first);
}

TEST(SessionCookie, Version2RequestIsRejected)
{
    FakeHub       hub;
    FakeTransport tHost(hub, kHostAddr);
    FakeTransport tOld(hub, makeAddr(10, 0, 0, 9, 4000));
    NetworkSystem host;
    host.setTransport(&tHost);

    World w;
    ASSERT_TRUE(host.host());
    uint8_t  buf[kNetMaxPayload]{};
    uint32_t n   = 0;
    uint16_t seq = 0;
    ASSERT_TRUE(writeConnectRequestDatagram(buf, sizeof(buf), n, 2, 0, seq));
    ASSERT_TRUE(tOld.sendTo(kHostAddr, buf, n));
    host.poll(w, 0.f);
    EXPECT_EQ(host.peerCount(), 0u);

    Address  src{};
    uint8_t  in[kNetMaxPayload]{};
    uint32_t got = 0;
    ASSERT_TRUE(tOld.recvFrom(src, in, sizeof(in), got));
    PacketReader   r;
    DatagramHeader h{};
    uint8_t        op     = 0;
    uint8_t        reason = 0;
    ASSERT_TRUE(r.begin(in, got));
    ASSERT_TRUE(readDatagramHeader(r, h));
    ASSERT_TRUE(r.readU8(op));
    ASSERT_TRUE(r.readU8(reason));
    EXPECT_EQ(op, static_cast<uint8_t>(NetOpcode::ConnectReject));
    EXPECT_EQ(reason, static_cast<uint8_t>(ConnectRejectReason::Version));
}

TEST(Session, SessionClockRestartsWithEachSession)
{
    FakeHub       hub;
    FakeTransport tHost(hub, kHostAddr);
    NetworkSystem host;
    host.setTransport(&tHost);
    World w;

    EXPECT_EQ(host.sessionSeconds(), 0.0);
    ASSERT_TRUE(host.host(9999));
    for (int i = 0; i < 5; ++i)
        host.poll(w, 1000.f);
    EXPECT_NEAR(host.sessionSeconds(), 5000.0, 1e-6);

    host.shutdown();
    EXPECT_EQ(host.sessionSeconds(), 0.0);

    ASSERT_TRUE(host.host(9999));
    EXPECT_EQ(host.sessionSeconds(), 0.0);
    host.poll(w, 0.25f);
    EXPECT_NEAR(host.sessionSeconds(), 0.25, 1e-9);
}
