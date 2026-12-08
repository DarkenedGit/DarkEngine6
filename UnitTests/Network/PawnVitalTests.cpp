#include <gtest/gtest.h>

#include "Character/Health.h"
#include "Character/HealthComponent.h"
#include "ECS/Components.h"
#include "ECS/World.h"
#include "Network/FakeTransport.h"
#include "Network/NetworkSystem.h"
#include "Network/Protocol.h"

#include <cmath>
#include <cstdint>
#include <limits>

using namespace Dark;

namespace Dark { const PersistFns HealthComponent::kPersist{}; }

namespace
{
    Address makeAddr(uint8_t a, uint8_t b, uint8_t c, uint8_t d, uint16_t port)
    {
        Address addr;
        addr.ipv4 = (uint32_t(a) << 24) | (uint32_t(b) << 16) | (uint32_t(c) << 8) | uint32_t(d);
        addr.port = port;
        return addr;
    }

    const Address kHostAddr    = makeAddr(10, 0, 0, 1, 26160);
    const Address kClientAddrA = makeAddr(10, 0, 0, 2, 0);
    const Address kClientAddrB = makeAddr(10, 0, 0, 3, 0);
    constexpr float kTick      = 1.f / kNetTickHz;

    void writeVital(World& world, Entity pawn, float hp, void*)
    {
        HealthComponent* hc = world.get<HealthComponent>(pawn);
        if (!hc)
            return;
        hc->health.restore(hp, hc->health.timeSinceDamage());
    }

    struct Peer
    {
        FakeTransport transport;
        NetworkSystem net;
        World         world;

        Peer(FakeHub& hub, const Address& addr) :
            transport(hub, addr)
        {
            net.setTransport(&transport);
        }
    };

    struct Session
    {
        FakeHub       hub;
        FakeTransport tHost;
        NetworkSystem host;
        World         hw;
        Peer          a;
        Peer          b;

