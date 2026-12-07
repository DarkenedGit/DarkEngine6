#pragma once

#include "Network/NetTypes.h"
#include "Network/Packet.h"

#include <cstdint>
#include <cstring>

namespace Dark
{

    enum class NetOpcode : uint8_t
    {
        Invalid        = 0,
        ConnectRequest = 1,
        ConnectAccept  = 2,
        ConnectReject  = 3,
        Disconnect     = 4,
        Heartbeat      = 5,
        Spawn          = 6,
        Despawn        = 7,
        Snapshot       = 8,
        PawnState      = 9,
        Beacon           = 10,
        ConnectChallenge = 11,
        PhysicsState     = 12, // host to client: pose and velocity of awake physics props; a reliable copy carries the rest pose
        ActorState       = 13, // host to client: health, motion and animation inputs of host-simulated actors; a reliable copy carries a death
        PawnDamage       = 14, // host to the owning client: a hit the host landed on that client's pawn, resolved by the owner
        AttackRequest    = 15, // client to host: a melee, ranged, takedown or parry the client wants applied to a host actor
        HitEvent         = 16, // host to every client: the outcome of a hit on a host actor, for feedback
        AttackReject     = 17, // host to the requesting client: an AttackRequest was refused
        PawnVital        = 18  // client to host: the owning client's current pawn hp, for targeting
    };

    constexpr uint32_t kConnectRequestBytes   = 60;
    constexpr uint32_t kConnectAcceptBytes    = 20;
    constexpr uint32_t kConnectChallengeBytes = 8; // must stay below kConnectRequestBytes: no amplification

    struct ConnectRequestPayload
    {
        char     name[32]{};
        uint64_t playerId  = 0;
        uint8_t  wantsPawn   = 0;
        uint8_t  sceneMode   = 0;
        uint64_t contentHash = 0;
        uint64_t cookie      = 0; // 0 = none yet; echo of the last ConnectChallenge
    };

    struct ConnectAcceptPayload
    {
        uint8_t  clientId   = 0;
        uint32_t connToken  = 0;
        uint8_t  netTickHz  = 0;
        uint8_t  maxClients = 0;
        uint32_t serverTick = 0;
        uint8_t  sceneMode  = 0;
    };

    inline bool writeU64LE(PacketWriter& w, uint64_t v)
    {
        return w.writeU32(static_cast<uint32_t>(v)) && w.writeU32(static_cast<uint32_t>(v >> 32));
    }

    inline bool readU64LE(PacketReader& r, uint64_t& v)
    {
        uint32_t lo = 0;
        uint32_t hi = 0;
        if (!r.readU32(lo) || !r.readU32(hi))
            return false;
        v = static_cast<uint64_t>(lo) | (static_cast<uint64_t>(hi) << 32);
        return true;
    }

    inline bool writeConnectRequest(PacketWriter& w, const ConnectRequestPayload& p)
    {
        return w.writeBytes(p.name, 32) && writeU64LE(w, p.playerId) && w.writeU8(p.wantsPawn) && w.writeU8(p.sceneMode) && w.writeU8(0) && w.writeU8(0) && writeU64LE(w, p.contentHash) &&
               writeU64LE(w, p.cookie);
    }

    inline bool readConnectRequest(PacketReader& r, ConnectRequestPayload& p)
    {
        uint8_t pad0 = 0;
        uint8_t pad1 = 0;
        if (!r.readBytes(p.name, 32) || !readU64LE(r, p.playerId) || !r.readU8(p.wantsPawn) || !r.readU8(p.sceneMode) || !r.readU8(pad0) || !r.readU8(pad1) || !readU64LE(r, p.contentHash) ||
            !readU64LE(r, p.cookie))
            return false;
        p.name[31] = 0;
        return true;
    }

    inline bool writeConnectAccept(PacketWriter& w, const ConnectAcceptPayload& p)
    {
        return w.writeU8(p.clientId) && w.writeU8(0) && w.writeU8(0) && w.writeU8(0) && w.writeU32(p.connToken) && w.writeU8(p.netTickHz) && w.writeU8(p.maxClients) && w.writeU8(0) && w.writeU8(0) &&
               w.writeU32(p.serverTick) && w.writeU8(p.sceneMode) && w.writeU8(0) && w.writeU8(0) && w.writeU8(0);
    }

