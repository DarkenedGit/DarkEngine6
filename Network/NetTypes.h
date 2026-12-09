#pragma once

#include "Core/UUID.h"

#include <cstdint>
#include <string_view>

namespace Dark
{

    using NetId = uint32_t;
    constexpr NetId NULL_NET_ID = 0;

    struct Address
    {
        uint32_t ipv4 = 0; // host byte order
        uint16_t port = 0; // host byte order
        bool operator==(const Address&) const = default;
    };

    // Dotted-quad, optional ":port". "127.0.0.1" leaves port unchanged.
    bool parseIPv4(const char* s, Address& out);

    enum class ClientId : uint8_t
    {
        Host    = 0,
        Invalid = 0xFF // remotes 1..7
    };

    enum class NetRole : uint8_t
    {
        Idle = 0,
        Joining,
        Host,
        Client
    };

    inline const char* netRoleName(NetRole role)
    {
        switch (role)
        {
        case NetRole::Idle:    return "Idle";
        case NetRole::Joining: return "Joining";
        case NetRole::Host:    return "Host";
        case NetRole::Client:  return "Client";
        default:               return "?";
        }
    }

    // True when a content hot reload must wait: the replication table is shared with a host.
    // A host holds it back only while at least one peer is connected. Joining and Client are always held back.
    inline bool contentReloadHeldBySession(NetRole role, uint32_t connectedPeers)
    {
        switch (role)
        {
        case NetRole::Host:
            return connectedPeers > 0;
        case NetRole::Joining:
        case NetRole::Client:
            return true;
        case NetRole::Idle:
        default:
            return false;
        }
    }

    inline uint32_t pawnPaletteColor(ClientId id)
    {
        static constexpr uint32_t kPalette[8] = {
            0x3DA6F2FFu, 0xE85D4CFFu, 0x5BD96CFFu, 0xF2C14EFFu, 0xC86BFFFFu, 0xF28C3CFFu, 0x4CD4E8FFu, 0xE8E8E8FFu,
        };
        const unsigned i = static_cast<unsigned>(id);
        return kPalette[i < 8u ? i : 0u];
    }

    enum class ConnectRejectReason : uint8_t
    {
        Version = 1,
        Full    = 2,
        Mode    = 3,
        Content = 4
    };

    enum class NetPrefab : uint8_t
    {
        Unknown    = 0,
        Cube       = 1,
        Sphere     = 2,
        PlayerPawn = 3,
        Platform   = 4,
        Coin       = 5,
        Player2D   = 6
    };

    inline NetPrefab prefabFromName(std::string_view name)
    {
        if (name == "sphere")
            return NetPrefab::Sphere;
        if (name == "platform")
            return NetPrefab::Platform;
        if (name == "coin")
            return NetPrefab::Coin;
        if (name == "cube")
            return NetPrefab::Cube;
        return NetPrefab::Unknown;
    }

    enum class NetPeerEvent : uint8_t
    {
        Joined = 0,
        Left
    };

    struct NetPeerInfo
    {
        ClientId id        = ClientId::Invalid;
        Address  addr{};
        UUID     playerId{ 0ull };
        bool     wantsPawn = false;
    };

    struct NetSessionInfo
    {
        Address address{}; // ipv4 from recvfrom; port = Beacon.hostPort (game port)
        char    name[32]{};
        uint8_t sceneMode = 0;
        uint8_t peerCount = 0;
        float   ageSec    = 0.f;
    };

    using NetPeerFn = void (*)(const NetPeerInfo& info, NetPeerEvent event, void* user);

    constexpr uint32_t kNetMagic            = 0x314E4544u;
    constexpr uint8_t  kNetProtocolVersion  = 8; // 8: owner-reported weapon slot in PawnState; 7: pawn hp for host targeting (PawnVital)
    constexpr uint8_t  kNetHeaderSize       = 24;
    constexpr uint16_t kNetDefaultPort      = 26160;
    constexpr uint16_t kNetBeaconPort       = 26161;
    constexpr uint32_t kNetMaxClients       = 8;
    constexpr float    kNetTickHz           = 20.0f;
    constexpr float    kNetJoinTimeoutSec   = 5.0f;
    constexpr float    kNetPeerTimeoutSec   = 2.0f;
    constexpr float    kNetConnectRetrySec  = 0.1f; // 10 Hz
    constexpr uint32_t kNetMaxPktPerSec     = 200;
    constexpr uint32_t kNetRecvBudget       = 32;  // accepted datagrams per poll
    constexpr uint32_t kNetRecvReadCap      = 256; // socket reads per poll, accepted or dropped
    constexpr float    kNetRateSlotIdleSec  = 2.0f;
    constexpr float    kNetCookieSlotSec    = 4.0f; // a cookie is valid for its slot and the next: 4-8 s
    constexpr uint8_t  kNetDisconnectBurst   = 3;
    constexpr uint8_t  kNetDisconnectUser    = 0;
    constexpr uint8_t  kNetDisconnectTimeout = 1;
    constexpr uint32_t kNetMaxReplicated     = 32;
    // One PhysicsState datagram carries at most this many props (8 + 20 * 48 bytes, well under
    // kNetMaxPayload). More awake props than that go out in further datagrams the same tick.
    constexpr uint32_t kNetPhysicsPerPacket  = 20;
    // One ActorState datagram carries at most this many actors (8 + 32 * 28 bytes, under kNetMaxPayload).
    constexpr uint32_t kNetActorsPerPacket   = 32;
    // Largest damage a PawnDamage may carry. Anything above is a corrupt or hostile datagram.
    constexpr float    kNetMaxPawnDamage     = 10000.0f;
    // AttackRequest: largest damage a client may ask for, and how many host ticks old its view may be.
    constexpr float    kNetMaxAttackDamage   = 1000.0f;
    constexpr uint32_t kNetMaxAttackAgeTicks = 20;
    // Upper bound on a PawnVital hp. The host also clamps to that pawn's HealthSettings::maxHp.
    constexpr float    kNetMaxPawnVitalHp   = 10000.0f;
    // Living hp changes smaller than this are not resent. Death and revive always are.
    constexpr float    kNetPawnVitalEpsilon = 1.0f;
    constexpr uint32_t kNetInterpDelayTicks  = 2;
    // Snap the client render clock when it is more than this many ticks behind
    // latestRecvTick - kNetInterpDelayTicks (a burst or hitch). A clock that is
    // ahead of a stalled target is clamped to the newest received tick, not snapped back.
    constexpr float    kNetInterpSnapTicks   = 3.0f;
    // Per-frame gain toward the target when inside the snap window. Kept small so
    // the clock still advances almost one tick in a 1/kNetTickHz interval when the
    // target is unchanged (a 50 ms snapshot gap at 20 Hz).
    constexpr float    kNetInterpEase        = 0.1f;
    constexpr float    kNetPawnMaxSpeed       = 20.0f;
    constexpr float    kNetBeaconIntervalSec  = 1.0f;
    constexpr float    kNetSessionAgeOutSec   = 3.0f;

} // namespace Dark
