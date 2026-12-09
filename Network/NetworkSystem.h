#pragma once

#include "ECS/Entity.h"
#include "Network/NetTypes.h"
#include "Network/Protocol.h"
#include "Network/Reliability.h"
#include "Network/Replication.h"
#include "Network/Transport.h"

#include <cstdint>
#include <memory>
#include <unordered_map>
#include <vector>

namespace Dark
{

    class World;
    class UdpSocket;

    class NetworkSystem
    {
    public:
        NetworkSystem();
        ~NetworkSystem();

        NetworkSystem(const NetworkSystem&)            = delete;
        NetworkSystem& operator=(const NetworkSystem&) = delete;

        // Non-owning. Must outlive this system until shutdown()/setTransport(nullptr).
        // nullptr → host()/join() create an owned UdpSocket.
        void setTransport(ITransport* transport);

        void setSpawnCallback(NetSpawnFn fn, void* user);
        void setDespawnCallback(NetDespawnFn fn, void* user);
        void setPeerCallback(NetPeerFn fn, void* user);
        // Either may be null. The host needs `read`; a client needs `apply`.
        void setPhysicsCallbacks(NetPhysicsReadFn read, NetPhysicsApplyFn apply, void* user);
        // Either may be null. The host needs `read`; a client needs `apply`.
        void setActorCallbacks(NetActorReadFn read, NetActorApplyFn apply, void* user);
        // Client: receives host-landed hits on the local pawn.
        void setPawnDamageCallback(NetPawnDamageFn fn, void* user);
        // Host only. Queues a reliable PawnDamage to the client that owns `pawn`. False when not
        // hosting, when `pawn` is not a client-owned replica, or when a value is not finite and bounded.
        bool sendPawnDamage(World& world, Entity pawn, const NetPawnDamage& damage);
        // Host: receives client attack requests that passed the network checks.
        void setAttackRequestCallback(NetAttackRequestFn fn, void* user);
        // Client only. Queues a reliable AttackRequest against `target`, a replicated host actor.
        // Stamps `request.tick` with the host tick being shown. False when not joined, when the
        // target is not replicated or is a pawn, or when a value is not finite and bounded.
        bool sendAttackRequest(World& world, Entity target, const NetAttackRequest& request);
        // Client: receives hits the host applied to replicated actors.
        void setHitEventCallback(NetHitEventFn fn, void* user);
        // Host only. Queues a reliable HitEvent to every verified client. `source` may be {}.
        bool broadcastHitEvent(World& world, Entity target, Entity source, const NetHitEvent& hit);
        // Host only. Tells client `to` that its request `seq` was refused (reliable AttackReject).
        bool sendAttackReject(ClientId to, uint8_t seq, uint8_t verdict);
        // Client: queues a reliable PawnVital for `pawn` with `hp` clamped to [0, kNetMaxPawnVitalHp].
        // The host accepts it only from that pawn's owner. False when not a client, `pawn` has no
        // net id, or `hp` is not finite.
        bool sendPawnVital(World& world, Entity pawn, float hp);
        // Client: sends only when the pawn has just died or been revived, or living hp changed by
        // at least kNetPawnVitalEpsilon, or this is the first report for the pawn.
        bool reportPawnVital(World& world, Entity pawn, float hp);
        // Host: receives an owner's PawnVital and writes it through this callback.
        void setPawnVitalCallback(NetPawnVitalFn fn, void* user);
        // Host: vitals dropped by the network checks since host().
        uint32_t pawnVitalsDropped() const { return m_vitalsDropped; }
        // Client: receives refusals of its own requests.
        void setAttackRejectCallback(NetAttackRejectFn fn, void* user);
        // Host: told of each new host tick, in order, so gameplay can keep per-tick history.
        void setHostTickCallback(NetHostTickFn fn, void* user);
        // Host: attack requests dropped by the network checks since host().
        uint64_t attackRequestsDropped() const { return m_attacksDropped; }
        void setSceneMode(uint8_t mode);
        void setWantsPawn(bool wants);
        void setPlayerName(const char* name);

