#include <gtest/gtest.h>

#include "ECS/Components.h"
#include "ECS/World.h"
#include "Network/FakeTransport.h"
#include "Network/NetworkSystem.h"
#include "Network/Protocol.h"
#include "Network/Replication.h"

#include <cstdint>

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
    constexpr float kTick     = 1.f / kNetTickHz;

    struct Session
    {
        FakeHub       hub;
        FakeTransport tHost;
        FakeTransport tClient;
        NetworkSystem host;
        NetworkSystem client;
        World         hw;
        World         cw;
        Entity        hostPawn;

        Session() :
            tHost(hub, kHostAddr),
            tClient(hub, kClientAddr)
        {
            host.setTransport(&tHost);
            client.setTransport(&tClient);
        }

        void pump(int count)
        {
            for (int i = 0; i < count; ++i)
            {
                host.poll(hw, kTick);
                client.poll(cw, kTick);
                host.flush(hw, kTick);
                client.flush(cw, kTick);
            }
        }

        bool ready()
        {
            if (!host.host(9999) || !client.join(kHostAddr))
                return false;
            pump(8);
            if (host.peerCount() != 1u)
                return false;
            hostPawn = hw.createEntity();
            TransformComponent xf;
            hw.emplace<TransformComponent>(hostPawn, xf);
            if (!host.registerEntity(hw, hostPawn, NetPrefab::PlayerPawn, client.localClientId()))
                return false;
            pump(6);
            return client.localPawn().valid();
        }

        NetworkedComponent& clientNc() { return *cw.get<NetworkedComponent>(client.localPawn()); }
        NetworkedComponent& hostNc() { return *hw.get<NetworkedComponent>(hostPawn); }
    };
} // namespace

TEST(PawnWeaponProtocol, PawnStateCarriesTheSlotInThirtySixBytes)
{
    EXPECT_GE(kNetProtocolVersion, 8u);
    EXPECT_EQ(kPawnStateBytes, 36u);

    PawnStatePayload in;
    in.netId      = 7;
    in.px         = 1.5f;
    in.weaponSlot = NetWeaponSlot::Projectile;
    uint8_t      buf[kPawnStateBytes];
    PacketWriter w;
    ASSERT_TRUE(w.begin(buf, sizeof(buf)));
    ASSERT_TRUE(writePawnState(w, in));
    EXPECT_EQ(w.size(), kPawnStateBytes);

    PacketReader     r;
    PawnStatePayload out;
    ASSERT_TRUE(r.begin(buf, w.size()));
    ASSERT_TRUE(readPawnState(r, out));
    EXPECT_EQ(out.netId, 7u);
    EXPECT_FLOAT_EQ(out.px, 1.5f);
    EXPECT_EQ(out.weaponSlot, NetWeaponSlot::Projectile);

    // A version-7 payload (32 bytes) is short for this reader.
    PacketReader shortRead;
    PawnStatePayload ignored;
    ASSERT_TRUE(shortRead.begin(buf, kPawnStateBytes - 4));
    EXPECT_FALSE(readPawnState(shortRead, ignored));
}

TEST(PawnWeapon, HostRecordsTheOwnersSlotAndWhenItChanged)
{
    Session s;
    ASSERT_TRUE(s.ready());
    EXPECT_EQ(s.hostNc().weaponSlot, NetWeaponSlot::Melee);
    EXPECT_EQ(s.hostNc().weaponSlotTick, 0u);

    s.clientNc().weaponSlot = NetWeaponSlot::Projectile;
    s.pump(4);
    EXPECT_EQ(s.hostNc().weaponSlot, NetWeaponSlot::Projectile);
    const uint32_t changed = s.hostNc().weaponSlotTick;
    EXPECT_GT(changed, 0u);
    EXPECT_LE(changed, s.host.serverTick());

    // The tick marks the change, not each report.
    s.pump(6);
    EXPECT_EQ(s.hostNc().weaponSlotTick, changed);

    s.clientNc().weaponSlot = NetWeaponSlot::Melee;
    s.pump(4);
    EXPECT_EQ(s.hostNc().weaponSlot, NetWeaponSlot::Melee);
    EXPECT_GT(s.hostNc().weaponSlotTick, changed);
}

TEST(PawnWeapon, HostDropsAPawnStateWithAnUnknownSlot)
{
    Session s;
    ASSERT_TRUE(s.ready());
    s.clientNc().weaponSlot = NetWeaponSlot::Projectile;
    s.pump(4);
    ASSERT_EQ(s.hostNc().weaponSlot, NetWeaponSlot::Projectile);

    s.clientNc().weaponSlot = NetWeaponSlot::Count;
    s.pump(6);
    EXPECT_EQ(s.hostNc().weaponSlot, NetWeaponSlot::Projectile);

    s.clientNc().weaponSlot = 200;
    s.pump(6);
    EXPECT_EQ(s.hostNc().weaponSlot, NetWeaponSlot::Projectile);
}

TEST(PawnWeapon, HostRemembersWhenTheHandLastLeftTheRifle)
{
    Session s;
    ASSERT_TRUE(s.ready());
    EXPECT_FALSE(s.hostNc().riflePutAway);

    // Sword to rifle: not a change away from the rifle.
    s.clientNc().weaponSlot = NetWeaponSlot::Projectile;
    s.pump(4);
    ASSERT_EQ(s.hostNc().weaponSlot, NetWeaponSlot::Projectile);
    EXPECT_FALSE(s.hostNc().riflePutAway);

    // Rifle to sword.
    s.clientNc().weaponSlot = NetWeaponSlot::Melee;
    s.pump(4);
    ASSERT_EQ(s.hostNc().weaponSlot, NetWeaponSlot::Melee);
    EXPECT_TRUE(s.hostNc().riflePutAway);
    const uint32_t left = s.hostNc().riflePutAwayTick;
    EXPECT_GT(left, 0u);

    // Sword to throwable: still the earlier departure from the rifle.
    s.clientNc().weaponSlot = NetWeaponSlot::Throwable;
    s.pump(6);
    ASSERT_EQ(s.hostNc().weaponSlot, NetWeaponSlot::Throwable);
    EXPECT_TRUE(s.hostNc().riflePutAway);
    EXPECT_EQ(s.hostNc().riflePutAwayTick, left);

    // Back to the rifle and away again: the latest departure.
    s.clientNc().weaponSlot = NetWeaponSlot::Projectile;
    s.pump(4);
    s.clientNc().weaponSlot = NetWeaponSlot::Melee;
    s.pump(4);
    EXPECT_TRUE(s.hostNc().riflePutAway);
    EXPECT_GT(s.hostNc().riflePutAwayTick, left);
}
