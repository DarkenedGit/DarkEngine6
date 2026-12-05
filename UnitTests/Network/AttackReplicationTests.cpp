#include <gtest/gtest.h>

#include "ECS/Components.h"
#include "ECS/World.h"
#include "Math/Vector3f.h"
#include "Network/FakeTransport.h"
#include "Network/NetworkSystem.h"
#include "Network/Protocol.h"
#include "Network/Replication.h"

#include <cmath>
#include <limits>
#include <unordered_map>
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

    const Address   kHostAddr    = makeAddr(10, 0, 0, 1, 26160);
    const Address   kClientAddrA = makeAddr(10, 0, 0, 2, 0);
    const Address   kClientAddrB = makeAddr(10, 0, 0, 3, 0);
    constexpr float kTick        = 1.f / kNetTickHz;

    struct HostLog
    {
        std::vector<NetAttackRequest> requests;
        std::vector<ClientId>         from;
        std::vector<Entity>           attackers;
        std::vector<Entity>           targets;
        std::vector<uint32_t>         ticks;
    };

    void hostAttack(World&, ClientId from, Entity attacker, Entity target, const NetAttackRequest& request, uint32_t hostTick, void* user)
    {
        auto* log = static_cast<HostLog*>(user);
        log->requests.push_back(request);
        log->from.push_back(from);
        log->attackers.push_back(attacker);
        log->targets.push_back(target);
        log->ticks.push_back(hostTick);
    }

    struct ClientHits
    {
        std::vector<NetHitEvent> hits;
        std::vector<Entity>      targets;
        std::vector<Entity>      sources;
        std::vector<uint8_t>     rejectSeqs;
        std::vector<uint8_t>     rejectVerdicts;
    };

    void clientReject(World&, uint8_t seq, uint8_t verdict, void* user)
    {
        auto* log = static_cast<ClientHits*>(user);
        log->rejectSeqs.push_back(seq);
        log->rejectVerdicts.push_back(verdict);
    }

    void clientHit(World&, Entity target, Entity source, const NetHitEvent& hit, void* user)
    {
        auto* log = static_cast<ClientHits*>(user);
        log->hits.push_back(hit);
        log->targets.push_back(target);
        log->sources.push_back(source);
    }

    struct Peer
    {
        FakeTransport transport;
        NetworkSystem net;
        World         world;
        ClientHits    log;

        Peer(FakeHub& hub, const Address& addr) :
            transport(hub, addr)
        {
            net.setTransport(&transport);
            net.setHitEventCallback(&clientHit, &log);
            net.setAttackRejectCallback(&clientReject, &log);
        }
    };

    struct Session
    {
        FakeHub       hub;
        FakeTransport tHost;
        NetworkSystem host;
        World         hw;
        HostLog       log;
        Peer          a;
        Peer          b;

        Session() :
            tHost(hub, kHostAddr),
            a(hub, kClientAddrA),
            b(hub, kClientAddrB)
        {
            host.setTransport(&tHost);
            host.setAttackRequestCallback(&hostAttack, &log);
        }

        void pump(float dt, int count)
        {
            for (int i = 0; i < count; ++i)
            {
                host.poll(hw, dt);
                a.net.poll(a.world, dt);
                b.net.poll(b.world, dt);
                host.flush(hw, dt);
                a.net.flush(a.world, dt);
                b.net.flush(b.world, dt);
            }
        }

        void pumpHostOnly(float dt, int count)
        {
            for (int i = 0; i < count; ++i)
            {
                host.poll(hw, dt);
                host.flush(hw, dt);
            }
        }

        bool start(bool joinB)
        {
            if (!host.host(9999) || !a.net.join(kHostAddr))
                return false;
            pump(0.f, 8);
            if (joinB)
            {
                if (!b.net.join(kHostAddr))
                    return false;
                pump(0.f, 8);
            }
            return a.net.role() == NetRole::Client && host.peerCount() == (joinB ? 2u : 1u);
        }

        Entity make(NetPrefab prefab, ClientId owner = ClientId::Host)
        {
            Entity             e = hw.createEntity();
            TransformComponent xf;
            xf.position = Math::Vector3f(1.f, 0.f, 2.f);
            hw.emplace<TransformComponent>(e, xf);
            EXPECT_TRUE(host.registerEntity(hw, e, prefab, owner, 0xFFFFFFFFu, prefab == NetPrefab::Cube ? 1 : 0));
            return e;
        }

        // A joined client with its own pawn and a host actor, both replicated.
        bool ready(Entity& actor, Entity& pawnA)
        {
            if (!start(true))
                return false;
            actor = make(NetPrefab::Cube);
            pawnA = make(NetPrefab::PlayerPawn, a.net.localClientId());
            pump(kTick, 6);
            return a.net.localPawn().valid() && a.net.entityFor(host.netIdFor(actor)).valid();
        }
    };

    NetAttackRequest swing(float amount)
    {
        NetAttackRequest r;
        r.kind      = NetAttackKind::Melee;
        r.part      = 2;
        r.flags     = NetAttackFlags::Charged;
        r.aimOrigin = Math::Vector3f(0.f, 1.5f, 0.f);
        r.aimDir    = Math::Vector3f(0.f, 0.f, 1.f);
        r.hitPoint  = Math::Vector3f(1.f, 1.f, 2.f);
        r.amount    = amount;
        return r;
    }

    NetHitEvent sampleHitEvent()
    {
        NetHitEvent h;
        h.kind     = NetAttackKind::Ranged;
        h.part     = 1;
        h.result   = NetHitResult::Damaged | NetHitResult::Staggered;
        h.amount   = 24.f;
        h.health   = 76.f;
        h.hitPoint = Math::Vector3f(1.f, 1.5f, 2.f);
        h.hitDir   = Math::Vector3f(0.f, 0.f, 1.f);
        return h;
    }
} // namespace