        uint8_t  sceneMode() const { return m_sceneMode; }
        void     setContentHash(uint64_t hash) { m_contentHash = hash; }
        uint64_t contentHash() const { return m_contentHash; }
        bool    wantsPawn() const { return m_wantsPawn != 0; }

        bool host(uint16_t port = kNetDefaultPort); // Idle only. Injected ITransport: skip bind, ignore port.
        bool join(const Address& server);           // Idle only; async → Joining. Injected: skip bind.
        void disconnect();
        void shutdown(); // idempotent

        // LAN discovery (K25). Idle only. stopBrowse is idempotent; also called from host/join/shutdown.
        bool     browse();
        void     stopBrowse();
        uint32_t sessionCount() const;
        bool     sessionAt(uint32_t i, NetSessionInfo& out) const;

        NetRole  role() const { return m_role; }
        ClientId localClientId() const { return m_localId; }
        // Host: the current net tick. Client: 0.
        uint32_t serverTick() const { return m_role == NetRole::Host ? m_serverTick : 0u; }
        uint32_t peerCount() const;
        // Host: every peer slot, including one that passed the content-hash check but has not
        // echoed its token yet. Other roles: 0.
        uint32_t hostPeerSlotCount() const;
        bool     isConnected(ClientId id) const;
        bool     isValid() const;

        // Idle or Host. Client/Joining → false.
        // If already has NetworkedComponent → true (no second emplace).
        // If tagged count == 32 → false.
        // Idle: emplace with netId=0. host() assigns ids.
        // Host: assign NetId, queue Spawn if peers exist.
        bool registerEntity(World& world, Entity e, NetPrefab prefab, ClientId owner = ClientId::Host, uint32_t colorRgba8 = 0xFFFFFFFFu, uint16_t archetypeIndex = 0);
        // Unmap, Host-queue Despawn if netId!=0, NetDespawnFn, destroyEntity.
        // No-op if !has<NetworkedComponent>. Apps do not also destroyEntity.
        void unregisterEntity(World& world, Entity e);
        // Same unmap as unregisterEntity, but the entity stays alive in the world and the
        // despawn callback (NetDespawnFn) is not called.
        void unregisterEntityKeepAlive(World& world, Entity e);

        Entity entityFor(NetId id) const; // Entity{} if unknown
        NetId  netIdFor(Entity e) const;  // NULL_NET_ID if unknown
        Entity localPawn() const;         // owner==local && (PlayerPawn || Player2D); else {}

        void poll(World& world, float dt);
        void flush(World& world, float dt);

        float   rttMs(ClientId id) const;
        Address boundAddress() const;

        // Fractional tick the client samples at. Valid after the first snapshot of a session.
        double renderTick() const { return m_renderTick; }
        bool   hasRenderTick() const { return m_hasRenderTick; }

        // Seconds since the current session started; 0 while idle.
        double sessionSeconds() const { return m_now; }

        uint64_t packetsIn() const { return m_packetsIn; }
        uint64_t packetsOut() const { return m_packetsOut; }
        uint64_t bytesIn() const { return m_bytesIn; }
        uint64_t bytesOut() const { return m_bytesOut; }
        uint64_t packetsDropped() const { return m_packetsDropped; }
        uint64_t reliableResends() const;

    private:
        static constexpr uint32_t kInterpSlots = 8;

        struct Peer
        {
            ClientId           id               = ClientId::Invalid;
            Address            addr{};
            UUID               playerId{ 0ull };
            bool               wantsPawn        = false;
            // Host: false until a datagram echoes this peer's token. Unverified peers get only
            // ConnectAccept: no spawns, no Joined event, no snapshots, and ConnectRequest never
            // refreshes lastRecvSec, so they expire kNetJoinTimeoutSec after the first request.
            bool               tokenSeen        = false;
            ReliabilityChannel channel;
            double             lastRecvSec      = 0.0;
        };

