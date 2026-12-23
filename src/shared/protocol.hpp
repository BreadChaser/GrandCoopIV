#pragma once
#include <cstdint>
#include <cstring>

namespace gciv {

static constexpr uint32_t PROTO_MAGIC   = 0x47434956u; // "GCIV"
static constexpr uint16_t PROTO_VERSION = 1;
static constexpr uint16_t DEFAULT_PORT  = 4498;
static constexpr int MAX_PACKET_BYTES   = 1380; // Safe below Ethernet/VPN MTU

enum class MsgType : uint8_t {
    // Session / transport
    Hello           = 1,   // C->S: username, episode, build
    Welcome         = 2,   // S->C: playerId, hostId, isHost, serverName
    Ping            = 3,   // C->S: clientTimeMs
    Pong            = 4,   // S->C: clientTimeMs
    Disconnect      = 5,   // C->S or S->C: reason
    Ack             = 6,   // Both: ackSeq for reliable packets

    // Roster & roles
    PlayerJoin      = 10,  // S->C: playerId, username, isHost
    PlayerLeave     = 11,  // S->C: playerId
    RoleUpdate      = 12,  // S->C: hostPlayerId, hostUsername
    HostSwapReq     = 13,  // C->S: mode (0=CLAIM, 1=PASS)

    // High-rate gameplay state (unreliable sequenced)
    PlayerState     = 20,  // C->S->C: local player transform, anim/combat, vehicle/seat
    WorldState      = 21,  // Host->S->Partners: weather, time, wanted, mission, cutscene, blips
    VehicleBatch    = 22,  // Host->S->Partners (or Partner-driven): synced vehicles
    PedBatch        = 23,  // Host->S->Partners: synced mission/combat peds
    MissionCamera   = 24,  // Host->S->Partners: optional scripted-camera view (or stop)

    // Combat & events (reliable)
    BulletShot      = 30,  // C->S->C: muzzle pos -> impact pos, weaponHash
    EntityDamage    = 31,  // Partner->Host or Host->current driver: netId, isVehicle, damage, weaponHash, headshot
    CoopCmd         = 32,  // Bidirectional co-op command (Wingman, Summon, CutsceneStop, Toast)
    CutsceneEvent   = 33,  // Host->S->Partners: active/stopped, name, regroup coords, vehNetId, seat
    PlayerHit       = 34,  // Any->S->target: observed friendly-fire hit

    // Partner Character Studio (reliable, persisted on server)
    CharProfileReq  = 40,  // C->S: request own profile + all peers' active profiles
    CharProfileSave = 41,  // C->S: save profile & broadcast to peers
    CharProfileData = 42,  // S->C: playerId (0=self load), CharProfilePayload

    // Debug telemetry (optional when DebugTelemetry=true)
    TelemetryLog    = 50,  // C->S: short diagnostic line