    inline bool readConnectAccept(PacketReader& r, ConnectAcceptPayload& p)
    {
        uint8_t pad = 0;
        if (!r.readU8(p.clientId) || !r.readU8(pad) || !r.readU8(pad) || !r.readU8(pad) || !r.readU32(p.connToken) || !r.readU8(p.netTickHz) || !r.readU8(p.maxClients) || !r.readU8(pad) ||
            !r.readU8(pad) || !r.readU32(p.serverTick) || !r.readU8(p.sceneMode) || !r.readU8(pad) || !r.readU8(pad) || !r.readU8(pad))
            return false;
        return true;
    }

    inline bool writeConnectChallenge(PacketWriter& w, uint64_t cookie)
    {
        return writeU64LE(w, cookie);
    }

    inline bool readConnectChallenge(PacketReader& r, uint64_t& cookie)
    {
        return readU64LE(r, cookie);
    }

    inline void copyNetName(char dst[32], const char* src)
    {
        std::memset(dst, 0, 32);
        if (!src)
            return;
        for (uint32_t i = 0; i < 31 && src[i]; ++i)
        {
            const unsigned char c = static_cast<unsigned char>(src[i]);
            if (c > 127)
                break;
            dst[i] = static_cast<char>(c);
        }
    }

    constexpr uint32_t kBeaconBytes = 36;

    struct BeaconPayload
    {
        uint16_t hostPort  = 0;
        uint8_t  peerCount = 0;
        uint8_t  sceneMode = 0;
        char     name[32]{};
    };

    inline bool writeBeacon(PacketWriter& w, const BeaconPayload& p)
    {
        return w.writeU16(p.hostPort) && w.writeU8(p.peerCount) && w.writeU8(p.sceneMode) && w.writeBytes(p.name, 32);
    }

    inline bool readBeacon(PacketReader& r, BeaconPayload& p)
    {
        if (!r.readU16(p.hostPort) || !r.readU8(p.peerCount) || !r.readU8(p.sceneMode) || !r.readBytes(p.name, 32))
            return false;
        p.name[31] = 0;
        return true;
    }

    constexpr uint32_t kSpawnBytes     = 54;
    constexpr uint32_t kDespawnBytes   = 4;
    constexpr uint32_t kPawnStateBytes = 36;
    constexpr uint32_t kSnapshotHeaderBytes = 8;
    constexpr uint32_t kSnapshotPoseBytes   = 32;

    struct SpawnPayload
    {
        uint32_t netId      = 0;
        uint8_t  prefab     = 0;
        uint8_t  owner      = 0;
        uint8_t  flags      = 0;
        float    px         = 0.f;
        float    py         = 0.f;
        float    pz         = 0.f;
        float    qw         = 1.f;
        float    qx         = 0.f;
        float    qy         = 0.f;
        float    qz         = 0.f;
        float    sx         = 1.f;
        float    sy         = 1.f;
        float    sz         = 1.f;
        uint32_t colorRgba8     = 0xFFFFFFFFu;
        uint16_t archetypeIndex = 0;
    };

    struct PawnStatePayload
    {
        uint32_t netId = 0;
        float    px    = 0.f;
        float    py    = 0.f;
        float    pz    = 0.f;
        float    qw    = 1.f;
        float    qx    = 0.f;
        float    qy    = 0.f;
        float    qz    = 0.f;
        uint8_t  weaponSlot = 0; // NetWeaponSlot: the weapon in the owner's hand
    };

    inline bool writeSpawn(PacketWriter& w, const SpawnPayload& p)
    {
        return w.writeU32(p.netId) && w.writeU8(p.prefab) && w.writeU8(p.owner) && w.writeU8(p.flags) && w.writeU8(0) && w.writeF32(p.px) && w.writeF32(p.py) && w.writeF32(p.pz) && w.writeF32(p.qw) &&
               w.writeF32(p.qx) && w.writeF32(p.qy) && w.writeF32(p.qz) && w.writeF32(p.sx) && w.writeF32(p.sy) && w.writeF32(p.sz) && w.writeU32(p.colorRgba8) && w.writeU16(p.archetypeIndex);
    }

