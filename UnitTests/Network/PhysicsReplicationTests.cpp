#include <gtest/gtest.h>

#include "ECS/Components.h"
#include "ECS/World.h"
#include "Math/Vector3f.h"
#include "Network/FakeTransport.h"
#include "Network/NetworkSystem.h"
#include "Network/Replication.h"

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

    const Address   kHostAddr   = makeAddr(10, 0, 0, 1, 26160);
    const Address   kClientAddr = makeAddr(10, 0, 0, 2, 0);
    constexpr float kTick       = 1.f / kNetTickHz;

    // Host side: which entities are physics props, and their current state.
    struct HostProps
    {
        std::unordered_map<EntityID, NetPhysicsSample> props;
    };

    bool hostRead(World&, Entity e, NetPhysicsSample& out, void* user)
    {
        auto*      host = static_cast<HostProps*>(user);
        const auto it   = host->props.find(e.id());
        if (it == host->props.end())
            return false;
        out = it->second;
        return true;
    }

    struct ClientLog
    {
        std::vector<NetPhysicsState> states;
        std::vector<NetId>           ids;
        bool                         drive = true;
    };

    bool clientApply(World&, Entity, NetId id, const NetPhysicsState& state, void* user)
    {
        auto* log = static_cast<ClientLog*>(user);
        log->states.push_back(state);
        log->ids.push_back(id);
        return log->drive;
    }

    struct NetPair
    {
        FakeHub       hub;
        FakeTransport tHost;
        FakeTransport tClient;
        NetworkSystem host;
        NetworkSystem client;
        World         hw;
        World         cw;
        HostProps     hostProps;
        ClientLog     log;

        NetPair() :
            tHost(hub, kHostAddr),
            tClient(hub, kClientAddr)
        {
            host.setTransport(&tHost);
            client.setTransport(&tClient);
            host.setPhysicsCallbacks(&hostRead, nullptr, &hostProps);
            client.setPhysicsCallbacks(nullptr, &clientApply, &log);
        }
    };

    void pump(NetPair& n, float dt, int count)
    {
        for (int i = 0; i < count; ++i)
        {
            n.host.poll(n.hw, dt);
            n.client.poll(n.cw, dt);
            n.host.flush(n.hw, dt);
            n.client.flush(n.cw, dt);
        }
    }

    bool handshake(NetPair& n)
    {
        if (!n.host.host(9999) || !n.client.join(kHostAddr))
            return false;
        pump(n, 0.f, 8);
        return n.client.role() == NetRole::Client && n.host.peerCount() == 1u;
    }

    Entity makeProp(NetPair& n, float x, bool physics, bool awake)
    {
        Entity             e = n.hw.createEntity();
        TransformComponent xf;
        xf.position = Math::Vector3f(x, 1.f, 0.f);
        n.hw.emplace<TransformComponent>(e, xf);
        EXPECT_TRUE(n.host.registerEntity(n.hw, e, NetPrefab::Cube, ClientId::Host, 0xFFFFFFFFu, 1));
        if (physics)
        {
            NetPhysicsSample s;
            s.position       = xf.position;
            s.linearVelocity = Math::Vector3f(0.f, -2.f, 0.f);
            s.awake          = awake;
            n.hostProps.props[e.id()] = s;
        }
        return e;
    }

    Entity clientEntity(NetPair& n, Entity hostEntity)
    {
        return n.client.entityFor(n.host.netIdFor(hostEntity));
    }
} // namespace

TEST(PhysicsReplication, AwakePropStreamsPoseAndVelocity)
{
    NetPair n;
    ASSERT_TRUE(handshake(n));
    const Entity prop = makeProp(n, 2.f, true, true);
    pump(n, kTick, 4);
    ASSERT_FALSE(n.log.states.empty());
    const NetPhysicsState& last = n.log.states.back();
    EXPECT_EQ(n.log.ids.back(), n.host.netIdFor(prop));
    EXPECT_FLOAT_EQ(last.position.x, 2.f);
    EXPECT_FLOAT_EQ(last.linearVelocity.y, -2.f);
    EXPECT_FALSE(last.rest);
}