    // Hot-reloadable client payload streaming (server -> client on join & live update)
    ClientManifestReq  = 60, // C->S: request server's client file manifest
    ClientManifestResp = 61, // S->C: payload hash, byte size, chunk count
    ClientChunkReq     = 62, // C->S: request a burst of chunks [startChunk .. startChunk+count)
    ClientChunkData    = 63, // S->C: raw chunk bytes (up to 1200 bytes)
    ClientUpdateNotify = 64, // S->C (reliable): new GrandCoopIV.Client.dll detected on server
};

enum MsgFlags : uint8_t {
    FLAG_NONE     = 0,
    FLAG_RELIABLE = 1 << 0,
};

enum ServerFeatures : uint16_t {
    SF_PLAYER_DAMAGE = 1u << 0,
};

enum PlayerFlags : uint32_t {
    PF_NONE         = 0,
    PF_DEAD         = 1u << 0,
    PF_DUCKING      = 1u << 1,
    PF_AIMING       = 1u << 2,
    PF_SHOOTING     = 1u << 3,
    PF_IN_VEHICLE   = 1u << 4,
    PF_ON_FOOT_RUN  = 1u << 5,
    PF_ON_FOOT_SPRINT = 1u << 6,
    PF_JUMPING      = 1u << 7,
    PF_IN_CUTSCENE  = 1u << 8,
    PF_MELEE        = 1u << 9,
    PF_IN_COVER     = 1u << 10,
    PF_RAGDOLL      = 1u << 11,
    PF_CLIMBING     = 1u << 12,
    PF_EXPLICIT_ANIM = 1u << 13,
    PF_PLAYER_DAMAGE = 1u << 14, // reserved field carries the current life number
    PF_MELEE_TARGET  = 1u << 15, // aim vector contains the locked melee target
    PF_RELOADING     = 1u << 16,
};

enum VehicleFlags : uint16_t {
    VF_NONE         = 0,
    VF_LIGHTS_ON    = 1u << 0,
    VF_HANDBRAKE    = 1u << 1, // was "high beams", never sent before 1.0.13
    VF_BRAKELIGHTS  = 1u << 2,
    VF_SIREN_ON     = 1u << 3,
    VF_ENGINE_ON    = 1u << 4,
    VF_DOORS_LOCKED = 1u << 5,
    VF_MISSION_CAR  = 1u << 6,
    VF_WINGMAN_CAR  = 1u << 7,
    VF_DEAD         = 1u << 8,
    VF_ON_FIRE      = 1u << 9,
};

enum PedFlags : uint16_t {
    NPF_NONE        = 0,
    NPF_DEAD        = 1u << 0,
    NPF_IN_COMBAT   = 1u << 1,
    NPF_SHOOTING    = 1u << 2,
    NPF_MISSION_PED = 1u << 3,
    NPF_HOSTILE     = 1u << 4,
    NPF_IN_VEHICLE  = 1u << 5,
    NPF_ENEMY       = 1u << 7, // surely against the players: marked red or has hurt one of them
    NPF_RAGDOLL     = 1u << 6,
    NPF_SITTING     = 1u << 8, // on a chair or bench
};

enum class CoopCmdKind : uint8_t {
    SpawnWingmanReq   = 1, // Partner->Host: request synced Wingman ride near Host
    WingmanReady      = 2, // Host->Partner: netVehId + pos (targetPlayerId set)
    SummonAll         = 3, // Any->All: warp to sender coords (or free seat)
    HostSwitchRegroup = 4, // Host->Partners: smooth fade regroup to coords
    SwapSeatsReq      = 5, // Partner/Host: request driver/passenger swap
    NotifyToast       = 6, // S->C: display notification text
    ExplosionSync     = 7, // Any->All: relayed explosion (x,y,z; flag=explosionType; netId=sourcePlayerId)
    ClearWanted       = 8, // Any->All: broadcast clear wanted stars for all players
    RadioSync         = 9, // Driver->All: shared vehicle radio change (netId=vehNetId; flag=stationIndex)
    BugReport         = 10,// Client->Server: F10 live diagnostic snapshot (x,y,z + summary text)
    SyncTelemetry     = 11,// Client->Server: periodic 3s world snapshot for automatic Host-vs-Partner diffing
};

#pragma pack(push, 1)

struct PacketHeader {
    uint32_t magic;
    uint16_t version;
    uint8_t  type;
    uint8_t  flags;
    uint32_t seq;
    uint32_t senderId; // Assigned by server (0 on Hello)
};

struct HelloPayload {
    char     username[32];
    uint8_t  episode; // 0 = GTA IV, 1 = TLaD, 2 = TBoGT
    uint8_t  reserved[3];
};

struct WelcomePayload {
    uint32_t playerId;
    uint32_t hostPlayerId;
    uint8_t  isHost;
    uint8_t  maxPlayers;
    uint16_t reserved;    // ServerFeatures
    char     serverName[48];
};

struct PingPayload {
    uint32_t clientTimeMs;
};

struct AckPayload {
    uint32_t ackSeq;
};

struct PlayerJoinPayload {
    uint32_t playerId;
    uint8_t  isHost;
    uint8_t  episode;
    uint16_t reserved;
    char     username[32];
};

struct PlayerLeavePayload {
    uint32_t playerId;
};

struct RoleUpdatePayload {
    uint32_t hostPlayerId;
    char     hostUsername[32];
};

struct HostSwapReqPayload {
    uint8_t mode; // 0 = CLAIM, 1 = PASS
    uint8_t reserved[3];
};

struct PlayerStatePayload {
    uint32_t playerId;
    uint32_t timestampMs;
    uint32_t modelHash;
    uint32_t weaponHash;
    uint32_t flags;
    float    posX, posY, posZ;
    float    velX, velY, velZ;
    float    heading;
    float    aimX, aimY, aimZ;
    int16_t  health;
    int16_t  armor;
    uint32_t vehNetId;     // 0 if on foot
    int8_t   seatIndex;    // -1 = driver, 0..3 = passenger
    uint8_t  episode;
    uint16_t reserved;
};

struct MissionCameraPayload {
    float posX, posY, posZ;
    float rotX, rotY, rotZ;
    float fov;
    uint8_t active;
    uint8_t episode;
    uint16_t reserved;
};

static_assert(sizeof(MissionCameraPayload) == 32, "MissionCamera wire size");

struct SyncedBlipData {
    float   x, y, z;
    uint8_t color;
    uint8_t sprite;
    uint8_t isMission;
    uint8_t reserved;
};

static constexpr int MAX_SYNCED_BLIPS = 12;

struct WorldStatePayload {
    uint32_t timestampMs;
    uint8_t  weather;
    uint8_t  hour;
    uint8_t  minute;
    uint8_t  wantedLevel;
    uint8_t  episode;
    uint8_t  inMission;
    uint8_t  blipCount;
    uint8_t  reserved;
    char     missionHint[48];
    SyncedBlipData blips[MAX_SYNCED_BLIPS];
};

struct SyncedVehicleData {
    uint32_t netId;
    uint32_t modelHash;
    uint32_t ownerPlayerId; // 0 = Host world car, else driving/wingman playerId
    uint16_t flags;
    uint8_t  color1;
    uint8_t  color2;
    uint8_t  color3;
    uint8_t  color4;
    int8_t   seatCount;
    uint8_t  reserved;
    float    posX, posY, posZ;
    float    velX, velY, velZ;
    float    qx, qy, qz, qw;
    float    steerAngle;
    float    engineHealth;
};

static constexpr int MAX_VEHICLES_PER_BATCH = 16;

struct VehicleBatchPayload {
    uint32_t timestampMs;
    uint8_t  count;
    uint8_t  isFullSnapshot; // 1 = authoritative full list from Host
    uint16_t reserved;
    SyncedVehicleData vehicles[MAX_VEHICLES_PER_BATCH];
};

struct SyncedPedData {
    uint32_t netId;
    uint32_t modelHash;
    uint32_t weaponHash;
    uint16_t flags;
    int16_t  health;
    float    posX, posY, posZ;
    float    velX, velY, velZ;
    float    heading;
    float    aimX, aimY, aimZ;
    uint32_t vehNetId;
    int8_t   seatIndex;
    uint8_t  reserved[3]; // Mission outfit: component + 1 (0 = absent), drawable, texture
};

static constexpr int MAX_PEDS_PER_BATCH = 20;

struct PedBatchPayload {
    uint32_t timestampMs;
    uint8_t  count;
    uint8_t  isFullSnapshot;
    uint16_t reserved;
    SyncedPedData peds[MAX_PEDS_PER_BATCH];
};

struct BulletShotPayload {
    uint32_t shooterPlayerId;
    uint32_t weaponHash;
    float    fromX, fromY, fromZ;
    float    toX, toY, toZ;
};

struct EntityDamagePayload {
    uint32_t attackerPlayerId;
    uint32_t targetNetId;
    uint32_t weaponHash;
    int16_t  damage;
    uint8_t  isVehicle;
    uint8_t  isHeadshot;
};

enum class PlayerHitKind : uint8_t { Melee = 1, Bullet, Vehicle, Explosion };

struct PlayerHitPayload {
    uint32_t targetPlayerId;
    uint16_t life;
    uint8_t kind;
    uint8_t damage;
};

static_assert(sizeof(PlayerHitPayload) == 8, "PlayerHit wire size");

struct CoopCmdPayload {
    uint8_t  kind;           // CoopCmdKind
    uint8_t  flag;           // e.g. inVehicle
    int8_t   seatIndex;
    uint8_t  reserved;
    uint32_t targetPlayerId; // 0 = broadcast/Host
    uint32_t netId;          // e.g. Wingman vehicle netId
    float    x, y, z;
    char     text[64];
};

struct CutsceneEventPayload {
    uint8_t  active;         // 1 = started, 0 = stopped/skipped
    uint8_t  hostInVehicle;
    int8_t   freeSeatIndex;  // -2 if none
    uint8_t  reserved;
    uint32_t hostVehNetId;
    float    posX, posY, posZ;
    char     cutsceneName[48];
};

// GTA IV Multiplayer character variations (M_Y_MULTIPLAYER / F_Y_MULTIPLAYER)
// Components 0..10 (HEAD, UPPR, LOWR, ACCS, HAND, FEET, JACKET, HAIR, SUSE, TEETH, FACE)
// Props 0..2 (HAT, GLASSES, EARS)
struct CharProfilePayload {
    uint32_t playerId;       // 0 on save/self-load; server fills senderId on broadcast
    uint8_t  enabled;        // 1 = Custom MP character (Partners only), 0 = Story Protagonist
    uint8_t  gender;         // 0 = Male (M_Y_MULTIPLAYER), 1 = Female (F_Y_MULTIPLAYER)
    uint8_t  compDraw[11];
    uint8_t  compTex[11];
    int8_t   propDraw[3];    // -1 = None
    uint8_t  propTex[3];
    uint8_t  reserved[2];
};

struct TelemetryLogPayload {
    char message[192];
};

static constexpr uint16_t LOADER_ABI_VERSION  = 1;
static constexpr uint16_t PAYLOAD_CHUNK_BYTES = 1200;

struct ClientManifestReqPayload {
    uint64_t cachedHash;
    uint16_t loaderAbiVersion;
    uint16_t reserved;       // file ID: 0 = GrandCoopIV.Client.dll (legacy), 1 = GrandCoopIV.asi
};

struct ClientManifestRespPayload {
    uint64_t payloadHash;
    uint32_t totalBytes;
    uint32_t totalChunks;
    uint16_t chunkSize;
    uint8_t  hasPayload;     // 1 = server hosts requested file, 0 = none available
    uint8_t  reserved;       // echo file ID (legacy servers always return 0)
    char     serverName[48];
};

struct ClientChunkReqPayload {
    uint64_t payloadHash;
    uint32_t startChunk;
    uint16_t count;          // burst size (1..16)
    uint16_t reserved;
};

struct ClientChunkDataPayload {
    uint64_t payloadHash;
    uint32_t chunkIndex;
    uint16_t dataLen;
    uint16_t reserved;
    uint8_t  data[PAYLOAD_CHUNK_BYTES];
};

struct ClientUpdateNotifyPayload {
    uint64_t newPayloadHash;
    uint32_t totalBytes;
    uint32_t totalChunks;
};

#pragma pack(pop)

static_assert(sizeof(PacketHeader) + sizeof(VehicleBatchPayload) <= MAX_PACKET_BYTES, "VehicleBatch exceeds MTU");
static_assert(sizeof(PacketHeader) + sizeof(PedBatchPayload) <= MAX_PACKET_BYTES, "PedBatch exceeds MTU");
static_assert(sizeof(PacketHeader) + sizeof(WorldStatePayload) <= MAX_PACKET_BYTES, "WorldState exceeds MTU");
static_assert(sizeof(PacketHeader) + sizeof(ClientChunkDataPayload) <= MAX_PACKET_BYTES, "ClientChunkData exceeds MTU");

inline uint64_t ComputeFnv1a64(const uint8_t* data, size_t len) {
    uint64_t h = 14695981039346656037ULL;
    for (size_t i = 0; i < len; ++i) {
        h ^= static_cast<uint64_t>(data[i]);
        h *= 1099511628211ULL;
    }
    return h;
}

} // namespace gciv