    inline bool readSpawn(PacketReader& r, SpawnPayload& p)
    {
        uint8_t pad = 0;
        return r.readU32(p.netId) && r.readU8(p.prefab) && r.readU8(p.owner) && r.readU8(p.flags) && r.readU8(pad) && r.readF32(p.px) && r.readF32(p.py) && r.readF32(p.pz) && r.readF32(p.qw) &&
               r.readF32(p.qx) && r.readF32(p.qy) && r.readF32(p.qz) && r.readF32(p.sx) && r.readF32(p.sy) && r.readF32(p.sz) && r.readU32(p.colorRgba8) && r.readU16(p.archetypeIndex);
    }

    inline bool writeDespawn(PacketWriter& w, uint32_t netId)
    {
        return w.writeU32(netId);
    }

    inline bool readDespawn(PacketReader& r, uint32_t& netId)
    {
        return r.readU32(netId);
    }

    inline bool writePawnState(PacketWriter& w, const PawnStatePayload& p)
    {
        return w.writeU32(p.netId) && w.writeF32(p.px) && w.writeF32(p.py) && w.writeF32(p.pz) && w.writeF32(p.qw) && w.writeF32(p.qx) && w.writeF32(p.qy) && w.writeF32(p.qz) &&
               w.writeU8(p.weaponSlot) && w.writeU8(0) && w.writeU8(0) && w.writeU8(0);
    }

    inline bool readPawnState(PacketReader& r, PawnStatePayload& p)
    {
        uint8_t pad = 0;
        return r.readU32(p.netId) && r.readF32(p.px) && r.readF32(p.py) && r.readF32(p.pz) && r.readF32(p.qw) && r.readF32(p.qx) && r.readF32(p.qy) && r.readF32(p.qz) &&
               r.readU8(p.weaponSlot) && r.readU8(pad) && r.readU8(pad) && r.readU8(pad);
    }

    constexpr uint32_t kPhysicsStateHeaderBytes = 8;
    constexpr uint32_t kPhysicsStateEntryBytes  = 48;
    constexpr uint8_t  kPhysicsFlagRest         = 1; // the prop fell asleep: this is its final pose

    struct PhysicsStateEntry
    {
        uint32_t netId = 0;
        uint8_t  flags = 0;
        float    px = 0.f, py = 0.f, pz = 0.f;
        float    qw = 1.f, qx = 0.f, qy = 0.f, qz = 0.f;
        float    vx = 0.f, vy = 0.f, vz = 0.f;
    };

    inline bool writePhysicsStateHeader(PacketWriter& w, uint32_t serverTick, uint8_t count)
    {
        return w.writeU32(serverTick) && w.writeU8(count) && w.writeU8(0) && w.writeU8(0) && w.writeU8(0);
    }

    inline bool readPhysicsStateHeader(PacketReader& r, uint32_t& serverTick, uint8_t& count)
    {
        uint8_t pad = 0;
        return r.readU32(serverTick) && r.readU8(count) && r.readU8(pad) && r.readU8(pad) && r.readU8(pad);
    }

    inline bool writePhysicsStateEntry(PacketWriter& w, const PhysicsStateEntry& e)
    {
        return w.writeU32(e.netId) && w.writeU8(e.flags) && w.writeU8(0) && w.writeU8(0) && w.writeU8(0) && w.writeF32(e.px) && w.writeF32(e.py) && w.writeF32(e.pz) && w.writeF32(e.qw) &&
               w.writeF32(e.qx) && w.writeF32(e.qy) && w.writeF32(e.qz) && w.writeF32(e.vx) && w.writeF32(e.vy) && w.writeF32(e.vz);
    }