        struct RateSlot
        {
            Address  addr{};
            uint32_t count       = 0;
            double   windowStart = 0.0;
            double   lastSec     = 0.0;
        };

        struct InterpPose
        {
            uint32_t tick = 0;
            float    px   = 0.f;
            float    py   = 0.f;
            float    pz   = 0.f;
            float    qw   = 1.f;
            float    qx   = 0.f;
            float    qy   = 0.f;
            float    qz   = 0.f;
        };

        struct InterpTrack
        {
            InterpPose slots[kInterpSlots]{};
            uint8_t    count      = 0;
            uint32_t   latestTick = 0;
            bool       hasLatest  = false;
        };

        struct PawnAccepted
        {
            float px      = 0.f;
            float py      = 0.f;
            float pz      = 0.f;
            double timeSec = 0.0;
            bool  has     = false;
        };

        ITransport* transport() const;
        bool        ensureSocket(uint16_t port);
        void        closeOwned();
        void        drainInjected();
        void        resetToIdle();
        void        logAddress(const char* prefix, const Address& addr) const;
        bool        allowPacket(const Address& src);
        void        warnDrop(const char* why);
        void        warnNan(const char* why);

        Peer*       findPeerByAddr(const Address& addr);
        const Peer* findPeerByAddr(const Address& addr) const;
        Peer*       findPeerById(ClientId id);
        const Peer* findPeerById(ClientId id) const;
        ClientId    allocateClientId() const;
        void        erasePeer(Peer* peer);
        void        notifyPeer(const Peer& peer, NetPeerEvent event);

        bool flushPeer(Peer& peer);
        bool sendRawUnreliable(const Address& dest, uint8_t opcode, const void* payload, uint32_t len, uint32_t token);
        bool sendRawUnreliableOn(ITransport* t, const Address& dest, uint8_t opcode, const void* payload, uint32_t len, uint32_t token);
        bool sendConnectRequest();
        bool sendAccept(Peer& peer);
        bool sendReject(const Address& dest, ConnectRejectReason reason);
        bool sendChallenge(const Address& dest, uint64_t cookie);
        bool sendDisconnectBurst(Peer& peer, uint8_t reason);
        bool sendHeartbeat(Peer& peer, uint32_t tick);
        bool buildSnapshot(World& world, uint8_t* buf, uint32_t cap, uint32_t& outSize);
        bool sendSnapshot(Peer& peer, const uint8_t* snapshot, uint32_t size);
        bool sendPawnState(Peer& peer, World& world);
        void collectPhysicsStates(World& world);
        void sendPhysicsStates(Peer& peer);
        void applyPhysicsState(World& world, const uint8_t* payload, uint32_t size);
        bool physicsDriven(NetId id) const;
        void collectActorStates(World& world);
        void sendActorStates(Peer& peer);
        void applyActorState(World& world, const uint8_t* payload, uint32_t size);
        void applyPawnDamage(World& world, const uint8_t* payload, uint32_t size);
        void applyAttackRequest(World& world, Peer& peer, const uint8_t* payload, uint32_t size);
        void applyHitEvent(World& world, const uint8_t* payload, uint32_t size);
        void applyAttackReject(World& world, const uint8_t* payload, uint32_t size);
        void applyPawnVital(World& world, Peer& peer, const uint8_t* payload, uint32_t size);

        void bindWorld(World& world);
        void assignIdleNetIds(World& world);
        void clearReplicaMaps();
        void destroyRemoteReplicas();
        void parkHostReplicas();
        bool queueSpawn(Peer& peer, World& world, Entity e, const NetworkedComponent& nc);
        void queueSpawnAllPeers(World& world, Entity e, const NetworkedComponent& nc);
        void queueDespawnAllPeers(NetId id);
        void queueJoinSpawns(Peer& peer, World& world);