TEST(AttackProtocol, AttackRequestRoundTrips)
{
    AttackRequestPayload in;
    in.kind        = static_cast<uint8_t>(NetAttackKind::Takedown);
    in.part        = 4;
    in.flags       = NetAttackFlags::Charged;
    in.targetNetId = 77;
    in.tick        = 123456;
    in.ox = 1.f;
    in.oy = 2.f;
    in.oz = 3.f;
    in.ax = 0.f;
    in.ay = -1.f;
    in.az = 0.f;
    in.hx = 4.f;
    in.hy = 5.f;
    in.hz = 6.f;
    in.amount = 33.f;
    uint8_t      buf[kAttackRequestBytes];
    PacketWriter w;
    ASSERT_TRUE(w.begin(buf, sizeof(buf)));
    ASSERT_TRUE(writeAttackRequest(w, in));
    EXPECT_EQ(w.size(), kAttackRequestBytes);
    PacketReader         r;
    AttackRequestPayload out;
    ASSERT_TRUE(r.begin(buf, w.size()));
    ASSERT_TRUE(readAttackRequest(r, out));
    EXPECT_EQ(out.kind, in.kind);
    EXPECT_EQ(out.part, 4u);
    EXPECT_EQ(out.flags, NetAttackFlags::Charged);
    EXPECT_EQ(out.targetNetId, 77u);
    EXPECT_EQ(out.tick, 123456u);
    EXPECT_FLOAT_EQ(out.oz, 3.f);
    EXPECT_FLOAT_EQ(out.ay, -1.f);
    EXPECT_FLOAT_EQ(out.hx, 4.f);
    EXPECT_FLOAT_EQ(out.amount, 33.f);
    PacketReader short_;
    ASSERT_TRUE(short_.begin(buf, kAttackRequestBytes - 1));
    EXPECT_FALSE(readAttackRequest(short_, out));
}

TEST(AttackProtocol, HitEventRoundTrips)
{
    HitEventPayload in;
    in.targetNetId = 9;
    in.sourceNetId = 3;
    in.kind        = static_cast<uint8_t>(NetAttackKind::Parry);
    in.part        = 5;
    in.result      = NetHitResult::Parried | NetHitResult::Staggered;
    in.amount      = 0.f;
    in.health      = 80.f;
    in.hx = 1.f;
    in.hy = 2.f;
    in.hz = 3.f;
    in.dx = 0.f;
    in.dy = 0.f;
    in.dz = -1.f;
    uint8_t      buf[kHitEventBytes];
    PacketWriter w;
    ASSERT_TRUE(w.begin(buf, sizeof(buf)));
    ASSERT_TRUE(writeHitEvent(w, in));
    EXPECT_EQ(w.size(), kHitEventBytes);
    PacketReader    r;
    HitEventPayload out;
    ASSERT_TRUE(r.begin(buf, w.size()));
    ASSERT_TRUE(readHitEvent(r, out));
    EXPECT_EQ(out.targetNetId, 9u);
    EXPECT_EQ(out.sourceNetId, 3u);
    EXPECT_EQ(out.kind, in.kind);
    EXPECT_EQ(out.result, in.result);
    EXPECT_FLOAT_EQ(out.health, 80.f);
    EXPECT_FLOAT_EQ(out.dz, -1.f);
    PacketReader short_;
    ASSERT_TRUE(short_.begin(buf, kHitEventBytes - 1));
    EXPECT_FALSE(readHitEvent(short_, out));
}