    inline bool readPhysicsStateEntry(PacketReader& r, PhysicsStateEntry& e)
    {
        uint8_t pad = 0;
        return r.readU32(e.netId) && r.readU8(e.flags) && r.readU8(pad) && r.readU8(pad) && r.readU8(pad) && r.readF32(e.px) && r.readF32(e.py) && r.readF32(e.pz) && r.readF32(e.qw) &&
               r.readF32(e.qx) && r.readF32(e.qy) && r.readF32(e.qz) && r.readF32(e.vx) && r.readF32(e.vy) && r.readF32(e.vz);
    }

    constexpr uint32_t kActorStateHeaderBytes = 8;
    constexpr uint32_t kActorStateEntryBytes  = 28;
    constexpr uint8_t  kActorFlagDead         = 1; // health reached zero on the host
    constexpr uint8_t  kActorFlagJumping      = 2; // a jump attack is in progress
    constexpr uint8_t  kActorFlagStaggered    = 4; // a hit reaction (stun or knockback) is playing
    constexpr uint8_t  kActorFlagsKnown       = kActorFlagDead | kActorFlagJumping | kActorFlagStaggered;

    struct ActorStateEntry
    {
        uint32_t netId     = 0;
        uint8_t  flags     = 0;
        float    health    = 0.f;
        float    maxHealth = 0.f;
        float    vx = 0.f, vz = 0.f; // planar velocity, metres per second
        float    windup    = 0.f;    // seconds left before a melee swing lands; 0 when none
    };

    inline bool writeActorStateHeader(PacketWriter& w, uint32_t serverTick, uint8_t count)
    {
        return w.writeU32(serverTick) && w.writeU8(count) && w.writeU8(0) && w.writeU8(0) && w.writeU8(0);
    }

    inline bool readActorStateHeader(PacketReader& r, uint32_t& serverTick, uint8_t& count)
    {
        uint8_t pad = 0;
        return r.readU32(serverTick) && r.readU8(count) && r.readU8(pad) && r.readU8(pad) && r.readU8(pad);
    }

    inline bool writeActorStateEntry(PacketWriter& w, const ActorStateEntry& e)
    {
        return w.writeU32(e.netId) && w.writeU8(e.flags) && w.writeU8(0) && w.writeU8(0) && w.writeU8(0) && w.writeF32(e.health) && w.writeF32(e.maxHealth) && w.writeF32(e.vx) &&
               w.writeF32(e.vz) && w.writeF32(e.windup);
    }

    inline bool readActorStateEntry(PacketReader& r, ActorStateEntry& e)
    {
        uint8_t pad = 0;
        return r.readU32(e.netId) && r.readU8(e.flags) && r.readU8(pad) && r.readU8(pad) && r.readU8(pad) && r.readF32(e.health) && r.readF32(e.maxHealth) && r.readF32(e.vx) &&
               r.readF32(e.vz) && r.readF32(e.windup);
    }

    constexpr uint32_t kPawnDamageBytes = 72;

    // A Combat::DamageEvent in wire form. Entities travel as NetIds (0 = none or not replicated).
    struct PawnDamagePayload
    {
        uint32_t targetNetId     = 0;
        uint32_t sourceNetId     = 0;
        uint8_t  type            = 0;
        uint8_t  part            = 0;
        uint8_t  statusId        = 0;
        uint8_t  teamSource      = 0;
        uint32_t flags           = 0;
        uint8_t  skipHitReaction = 0;
        float    amount          = 0.f;
        float    poiseDamage     = 0.f;
        float    armorPen        = 0.f;
        float    hx = 0.f, hy = 0.f, hz = 0.f; // hit point
        float    dx = 0.f, dy = 0.f, dz = 0.f; // attacker to victim
        float    statusMagnitude  = 0.f;
        float    statusDuration   = 0.f;
        float    knockbackMetres  = 0.f;
        float    knockbackSeconds = 0.f;
    };