        void handleDatagram(World& world, const Address& src, const uint8_t* data, uint32_t size);
        void handleConnectRequest(const Address& src, const uint8_t* payload, uint32_t size);
        void handleJoinPacket(World& world, Peer& peer, const uint8_t* data, uint32_t size);
        void handleConnectedPacket(World& world, Peer& peer, const uint8_t* data, uint32_t size);
        void onConnectAccept(Peer& peer, const uint8_t* payload, uint32_t size);
        void onConnectReject(const uint8_t* payload, uint32_t size);
        void onConnectChallenge(const uint8_t* payload, uint32_t size);
        uint64_t connectCookie(const Address& src, uint32_t slot) const;
        bool     cookieValid(const Address& src, uint64_t cookie) const;
        void applyDelivered(World& world, Peer& peer);
        void applyReliable(World& world, Peer& peer, uint8_t op, const std::vector<uint8_t>& payload);
        void applyUnreliable(World& world, Peer& peer, uint8_t op, const uint8_t* payload, uint32_t size);
        void applySpawn(World& world, const uint8_t* payload, uint32_t size);
        void applyDespawn(World& world, const uint8_t* payload, uint32_t size);
        void applySnapshot(World& world, const uint8_t* payload, uint32_t size);
        void applyPawnState(World& world, Peer& peer, const uint8_t* payload, uint32_t size);
        void writeInterp(World& world);
        void advanceRenderClock(float dt);
        void resetRenderClock();
        void pushInterpSlot(NetId id, uint32_t tick, float px, float py, float pz, float qw, float qx, float qy, float qz);
        bool sampleInterp(const InterpTrack& tr, double renderTick, InterpPose& out) const;
        void rememberPawnPose(NetId id, float px, float py, float pz);
        void teardownEntity(World& world, Entity e, NetId id, bool queueDespawn, bool destroyEntity = true);

        void dropPeer(Peer& peer, bool notifyLeft, bool sendDisconnect, uint8_t disconnectReason);
        void failJoin(const char* why);
        void checkPeerTimeouts();
        void checkPendingOverflow();
        void admitPeer(World& world, Peer& peer);
        uint32_t newPeerToken() const;
        bool     makeRateSlot(const Address& src);

        ITransport* discoveryTransport() const;
        void        startBeacon(uint16_t gamePort);
        void        stopBeacon();
        void        tickBeacon(float dt);
        bool        sendBeacon();
        void        pollBrowse(float dt);
        void        applyBeacon(const Address& src, const uint8_t* payload, uint32_t size);
        void        ageSessions(float dt);

        NetRole     m_role     = NetRole::Idle;
        ClientId    m_localId  = ClientId::Invalid;
        ITransport* m_injected = nullptr;
        World*      m_world    = nullptr;

        std::unique_ptr<UdpSocket>         m_owned;
        std::unique_ptr<UdpSocket>         m_discovery; // browse bind :26161, or host beacon send (ephemeral)
        std::vector<std::unique_ptr<Peer>> m_peers;
        std::vector<RateSlot>              m_rates;
        std::vector<NetSessionInfo>        m_sessions;

        NetSpawnFn   m_spawnFn    = nullptr;
        void*        m_spawnUser  = nullptr;
        NetDespawnFn m_despawnFn  = nullptr;
        void*        m_despawnUser = nullptr;
        NetPeerFn    m_peerFn     = nullptr;
        NetPhysicsReadFn  m_physReadFn  = nullptr;
        NetPhysicsApplyFn m_physApplyFn = nullptr;
        void*             m_physUser    = nullptr;
        NetActorReadFn    m_actorReadFn      = nullptr;
        NetActorApplyFn   m_actorApplyFn     = nullptr;
        void*             m_actorUser        = nullptr;
        NetPawnDamageFn   m_pawnDamageFn     = nullptr;
        void*             m_pawnDamageUser   = nullptr;
        NetAttackRequestFn m_attackFn        = nullptr;
        void*              m_attackUser      = nullptr;
        NetHitEventFn      m_hitFn           = nullptr;
        void*              m_hitUser         = nullptr;
        NetAttackRejectFn  m_rejectFn        = nullptr;
        void*              m_rejectUser      = nullptr;
        NetHostTickFn      m_hostTickFn      = nullptr;
        void*              m_hostTickUser    = nullptr;
        NetPawnVitalFn     m_vitalFn         = nullptr;
        void*              m_vitalUser       = nullptr;
        bool               m_pawnVitalSent   = false;
        float              m_pawnVitalHp     = 0.f;
        uint32_t           m_vitalsDropped   = 0;
        uint64_t           m_attacksDropped  = 0;
        void*        m_peerUser   = nullptr;