TEST(AttackProtocol, OpcodesFifteenAndSixteenAndVersionFive)
{
    EXPECT_EQ(static_cast<uint8_t>(NetOpcode::AttackRequest), 15u);
    EXPECT_EQ(static_cast<uint8_t>(NetOpcode::HitEvent), 16u);
    EXPECT_GE(kNetProtocolVersion, 5u);
}

TEST(AttackRequest, ReachesTheHostWithSenderPawnAndViewTick)
{
    Session s;
    Entity  actor, pawnA;
    ASSERT_TRUE(s.ready(actor, pawnA));
    const Entity replica = s.a.net.entityFor(s.host.netIdFor(actor));
    ASSERT_TRUE(s.a.net.sendAttackRequest(s.a.world, replica, swing(16.f)));
    s.pump(kTick, 4);
    ASSERT_EQ(s.log.requests.size(), 1u);
    EXPECT_EQ(s.log.from[0], s.a.net.localClientId());
    EXPECT_EQ(s.log.attackers[0], pawnA);
    EXPECT_EQ(s.log.targets[0], actor);
    const NetAttackRequest& got = s.log.requests[0];
    EXPECT_EQ(got.kind, NetAttackKind::Melee);
    EXPECT_EQ(got.part, 2u);
    EXPECT_EQ(got.flags, NetAttackFlags::Charged);
    EXPECT_FLOAT_EQ(got.amount, 16.f);
    EXPECT_FLOAT_EQ(got.hitPoint.z, 2.f);
    EXPECT_GT(got.tick, 0u);
    EXPECT_LE(got.tick, s.log.ticks[0]);
    EXPECT_LE(s.log.ticks[0] - got.tick, kNetMaxAttackAgeTicks);
    EXPECT_EQ(s.host.attackRequestsDropped(), 0u);
}

TEST(AttackRequest, ClientRefusesBadValuesPawnTargetsAndHostRole)
{
    Session s;
    Entity  actor, pawnA;
    ASSERT_TRUE(s.ready(actor, pawnA));
    const Entity replica = s.a.net.entityFor(s.host.netIdFor(actor));
    EXPECT_FALSE(s.a.net.sendAttackRequest(s.a.world, replica, swing(std::numeric_limits<float>::quiet_NaN())));
    EXPECT_FALSE(s.a.net.sendAttackRequest(s.a.world, replica, swing(-1.f)));
    EXPECT_FALSE(s.a.net.sendAttackRequest(s.a.world, replica, swing(kNetMaxAttackDamage * 2.f)));
    NetAttackRequest badAim = swing(10.f);
    badAim.aimDir           = Math::Vector3f(0.f, 0.f, 0.f);
    EXPECT_FALSE(s.a.net.sendAttackRequest(s.a.world, replica, badAim));
    NetAttackRequest noKind = swing(10.f);
    noKind.kind             = NetAttackKind::None;
    EXPECT_FALSE(s.a.net.sendAttackRequest(s.a.world, replica, noKind));
    // Another player's pawn is not a host actor.
    EXPECT_FALSE(s.a.net.sendAttackRequest(s.a.world, s.a.net.localPawn(), swing(10.f)));
    EXPECT_FALSE(s.host.sendAttackRequest(s.hw, actor, swing(10.f)));
    s.pump(kTick, 4);
    EXPECT_TRUE(s.log.requests.empty());
}

TEST(AttackRequest, HostDropsAStaleView)
{
    Session s;
    Entity  actor, pawnA;
    ASSERT_TRUE(s.ready(actor, pawnA));
    const Entity replica = s.a.net.entityFor(s.host.netIdFor(actor));
    // The host runs on while the client sees nothing new: its view falls outside the window.
    s.pumpHostOnly(kTick, static_cast<int>(kNetMaxAttackAgeTicks) + 6);
    ASSERT_TRUE(s.a.net.sendAttackRequest(s.a.world, replica, swing(16.f)));
    s.pump(kTick, 4);
    EXPECT_TRUE(s.log.requests.empty());
    EXPECT_EQ(s.host.attackRequestsDropped(), 1u);
}

