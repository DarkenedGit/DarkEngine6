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

    struct HostActors
    {
        std::unordered_map<EntityID, NetActorSample> actors;
    };

    bool hostRead(World&, Entity e, NetActorSample& out, void* user)
    {
        auto*      host = static_cast<HostActors*>(user);
        const auto it   = host->actors.find(e.id());
        if (it == host->actors.end())
            return false;
        out = it->second;
        return true;
    }

    struct ClientLog
    {
        std::vector<NetActorState> states;
        std::vector<NetId>         ids;
        std::vector<NetPawnDamage> hits;
        std::vector<Entity>        hitPawns;
    };

    void clientApply(World&, Entity, NetId id, const NetActorState& state, void* user)
    {
        auto* log = static_cast<ClientLog*>(user);
        log->states.push_back(state);
        log->ids.push_back(id);
    }

    void clientDamage(World&, Entity pawn, const NetPawnDamage& damage, void* user)
    {
        auto* log = static_cast<ClientLog*>(user);
        log->hits.push_back(damage);
        log->hitPawns.push_back(pawn);
    }

    struct Peer
    {
        FakeTransport transport;
        NetworkSystem net;
        World         world;
        ClientLog     log;

        Peer(FakeHub& hub, const Address& addr) :
            transport(hub, addr)
        {
            net.setTransport(&transport);
            net.setActorCallbacks(nullptr, &clientApply, &log);
            net.setPawnDamageCallback(&clientDamage, &log);
        }
    };

    struct Session
    {
        FakeHub       hub;
        FakeTransport tHost;
        NetworkSystem host;
        World         hw;
        HostActors    actors;
        Peer          a;
        Peer          b;

        Session() :
            tHost(hub, kHostAddr),
            a(hub, kClientAddrA),
            b(hub, kClientAddrB)
        {
            host.setTransport(&tHost);
            host.setActorCallbacks(&hostRead, nullptr, &actors);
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

        Entity makeActor(float health, float maxHealth)
        {
            Entity             e = hw.createEntity();
            TransformComponent xf;
            xf.position = Math::Vector3f(1.f, 0.f, 2.f);
            hw.emplace<TransformComponent>(e, xf);
            EXPECT_TRUE(host.registerEntity(hw, e, NetPrefab::Cube, ClientId::Host, 0xFFFFFFFFu, 1));
            NetActorSample s;
            s.health         = health;
            s.maxHealth      = maxHealth;
            s.planarVelocity = Math::Vector3f(3.f, 0.f, -1.f);
            s.windup         = 0.25f;
            actors.actors[e.id()] = s;
            return e;
        }

        Entity makePawn(ClientId owner)
        {
            Entity             e = hw.createEntity();
            TransformComponent xf;
            hw.emplace<TransformComponent>(e, xf);
            EXPECT_TRUE(host.registerEntity(hw, e, NetPrefab::PlayerPawn, owner));
            return e;
        }
    };

    NetPawnDamage sampleHit(float amount)
    {
        NetPawnDamage d;
        d.type           = 2;
        d.part           = 3;
        d.flags          = 0x21u;
        d.amount         = amount;
        d.poiseDamage    = 4.f;
        d.hitPoint       = Math::Vector3f(1.f, 2.f, 3.f);
        d.hitDir         = Math::Vector3f(0.f, 0.f, 1.f);
        d.statusDuration = 0.5f;
        return d;
    }
} // namespace

TEST(ActorProtocol, ActorStateEntryRoundTrips)
{
    ActorStateEntry in;
    in.netId     = 77;
    in.flags     = kActorFlagDead | kActorFlagStaggered;
    in.health    = 12.5f;
    in.maxHealth = 48.f;
    in.vx        = -2.f;
    in.vz        = 3.5f;
    in.windup    = 0.1f;
    uint8_t      buf[kActorStateHeaderBytes + kActorStateEntryBytes];
    PacketWriter w;
    ASSERT_TRUE(w.begin(buf, sizeof(buf)));
    ASSERT_TRUE(writeActorStateHeader(w, 1234u, 1));
    ASSERT_TRUE(writeActorStateEntry(w, in));
    EXPECT_EQ(w.size(), kActorStateHeaderBytes + kActorStateEntryBytes);

    PacketReader    r;
    uint32_t        tick  = 0;
    uint8_t         count = 0;
    ActorStateEntry out;
    ASSERT_TRUE(r.begin(buf, w.size()));
    ASSERT_TRUE(readActorStateHeader(r, tick, count));
    ASSERT_TRUE(readActorStateEntry(r, out));
    EXPECT_EQ(tick, 1234u);
    EXPECT_EQ(count, 1u);
    EXPECT_EQ(out.netId, 77u);
    EXPECT_EQ(out.flags, in.flags);
    EXPECT_FLOAT_EQ(out.health, 12.5f);
    EXPECT_FLOAT_EQ(out.maxHealth, 48.f);
    EXPECT_FLOAT_EQ(out.vx, -2.f);
    EXPECT_FLOAT_EQ(out.vz, 3.5f);
    EXPECT_FLOAT_EQ(out.windup, 0.1f);
    static_assert(kActorStateHeaderBytes + kNetActorsPerPacket * kActorStateEntryBytes + kNetHeaderSize <= kNetMaxPayload, "a full ActorState datagram must fit");
}