        uint32_t m_sessionToken = 0; // Client only; the host keeps one token per Peer channel.
        uint64_t m_joinCookie   = 0; // Client only; last ConnectChallenge, echoed in ConnectRequest.
        // Host only: HMAC key for connect cookies, fresh from SecureRandom on every host().
        uint8_t  m_cookieKey[32]{};
        uint32_t m_serverTick   = 0;
        uint32_t m_echoTick     = 0;
        uint16_t m_rawSeq       = 0;
        uint8_t  m_sceneMode    = 0;
        uint8_t  m_wantsPawn    = 1;
        uint64_t m_contentHash  = 0;
        char     m_name[32]{};
        UUID     m_playerId{ 0ull };
        Address  m_serverAddr{};

        NetId                                m_nextNetId = 1;
        std::unordered_map<NetId, EntityID>  m_netToEntity;
        std::unordered_map<EntityID, NetId>  m_entityToNet;
        std::unordered_map<NetId, InterpTrack>   m_interp;
        std::unordered_map<NetId, PawnAccepted> m_pawnLast;
        // Host: props that were awake at the last net tick (so the next sleep sends a rest pose).
        std::unordered_map<NetId, bool>      m_physAwake;
        std::vector<PhysicsStateEntry>       m_physOut; // awake entries for the current net tick
        // Client: newest accepted host tick per prop, and whether the app drives it.
        struct PhysicsApplied
        {
            uint32_t tick   = 0;
            bool     driven = false;
        };
        std::unordered_map<NetId, PhysicsApplied> m_physIn;
        // Host: actor entries for the current net tick, and which actors were dead at the last one
        // (so a death goes out once more, reliably).
        std::vector<ActorStateEntry>         m_actorOut;
        std::unordered_map<NetId, bool>      m_actorDead;
        // Client: newest host tick applied per actor.
        std::unordered_map<NetId, uint32_t>  m_actorIn;
        std::vector<EntityID>               m_idScratch;
        uint32_t                             m_latestRecvTick = 0;
        bool                                 m_hasRecvTick    = false;
        // Playback tick: latestRecvTick - delay, advanced by dt * kNetTickHz each flush.
        double                               m_renderTick     = 0.0;
        bool                                 m_hasRenderTick  = false;

        // Seconds since this session started. Double so the step stays sub-millisecond; reset with the session.
        double   m_now               = 0.0;
        float    m_joinTimeoutAccum  = 0.f;
        float    m_joinRetryAccum    = 0.f;
        float    m_netAccum          = 0.f;
        float    m_beaconAccum       = 0.f;
        double   m_lastMagicWarnSec  = -1.0;
        double   m_lastDropWarnSec   = -1.0;
        double   m_lastNanWarnSec    = -1.0;
        uint16_t m_beaconHostPort    = 0;
        bool     m_browsing          = false;
        bool     m_beaconing         = false;
        bool     m_browseFailed      = false;

        uint64_t m_packetsIn       = 0;
        uint64_t m_packetsOut      = 0;
        uint64_t m_bytesIn         = 0;
        uint64_t m_bytesOut        = 0;
        uint64_t m_packetsDropped  = 0;
        uint64_t m_reliableResends = 0;
    };

} // namespace Dark