        Session() :
            tHost(hub, kHostAddr),
            a(hub, kClientAddrA),
            b(hub, kClientAddrB)
        {
            host.setTransport(&tHost);
            host.setPawnVitalCallback(&writeVital, nullptr);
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

        bool start()
        {
            if (!host.host(9999) || !a.net.join(kHostAddr))
                return false;
            pump(0.f, 8);
            if (!b.net.join(kHostAddr))
                return false;
            pump(0.f, 8);
            return a.net.role() == NetRole::Client && host.peerCount() == 2u;
        }

        Entity makePawn(ClientId owner, float hp)
        {
            Entity             e = hw.createEntity();
            TransformComponent xf;
            xf.position = Math::Vector3f(1.f, 0.f, 2.f);
            hw.emplace<TransformComponent>(e, xf);
            HealthComponent hc{};
            hc.health = Health{ HealthSettings{ 100.0f, 0.0f, 99.0f } };
            hc.health.restore(hp, 0.0f);
            hw.emplace<HealthComponent>(e, std::move(hc));
            EXPECT_TRUE(host.registerEntity(hw, e, NetPrefab::PlayerPawn, owner));
            return e;
        }

        bool ready(Entity& pawnA, Entity& pawnB)
        {
            if (!start())
                return false;
            pawnA = makePawn(a.net.localClientId(), 100.0f);
            pawnB = makePawn(b.net.localClientId(), 100.0f);
            pump(kTick, 6);
            return a.net.localPawn().valid() && b.net.localPawn().valid();
        }
    };
} // namespace

TEST(PawnVitalProtocol, RoundTripsEightBytesAndIsOpcodeEighteen)
{
    EXPECT_EQ(static_cast<uint8_t>(NetOpcode::PawnVital), 18u);
    EXPECT_GE(kNetProtocolVersion, 7u);
    EXPECT_EQ(kPawnVitalBytes, 8u);

    PawnVitalPayload in;
    in.netId = 42;
    in.hp    = 17.5f;
    uint8_t      buf[kPawnVitalBytes];
    PacketWriter w;
    ASSERT_TRUE(w.begin(buf, sizeof(buf)));
    ASSERT_TRUE(writePawnVital(w, in));
    EXPECT_EQ(w.size(), kPawnVitalBytes);

    PacketReader     r;
    PawnVitalPayload out;
    ASSERT_TRUE(r.begin(buf, w.size()));
    ASSERT_TRUE(readPawnVital(r, out));
    EXPECT_EQ(out.netId, 42u);
    EXPECT_FLOAT_EQ(out.hp, 17.5f);
}

TEST(PawnVital, OwnerDeathIsWrittenOnTheHostPawn)
{
    Session s;
    Entity  pawnA, pawnB;
    ASSERT_TRUE(s.ready(pawnA, pawnB));
    EXPECT_FALSE(s.host.sendPawnVital(s.hw, pawnA, 0.0f)); // host cannot send

    const Entity replica = s.a.net.localPawn();
    ASSERT_TRUE(s.a.net.sendPawnVital(s.a.world, replica, 0.0f));
    s.pump(kTick, 6);

    const HealthComponent* hp = s.hw.get<HealthComponent>(pawnA);
    ASSERT_TRUE(hp);
    EXPECT_FALSE(hp->health.alive());
    EXPECT_FLOAT_EQ(hp->health.hp(), 0.0f);
    // The other pawn is unchanged.
    const HealthComponent* other = s.hw.get<HealthComponent>(pawnB);
    ASSERT_TRUE(other);
    EXPECT_TRUE(other->health.alive());
}

TEST(PawnVital, HostRejectsAVitalFromANonOwner)
{
    Session s;
    Entity  pawnA, pawnB;
    ASSERT_TRUE(s.ready(pawnA, pawnB));
    const uint32_t dropped = s.host.pawnVitalsDropped();
    const Entity   replicaB = s.a.net.entityFor(s.host.netIdFor(pawnB));
    ASSERT_TRUE(replicaB.valid());
    ASSERT_TRUE(s.a.net.sendPawnVital(s.a.world, replicaB, 0.0f));
    s.pump(kTick, 6);
    EXPECT_GT(s.host.pawnVitalsDropped(), dropped);
    const HealthComponent* hp = s.hw.get<HealthComponent>(pawnB);
    ASSERT_TRUE(hp);
    EXPECT_TRUE(hp->health.alive());
    EXPECT_FLOAT_EQ(hp->health.hp(), 100.0f);
}

TEST(PawnVital, ReviveRestoresHostHealthAndABadValueIsDropped)
{
    Session s;
    Entity  pawnA, pawnB;
    ASSERT_TRUE(s.ready(pawnA, pawnB));
    const Entity replica = s.a.net.localPawn();
    ASSERT_TRUE(s.a.net.sendPawnVital(s.a.world, replica, 0.0f));
    s.pump(kTick, 6);
    ASSERT_FALSE(s.hw.get<HealthComponent>(pawnA)->health.alive());

    ASSERT_TRUE(s.a.net.sendPawnVital(s.a.world, replica, 80.0f));
    s.pump(kTick, 6);
    const HealthComponent* hp = s.hw.get<HealthComponent>(pawnA);
    ASSERT_TRUE(hp);
    EXPECT_TRUE(hp->health.alive());
    EXPECT_FLOAT_EQ(hp->health.hp(), 80.0f);

    const uint32_t dropped = s.host.pawnVitalsDropped();
    EXPECT_FALSE(s.a.net.sendPawnVital(s.a.world, replica, std::numeric_limits<float>::quiet_NaN()));
    EXPECT_FALSE(s.a.net.sendPawnVital(s.a.world, replica, -4.0f));
    s.pump(kTick, 4);
    EXPECT_EQ(s.host.pawnVitalsDropped(), dropped);
    EXPECT_FLOAT_EQ(s.hw.get<HealthComponent>(pawnA)->health.hp(), 80.0f);
}

TEST(PawnVital, ReportSkipsUnchangedLivingHpAndSendsDeath)
{
    Session s;
    Entity  pawnA, pawnB;
    ASSERT_TRUE(s.ready(pawnA, pawnB));
    const Entity replica = s.a.net.localPawn();
    ASSERT_TRUE(s.a.net.reportPawnVital(s.a.world, replica, 100.0f));
    s.pump(kTick, 4);
    EXPECT_FALSE(s.a.net.reportPawnVital(s.a.world, replica, 100.0f));
    EXPECT_FALSE(s.a.net.reportPawnVital(s.a.world, replica, 100.0f - (kNetPawnVitalEpsilon * 0.5f)));
    ASSERT_TRUE(s.a.net.reportPawnVital(s.a.world, replica, 0.0f));
    s.pump(kTick, 6);
    EXPECT_FALSE(s.hw.get<HealthComponent>(pawnA)->health.alive());
    EXPECT_FALSE(s.a.net.reportPawnVital(s.a.world, replica, 0.0f));
    ASSERT_TRUE(s.a.net.reportPawnVital(s.a.world, replica, 100.0f));
    s.pump(kTick, 6);
    EXPECT_TRUE(s.hw.get<HealthComponent>(pawnA)->health.alive());
}