TEST(ActorProtocol, PawnDamageRoundTrips)
{
    PawnDamagePayload in;
    in.targetNetId      = 5;
    in.sourceNetId      = 9;
    in.type             = 3;
    in.part             = 2;
    in.statusId         = 7;
    in.teamSource       = 1;
    in.flags            = 0xA5u;
    in.skipHitReaction  = 1;
    in.amount           = 11.f;
    in.poiseDamage      = 6.f;
    in.armorPen         = 0.25f;
    in.hx               = 1.f;
    in.hy               = 2.f;
    in.hz               = 3.f;
    in.dx               = 0.6f;
    in.dy               = 0.f;
    in.dz               = 0.8f;
    in.statusMagnitude  = 2.f;
    in.statusDuration   = 1.5f;
    in.knockbackMetres  = 0.75f;
    in.knockbackSeconds = 0.2f;
    uint8_t      buf[kPawnDamageBytes];
    PacketWriter w;
    ASSERT_TRUE(w.begin(buf, sizeof(buf)));
    ASSERT_TRUE(writePawnDamage(w, in));
    EXPECT_EQ(w.size(), kPawnDamageBytes);

    PacketReader      r;
    PawnDamagePayload out;
    ASSERT_TRUE(r.begin(buf, w.size()));
    ASSERT_TRUE(readPawnDamage(r, out));
    EXPECT_EQ(out.targetNetId, 5u);
    EXPECT_EQ(out.sourceNetId, 9u);
    EXPECT_EQ(out.type, 3u);
    EXPECT_EQ(out.part, 2u);
    EXPECT_EQ(out.statusId, 7u);
    EXPECT_EQ(out.teamSource, 1u);
    EXPECT_EQ(out.flags, 0xA5u);
    EXPECT_EQ(out.skipHitReaction, 1u);
    EXPECT_FLOAT_EQ(out.amount, 11.f);
    EXPECT_FLOAT_EQ(out.poiseDamage, 6.f);
    EXPECT_FLOAT_EQ(out.armorPen, 0.25f);
    EXPECT_FLOAT_EQ(out.hz, 3.f);
    EXPECT_FLOAT_EQ(out.dz, 0.8f);
    EXPECT_FLOAT_EQ(out.statusDuration, 1.5f);
    EXPECT_FLOAT_EQ(out.knockbackSeconds, 0.2f);

    PacketReader short_;
    ASSERT_TRUE(short_.begin(buf, kPawnDamageBytes - 1));
    EXPECT_FALSE(readPawnDamage(short_, out));
}

TEST(ActorProtocol, NewOpcodesTakeTheReservedRangeAndBumpTheVersion)
{
    EXPECT_EQ(static_cast<uint8_t>(NetOpcode::ActorState), 13u);
    EXPECT_EQ(static_cast<uint8_t>(NetOpcode::PawnDamage), 14u);
    EXPECT_EQ(kNetProtocolVersion, 4u);
}

TEST(ActorReplication, HostStreamsHealthMotionAndAnimationInputs)
{
    Session s;
    ASSERT_TRUE(s.start(false));
    const Entity actor = s.makeActor(30.f, 48.f);
    s.pump(kTick, 4);
    ASSERT_FALSE(s.a.log.states.empty());
    const NetActorState& last = s.a.log.states.back();
    EXPECT_EQ(s.a.log.ids.back(), s.host.netIdFor(actor));
    EXPECT_FLOAT_EQ(last.sample.health, 30.f);
    EXPECT_FLOAT_EQ(last.sample.maxHealth, 48.f);
    EXPECT_FLOAT_EQ(last.sample.planarVelocity.x, 3.f);
    EXPECT_FLOAT_EQ(last.sample.planarVelocity.z, -1.f);
    EXPECT_FLOAT_EQ(last.sample.windup, 0.25f);
    EXPECT_FALSE(last.sample.dead);
}