TEST(AttackRequest, HostDropsAttacksOnPlayerPawns)
{
    Session s;
    ASSERT_TRUE(s.start(true));
    s.make(NetPrefab::PlayerPawn, s.a.net.localClientId());
    const Entity pawnB = s.make(NetPrefab::PlayerPawn, s.b.net.localClientId());
    s.pump(kTick, 6);
    // The client-side check is bypassed by giving the replica a non-pawn prefab locally.
    const Entity bOnA = s.a.net.entityFor(s.host.netIdFor(pawnB));
    ASSERT_TRUE(bOnA.valid());
    s.a.world.get<NetworkedComponent>(bOnA)->prefab = NetPrefab::Cube;
    ASSERT_TRUE(s.a.net.sendAttackRequest(s.a.world, bOnA, swing(16.f)));
    s.pump(kTick, 4);
    EXPECT_TRUE(s.log.requests.empty());
    EXPECT_EQ(s.host.attackRequestsDropped(), 1u);
}

TEST(HitEvent, ReachesEveryClientWithTargetAndSource)
{
    Session s;
    Entity  actor, pawnA;
    ASSERT_TRUE(s.ready(actor, pawnA));
    ASSERT_TRUE(s.host.broadcastHitEvent(s.hw, actor, pawnA, sampleHitEvent()));
    s.pump(kTick, 4);
    ASSERT_EQ(s.a.log.hits.size(), 1u);
    ASSERT_EQ(s.b.log.hits.size(), 1u);
    EXPECT_EQ(s.a.log.targets[0], s.a.net.entityFor(s.host.netIdFor(actor)));
    EXPECT_EQ(s.a.log.sources[0], s.a.net.localPawn());
    EXPECT_EQ(s.b.log.targets[0], s.b.net.entityFor(s.host.netIdFor(actor)));
    EXPECT_EQ(s.b.log.hits[0].result, NetHitResult::Damaged | NetHitResult::Staggered);
    EXPECT_FLOAT_EQ(s.b.log.hits[0].health, 76.f);
    EXPECT_EQ(s.b.log.hits[0].kind, NetAttackKind::Ranged);
}

TEST(HitEvent, HostRefusesBadValuesAndClientsCannotSendIt)
{
    Session s;
    Entity  actor, pawnA;
    ASSERT_TRUE(s.ready(actor, pawnA));
    NetHitEvent nan = sampleHitEvent();
    nan.amount      = std::numeric_limits<float>::infinity();
    EXPECT_FALSE(s.host.broadcastHitEvent(s.hw, actor, pawnA, nan));
    NetHitEvent noKind = sampleHitEvent();
    noKind.kind        = NetAttackKind::None;
    EXPECT_FALSE(s.host.broadcastHitEvent(s.hw, actor, pawnA, noKind));
    const Entity replica = s.a.net.entityFor(s.host.netIdFor(actor));
    EXPECT_FALSE(s.a.net.broadcastHitEvent(s.a.world, replica, Entity{}, sampleHitEvent()));
    s.pump(kTick, 4);
    EXPECT_TRUE(s.a.log.hits.empty());
    EXPECT_TRUE(s.b.log.hits.empty());
}