    inline bool writePawnDamage(PacketWriter& w, const PawnDamagePayload& p)
    {
        return w.writeU32(p.targetNetId) && w.writeU32(p.sourceNetId) && w.writeU8(p.type) && w.writeU8(p.part) && w.writeU8(p.statusId) && w.writeU8(p.teamSource) && w.writeU32(p.flags) &&
               w.writeU8(p.skipHitReaction) && w.writeU8(0) && w.writeU8(0) && w.writeU8(0) && w.writeF32(p.amount) && w.writeF32(p.poiseDamage) && w.writeF32(p.armorPen) && w.writeF32(p.hx) &&
               w.writeF32(p.hy) && w.writeF32(p.hz) && w.writeF32(p.dx) && w.writeF32(p.dy) && w.writeF32(p.dz) && w.writeF32(p.statusMagnitude) && w.writeF32(p.statusDuration) &&
               w.writeF32(p.knockbackMetres) && w.writeF32(p.knockbackSeconds);
    }

    inline bool readPawnDamage(PacketReader& r, PawnDamagePayload& p)
    {
        uint8_t pad = 0;
        return r.readU32(p.targetNetId) && r.readU32(p.sourceNetId) && r.readU8(p.type) && r.readU8(p.part) && r.readU8(p.statusId) && r.readU8(p.teamSource) && r.readU32(p.flags) &&
               r.readU8(p.skipHitReaction) && r.readU8(pad) && r.readU8(pad) && r.readU8(pad) && r.readF32(p.amount) && r.readF32(p.poiseDamage) && r.readF32(p.armorPen) && r.readF32(p.hx) &&
               r.readF32(p.hy) && r.readF32(p.hz) && r.readF32(p.dx) && r.readF32(p.dy) && r.readF32(p.dz) && r.readF32(p.statusMagnitude) && r.readF32(p.statusDuration) &&
               r.readF32(p.knockbackMetres) && r.readF32(p.knockbackSeconds);
    }

    constexpr uint32_t kAttackRequestBytes = 52;

    // NetAttackRequest in wire form. `tick` is the host tick the client was looking at.
    struct AttackRequestPayload
    {
        uint8_t  kind        = 0;
        uint8_t  part        = 0;
        uint8_t  flags       = 0;
        uint8_t  seq         = 0; // client's request number, echoed in HitEvent or AttackReject
        uint32_t targetNetId = 0;
        uint32_t tick        = 0;
        float    ox = 0.f, oy = 0.f, oz = 0.f; // aim origin
        float    ax = 0.f, ay = 0.f, az = 0.f; // aim direction
        float    hx = 0.f, hy = 0.f, hz = 0.f; // hit point
        float    amount = 0.f;
    };

    inline bool writeAttackRequest(PacketWriter& w, const AttackRequestPayload& p)
    {
        return w.writeU8(p.kind) && w.writeU8(p.part) && w.writeU8(p.flags) && w.writeU8(p.seq) && w.writeU32(p.targetNetId) && w.writeU32(p.tick) && w.writeF32(p.ox) &&
               w.writeF32(p.oy) && w.writeF32(p.oz) && w.writeF32(p.ax) && w.writeF32(p.ay) && w.writeF32(p.az) && w.writeF32(p.hx) && w.writeF32(p.hy) && w.writeF32(p.hz) &&
               w.writeF32(p.amount);
    }

    inline bool readAttackRequest(PacketReader& r, AttackRequestPayload& p)
    {
        return r.readU8(p.kind) && r.readU8(p.part) && r.readU8(p.flags) && r.readU8(p.seq) && r.readU32(p.targetNetId) && r.readU32(p.tick) && r.readF32(p.ox) && r.readF32(p.oy) &&
               r.readF32(p.oz) && r.readF32(p.ax) && r.readF32(p.ay) && r.readF32(p.az) && r.readF32(p.hx) && r.readF32(p.hy) && r.readF32(p.hz) && r.readF32(p.amount);
    }

    constexpr uint32_t kHitEventBytes = 44;

    // NetHitEvent in wire form.
    struct HitEventPayload
    {
        uint32_t targetNetId = 0;
        uint32_t sourceNetId = 0;
        uint8_t  kind        = 0;
        uint8_t  part        = 0;
        uint8_t  result      = 0;
        uint8_t  seq         = 0; // the AttackRequest this answers (0: not a reply)
        float    amount      = 0.f;
        float    health      = 0.f;
        float    hx = 0.f, hy = 0.f, hz = 0.f; // hit point
        float    dx = 0.f, dy = 0.f, dz = 0.f; // attacker to victim
    };