TEST(ActorReplication, NonActorsSendNothing)
{
    Session s;
    ASSERT_TRUE(s.start(false));
    Entity             prop = s.hw.createEntity();
    TransformComponent xf;
    s.hw.emplace<TransformComponent>(prop, xf);
    ASSERT_TRUE(s.host.registerEntity(s.hw, prop, NetPrefab::Cube));
    s.pump(kTick, 4);
    EXPECT_TRUE(s.a.log.states.empty());
}

TEST(ActorReplication, DeathReachesTheClient)
{
    Session s;
    ASSERT_TRUE(s.start(false));
    const Entity actor = s.makeActor(30.f, 48.f);
    s.pump(kTick, 3);
    NetActorSample& hostSample = s.actors.actors[actor.id()];
    hostSample.health = 0.f;
    hostSample.dead   = true;
    s.pump(kTick, 3);
    ASSERT_FALSE(s.a.log.states.empty());
    EXPECT_TRUE(s.a.log.states.back().sample.dead);
    EXPECT_FLOAT_EQ(s.a.log.states.back().sample.health, 0.f);
}

TEST(ActorReplication, ClientClampsHealthToMax)
{
    Session s;
    ASSERT_TRUE(s.start(false));
    s.makeActor(500.f, 48.f);
    s.pump(kTick, 4);
    ASSERT_FALSE(s.a.log.states.empty());
    EXPECT_FLOAT_EQ(s.a.log.states.back().sample.health, 48.f);
}

TEST(PawnDamage, ReachesOnlyTheOwningClient)
{
    Session s;
    ASSERT_TRUE(s.start(true));
    const ClientId ownerA = s.a.net.localClientId();
    const Entity   pawnA  = s.makePawn(ownerA);
    s.makePawn(s.b.net.localClientId());
    s.pump(kTick, 4);
    ASSERT_TRUE(s.a.net.localPawn().valid());

    ASSERT_TRUE(s.host.sendPawnDamage(s.hw, pawnA, sampleHit(9.f)));
    s.pump(kTick, 4);
    ASSERT_EQ(s.a.log.hits.size(), 1u);
    EXPECT_EQ(s.a.log.hitPawns[0], s.a.net.localPawn());
    EXPECT_FLOAT_EQ(s.a.log.hits[0].amount, 9.f);
    EXPECT_EQ(s.a.log.hits[0].part, 3u);
    EXPECT_EQ(s.a.log.hits[0].flags, 0x21u);
    EXPECT_FLOAT_EQ(s.a.log.hits[0].hitPoint.y, 2.f);
    EXPECT_TRUE(s.b.log.hits.empty());
}

TEST(PawnDamage, HostRefusesHostPawnsPropsAndBadValues)
{
    Session s;
    ASSERT_TRUE(s.start(false));
    const Entity hostPawn = s.makePawn(ClientId::Host);
    const Entity pawnA    = s.makePawn(s.a.net.localClientId());
    Entity       prop     = s.hw.createEntity();
    s.hw.emplace<TransformComponent>(prop, TransformComponent{});
    ASSERT_TRUE(s.host.registerEntity(s.hw, prop, NetPrefab::Cube, s.a.net.localClientId()));
    s.pump(kTick, 4);

    EXPECT_FALSE(s.host.sendPawnDamage(s.hw, hostPawn, sampleHit(5.f)));
    EXPECT_FALSE(s.host.sendPawnDamage(s.hw, prop, sampleHit(5.f)));
    EXPECT_FALSE(s.host.sendPawnDamage(s.hw, pawnA, sampleHit(std::numeric_limits<float>::quiet_NaN())));
    EXPECT_FALSE(s.host.sendPawnDamage(s.hw, pawnA, sampleHit(-1.f)));
    EXPECT_FALSE(s.host.sendPawnDamage(s.hw, pawnA, sampleHit(kNetMaxPawnDamage * 2.f)));
    NetPawnDamage longStun = sampleHit(5.f);
    longStun.statusDuration = 3600.f;
    EXPECT_FALSE(s.host.sendPawnDamage(s.hw, pawnA, longStun));
    s.pump(kTick, 4);
    EXPECT_TRUE(s.a.log.hits.empty());
}

TEST(PawnDamage, ClientCannotSendIt)
{
    Session s;
    ASSERT_TRUE(s.start(false));
    s.makePawn(s.a.net.localClientId());
    s.pump(kTick, 4);
    const Entity mine = s.a.net.localPawn();
    ASSERT_TRUE(mine.valid());
    EXPECT_FALSE(s.a.net.sendPawnDamage(s.a.world, mine, sampleHit(5.f)));
}