TEST(AttackProtocol, RequestNumbersRoundTripAndAttackRejectIsOpcodeSeventeen)
{
    EXPECT_EQ(static_cast<uint8_t>(NetOpcode::AttackReject), 17u);
    EXPECT_EQ(kNetProtocolVersion, 6u);

    AttackRequestPayload req;
    req.kind = static_cast<uint8_t>(NetAttackKind::Melee);
    req.seq  = 201;
    req.az   = 1.f;
    uint8_t      buf[kAttackRequestBytes];
    PacketWriter w;
    ASSERT_TRUE(w.begin(buf, sizeof(buf)));
    ASSERT_TRUE(writeAttackRequest(w, req));
    EXPECT_EQ(w.size(), kAttackRequestBytes);
    PacketReader         r;
    AttackRequestPayload reqOut;
    ASSERT_TRUE(r.begin(buf, w.size()));
    ASSERT_TRUE(readAttackRequest(r, reqOut));
    EXPECT_EQ(reqOut.seq, 201u);

    HitEventPayload hit;
    hit.kind = static_cast<uint8_t>(NetAttackKind::Melee);
    hit.seq  = 77;
    uint8_t      hbuf[kHitEventBytes];
    PacketWriter hw;
    ASSERT_TRUE(hw.begin(hbuf, sizeof(hbuf)));
    ASSERT_TRUE(writeHitEvent(hw, hit));
    EXPECT_EQ(hw.size(), kHitEventBytes);
    PacketReader    hr;
    HitEventPayload hitOut;
    ASSERT_TRUE(hr.begin(hbuf, hw.size()));
    ASSERT_TRUE(readHitEvent(hr, hitOut));
    EXPECT_EQ(hitOut.seq, 77u);

    AttackRejectPayload rej;
    rej.seq     = 9;
    rej.verdict = 4;
    uint8_t      rbuf[kAttackRejectBytes];
    PacketWriter rw;
    ASSERT_TRUE(rw.begin(rbuf, sizeof(rbuf)));
    ASSERT_TRUE(writeAttackReject(rw, rej));
    EXPECT_EQ(rw.size(), kAttackRejectBytes);
    PacketReader        rr;
    AttackRejectPayload rejOut;
    ASSERT_TRUE(rr.begin(rbuf, rw.size()));
    ASSERT_TRUE(readAttackReject(rr, rejOut));
    EXPECT_EQ(rejOut.seq, 9u);
    EXPECT_EQ(rejOut.verdict, 4u);
}

TEST(AttackRequest, SequenceNumberReachesTheHostAndComesBackInTheHitEvent)
{
    Session s;
    Entity  actor, pawnA;
    ASSERT_TRUE(s.ready(actor, pawnA));
    const Entity     replica = s.a.net.entityFor(s.host.netIdFor(actor));
    NetAttackRequest req     = swing(16.f);
    req.seq                  = 42;
    ASSERT_TRUE(s.a.net.sendAttackRequest(s.a.world, replica, req));
    s.pump(kTick, 4);
    ASSERT_EQ(s.log.requests.size(), 1u);
    EXPECT_EQ(s.log.requests[0].seq, 42u);
    NetHitEvent hit = sampleHitEvent();
    hit.seq         = 42;
    ASSERT_TRUE(s.host.broadcastHitEvent(s.hw, actor, pawnA, hit));
    s.pump(kTick, 4);
    ASSERT_EQ(s.a.log.hits.size(), 1u);
    EXPECT_EQ(s.a.log.hits[0].seq, 42u);
}

TEST(AttackReject, ReachesOnlyTheRequestingClient)
{
    Session s;
    Entity  actor, pawnA;
    ASSERT_TRUE(s.ready(actor, pawnA));
    EXPECT_FALSE(s.host.sendAttackReject(s.a.net.localClientId(), 0, 3)); // unnumbered requests get no answer
    ASSERT_TRUE(s.host.sendAttackReject(s.a.net.localClientId(), 7, 3));
    EXPECT_FALSE(s.a.net.sendAttackReject(s.a.net.localClientId(), 7, 3));
    s.pump(kTick, 4);
    ASSERT_EQ(s.a.log.rejectSeqs.size(), 1u);
    EXPECT_EQ(s.a.log.rejectSeqs[0], 7u);
    EXPECT_EQ(s.a.log.rejectVerdicts[0], 3u);
    EXPECT_TRUE(s.b.log.rejectSeqs.empty());
}

TEST(AttackReject, NetworkDropOfANumberedRequestIsAnswered)
{
    Session s;
    Entity  actor, pawnA;
    ASSERT_TRUE(s.ready(actor, pawnA));
    const Entity replica = s.a.net.entityFor(s.host.netIdFor(actor));
    s.pumpHostOnly(kTick, static_cast<int>(kNetMaxAttackAgeTicks) + 6);
    NetAttackRequest req = swing(16.f);
    req.seq              = 5;
    ASSERT_TRUE(s.a.net.sendAttackRequest(s.a.world, replica, req));
    s.pump(kTick, 6);
    EXPECT_TRUE(s.log.requests.empty());
    ASSERT_EQ(s.a.log.rejectSeqs.size(), 1u);
    EXPECT_EQ(s.a.log.rejectSeqs[0], 5u);
    EXPECT_EQ(s.a.log.rejectVerdicts[0], kAttackRejectDropped);
}