    inline bool writeHitEvent(PacketWriter& w, const HitEventPayload& p)
    {
        return w.writeU32(p.targetNetId) && w.writeU32(p.sourceNetId) && w.writeU8(p.kind) && w.writeU8(p.part) && w.writeU8(p.result) && w.writeU8(p.seq) && w.writeF32(p.amount) &&
               w.writeF32(p.health) && w.writeF32(p.hx) && w.writeF32(p.hy) && w.writeF32(p.hz) && w.writeF32(p.dx) && w.writeF32(p.dy) && w.writeF32(p.dz);
    }

    inline bool readHitEvent(PacketReader& r, HitEventPayload& p)
    {
        return r.readU32(p.targetNetId) && r.readU32(p.sourceNetId) && r.readU8(p.kind) && r.readU8(p.part) && r.readU8(p.result) && r.readU8(p.seq) && r.readF32(p.amount) &&
               r.readF32(p.health) && r.readF32(p.hx) && r.readF32(p.hy) && r.readF32(p.hz) && r.readF32(p.dx) && r.readF32(p.dy) && r.readF32(p.dz);
    }

    inline bool writeSnapshotHeader(PacketWriter& w, uint32_t serverTick, uint8_t count)
    {
        return w.writeU32(serverTick) && w.writeU8(count) && w.writeU8(0) && w.writeU8(0) && w.writeU8(0);
    }

    inline bool readSnapshotHeader(PacketReader& r, uint32_t& serverTick, uint8_t& count)
    {
        uint8_t pad = 0;
        return r.readU32(serverTick) && r.readU8(count) && r.readU8(pad) && r.readU8(pad) && r.readU8(pad);
    }

    inline bool writeSnapshotPose(PacketWriter& w, uint32_t netId, float px, float py, float pz, float qw, float qx, float qy, float qz)
    {
        return w.writeU32(netId) && w.writeF32(px) && w.writeF32(py) && w.writeF32(pz) && w.writeF32(qw) && w.writeF32(qx) && w.writeF32(qy) && w.writeF32(qz);
    }

    inline bool readSnapshotPose(PacketReader& r, uint32_t& netId, float& px, float& py, float& pz, float& qw, float& qx, float& qy, float& qz)
    {
        return r.readU32(netId) && r.readF32(px) && r.readF32(py) && r.readF32(pz) && r.readF32(qw) && r.readF32(qx) && r.readF32(qy) && r.readF32(qz);
    }

    constexpr uint32_t kAttackRejectBytes = 4;

    // The host refused request `seq`. `verdict` is the gameplay reason (Play AttackVerdict), or
    // kAttackRejectDropped when the network checks dropped it.
    struct AttackRejectPayload
    {
        uint8_t seq     = 0;
        uint8_t verdict = 0;
    };

    inline bool writeAttackReject(PacketWriter& w, const AttackRejectPayload& p)
    {
        return w.writeU8(p.seq) && w.writeU8(p.verdict) && w.writeU8(0) && w.writeU8(0);
    }

    inline bool readAttackReject(PacketReader& r, AttackRejectPayload& p)
    {
        uint8_t pad = 0;
        return r.readU8(p.seq) && r.readU8(p.verdict) && r.readU8(pad) && r.readU8(pad);
    }

    constexpr uint32_t kPawnVitalBytes = 8;

    // The owner's current pawn hp. 0 is dead. The host writes this onto the remote pawn for
    // targeting; it does not apply damage.
    struct PawnVitalPayload
    {
        uint32_t netId = 0;
        float    hp    = 0.f;
    };

    inline bool writePawnVital(PacketWriter& w, const PawnVitalPayload& p)
    {
        return w.writeU32(p.netId) && w.writeF32(p.hp);
    }

    inline bool readPawnVital(PacketReader& r, PawnVitalPayload& p)
    {
        return r.readU32(p.netId) && r.readF32(p.hp);
    }

} // namespace Dark