TEST(PhysicsReplication, DrivenPropIgnoresSnapshotPose)
{
    NetPair n;
    ASSERT_TRUE(handshake(n));
    const Entity prop = makeProp(n, 2.f, true, true);
    pump(n, kTick, 4);
    const Entity replica = clientEntity(n, prop);
    ASSERT_TRUE(replica.valid());
    // The app owns the replica's Transform now: snapshots must not overwrite it.
    n.cw.get<TransformComponent>(replica)->position = Math::Vector3f(-50.f, 0.f, 0.f);
    n.hw.get<TransformComponent>(prop)->position     = Math::Vector3f(7.f, 1.f, 0.f);
    pump(n, kTick, 6);
    EXPECT_FLOAT_EQ(n.cw.get<TransformComponent>(replica)->position.x, -50.f);
}

TEST(PhysicsReplication, NonPhysicsAndUndrivenEntitiesKeepSnapshot)
{
    NetPair n;
    ASSERT_TRUE(handshake(n));
    n.log.drive         = false; // e.g. a client without a body for it
    const Entity prop   = makeProp(n, 2.f, true, true);
    const Entity plain  = makeProp(n, 4.f, false, false);
    pump(n, kTick, 4);
    for (NetId id : n.log.ids)
        EXPECT_NE(id, n.host.netIdFor(plain));
    n.hw.get<TransformComponent>(prop)->position  = Math::Vector3f(9.f, 1.f, 0.f);
    n.hw.get<TransformComponent>(plain)->position = Math::Vector3f(11.f, 1.f, 0.f);
    pump(n, kTick, 10);
    EXPECT_NEAR(n.cw.get<TransformComponent>(clientEntity(n, prop))->position.x, 9.f, 1.0e-3f);
    EXPECT_NEAR(n.cw.get<TransformComponent>(clientEntity(n, plain))->position.x, 11.f, 1.0e-3f);
}

TEST(PhysicsReplication, SleepSendsOneRestPoseEvenWhenPacketsDrop)
{
    NetPair n;
    ASSERT_TRUE(handshake(n));
    const Entity prop = makeProp(n, 2.f, true, true);
    pump(n, kTick, 4);
    NetPhysicsSample& s = n.hostProps.props[prop.id()];
    s.position          = Math::Vector3f(2.f, 0.5f, 0.f);
    s.awake             = false;
    n.log.states.clear();
    n.hub.dropNext(3); // the datagram carrying the rest pose is lost; the reliable resend delivers it
    pump(n, kTick, 30);
    // Awake states already in flight may land first; nothing awake may follow the rest pose.
    int  rests     = 0;
    bool afterRest = false;
    for (const NetPhysicsState& st : n.log.states)
    {
        if (st.rest)
        {
            ++rests;
            afterRest = true;
            EXPECT_FLOAT_EQ(st.position.y, 0.5f);
            EXPECT_FLOAT_EQ(st.linearVelocity.y, 0.f);
        }
        else
        {
            EXPECT_FALSE(afterRest) << "awake state after the rest pose";
        }
    }
    EXPECT_EQ(rests, 1);
}

TEST(PhysicsReplication, AsleepFromStartSendsNothing)
{
    NetPair n;
    ASSERT_TRUE(handshake(n));
    makeProp(n, 2.f, true, false);
    pump(n, kTick, 10);
    EXPECT_TRUE(n.log.states.empty());
}

TEST(PhysicsReplication, ManyAwakePropsSplitAcrossDatagrams)
{
    NetPair n;
    ASSERT_TRUE(handshake(n));
    std::vector<Entity> props;
    for (int i = 0; i < 28; ++i)
        props.push_back(makeProp(n, static_cast<float>(i), true, true));
    pump(n, kTick, 6);
    for (Entity p : props)
    {
        const NetId id    = n.host.netIdFor(p);
        bool        found = false;
        for (NetId got : n.log.ids)
            found = found || got == id;
        EXPECT_TRUE(found) << "netId " << id;
    }
}

TEST(PhysicsReplication, DespawnStopsStatesForTheProp)
{
    NetPair n;
    ASSERT_TRUE(handshake(n));
    const Entity prop = makeProp(n, 2.f, true, true);
    pump(n, kTick, 4);
    const NetId id = n.host.netIdFor(prop);
    n.hostProps.props.erase(prop.id());
    n.host.unregisterEntity(n.hw, prop);
    pump(n, kTick, 1); // a state already in flight may still land before the despawn
    n.log.ids.clear();
    pump(n, kTick, 6);
    EXPECT_FALSE(n.client.entityFor(id).valid());
    for (NetId got : n.log.ids)
        EXPECT_NE(got, id);
}
