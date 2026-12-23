// Meshtastic compatibility (1.34): the packets a Meshtastic node sends and understands on the air, on its public
// default channel, written for NightGlass from the protocol's published field numbers and wire layout (no Meshtastic
// code is used). Pure logic.
//
// On the air: a 16-byte header (to, from, packet id, flags, channel hash, next hop, relay node; little endian), then a
// Data message encrypted with AES-CTR under the channel key. The default channel ("LongFast", key index 1) uses a
// public key, so this is about being heard and seen by Meshtastic users, not about secrecy; NightGlass's own channel
// word stays separate (lib/cpcore/meshlink.h).
#pragma once
#include <stdint.h>

static const uint32_t MT_BROADCAST = 0xFFFFFFFFu;
static const int MT_HEADER = 16;
static const int MT_FRAME_MAX = 255;                 // what the radio takes
static const int MT_DATA_PAYLOAD_MAX = 233;          // Data.payload, as Meshtastic limits it
enum MtPort : uint32_t {
    MT_PORT_TEXT = 1, MT_PORT_ALERT = 11, MT_PORT_POSITION = 3, MT_PORT_WAYPOINT = 8, MT_PORT_NODEINFO = 4, MT_PORT_ROUTING = 5, MT_PORT_ADMIN = 6, MT_PORT_TELEMETRY = 67,
    MT_PORT_TRACEROUTE = 70,
};
enum MtRole : uint32_t { MT_ROLE_CLIENT = 0, MT_ROLE_CLIENT_MUTE = 1 };
static const uint32_t MT_REBROADCAST_LOCAL_ONLY = 2;  // (1.44) Config.DeviceConfig.RebroadcastMode
static const uint32_t MT_HW_PRIVATE = 255;           // HardwareModel PRIVATE_HW: a build of one's own
static const uint32_t MT_HW_CARDPUTER_ADV = 112;     // (1.41) HardwareModel M5STACK_CARDPUTER_ADV (Meshtastic protobufs 2.8.3)

struct MtKey {
    uint8_t k[32];
    int len;                                         // 16 or 32; 0 = no encryption
};
void mtDefaultKey(MtKey* k);                         // the public default (PSK index 1)
// The key a channel's psk bytes stand for: 0 bytes or {0}: none; {1..255}: the default family; 16 or 32: as given.
bool mtKeyFromPsk(const uint8_t* psk, int len, MtKey* k);
uint8_t mtChannelHash(const char* name, const MtKey* k);
void mtCrypt(const MtKey* k, uint32_t from, uint32_t id, uint8_t* buf, int len);   // CTR: the same both ways

struct MtData {
    uint32_t portnum;
    uint8_t payload[MT_DATA_PAYLOAD_MAX];
    int len;
    bool wantResponse;
    uint32_t dest, source, requestId, replyId, emoji;
    bool hasBitfield;
    bool mark;                                       // (1.47.1) see again
    uint32_t bitfield;
    // (1.45) Data.xeddsa_signature (field 10, Meshtastic 2.8): 64 bytes when signed; another length (or -1, not a
    // byte string) is malformed. Written only when sigLen is 64.
    int sigLen;
    uint8_t sig[64];
    // (1.47.1) NightGlass's own mark (field MT_AGAIN_FIELD, which others skip): only inside private texts. again 0: "a text
    // sent again under a new packet id is known here"; else the id of the text this packet is another try of.
    uint32_t again;
};
static const int MT_AGAIN_FIELD = 1471;              // in Data, and with the value 1 in User and in Routing
int mtDataEncode(const MtData* d, uint8_t* out, int cap);       // bytes written, 0 if it does not fit
bool mtDataDecode(const uint8_t* in, int len, MtData* d);

// (1.45) What a Meshtastic 2.8 signature covers (CryptoEngine.cpp, buildSigningBuffer, signing version 1): one byte 1;
// from, id, to, portnum, request_id, reply_id, emoji and the bitfield (0 when absent) as 32-bit little-endian; a flags
// byte (1: want_response, 2: the bitfield present); the payload. Bytes written (34 + payload), 0 if cap is too small.
static const int MT_SIGNED_HEADER = 34;
static const uint32_t MT_SIG_POLICY_BALANCED = 1;    // Config.SecurityConfig.PacketSignaturePolicy (2.8)
static const int MT_SIG_SIZE = 64;
int mtSignedBytes(uint32_t from, uint32_t id, uint32_t to, const MtData* d, uint8_t* out, int cap);
// CRC-32 (IEEE 802.3, as zlib's): a Meshtastic 2.8 node number is the CRC-32 of its public key
uint32_t mtCrc32(const uint8_t* p, int n);

struct MtUser {
    char id[12];                                     // "!a1b2c3d4"
    char longName[40];
    char shortName[5];                               // up to 4 characters
    uint32_t hwModel;
    uint32_t role;
    bool licensed;
    bool again;                                      // (1.47.1) MT_AGAIN_FIELD: this node knows a text sent again (MtData.mark)
    bool hasUnmsg, unmsg;                            // (1.46) is_unmessagable: "do not write to me" (hasUnmsg: given)
    uint8_t publicKey[32];
    int publicKeyLen;
};
int mtUserEncode(const MtUser* u, uint8_t* out, int cap);
bool mtUserDecode(const uint8_t* in, int len, MtUser* u);

struct MtPosition {
    bool hasLat, hasLon, hasAlt;
    int32_t latI, lonI;                              // degrees x 1e7
    int32_t alt;                                     // m
    uint32_t time;                                   // Unix seconds (0 = unknown)
    uint32_t precisionBits;                          // 0 = not sent; 32 = full
};
int mtPositionEncode(const MtPosition* p, uint8_t* out, int cap);
bool mtPositionDecode(const uint8_t* in, int len, MtPosition* p);

// (1.41) A traceroute (RouteDiscovery, port 70): the nodes a request passed towards its destination and their SNR
// (dB x 4; -128 = not known), then the same on the way back. Up to 8 each, as Meshtastic keeps; more does not decode.
static const int MT_ROUTE_MAX = 8;
static const int8_t MT_SNR_UNKNOWN = -128;
static const uint32_t MT_HOP_UNKNOWN = 0xFFFFFFFFu;
struct MtRoute {
    uint32_t towards[MT_ROUTE_MAX], back[MT_ROUTE_MAX];
    int8_t snrTowards[MT_ROUTE_MAX], snrBack[MT_ROUTE_MAX];
    int nTowards, nSnrTowards, nBack, nSnrBack;
};
int mtRouteEncode(const MtRoute* r, uint8_t* out, int cap);
bool mtRouteDecode(const uint8_t* in, int len, MtRoute* r);
// As Meshtastic's traceroute: hops the packet took that added nothing (older relays) become "unknown", then this
// device's SNR (and, unless it is the packet's destination or its origin, its number).
void mtRouteStep(MtRoute* r, bool towards, int hopsTaken, float snr, uint32_t addNode);

struct MtAir {
    uint32_t to, from, id;
    uint8_t hopLimit, hopStart;                      // 0..7
    bool wantAck, viaMqtt;
    uint8_t chHash, nextHop, relay;
    uint8_t body[MT_FRAME_MAX - MT_HEADER];          // encrypted Data
    int bodyLen;
};
int mtAirEncode(const MtAir* a, uint8_t* frame, int cap);
bool mtAirDecode(const uint8_t* frame, int len, MtAir* a);

// Seal: encode `d`, encrypt it under `k` into `a` (its header fields as set). Open: the reverse; false if the channel
// hash differs or what comes out is not a Data message.
bool mtSeal(const MtKey* k, MtAir* a, const MtData* d);
bool mtOpen(const MtKey* k, uint8_t chHash, const MtAir* a, MtData* d);

// A node number from 6 MAC bytes (Meshtastic uses the last four) and the matching user id and short name.
uint32_t mtNodeNum(const uint8_t mac[6]);
void mtUserId(uint32_t num, char out[12]);
void mtShortName(uint32_t num, char out[5]);         // the last 4 hex digits, as Meshtastic does by default
// (1.41) The names this device takes, from its keyboard or from the phone app: printable ASCII (the screen draws only
// that), a long name of 1 to 39 characters not starting with a space, a short name of 1 to 4 without spaces.
bool mtNameOk(const char* s);
bool mtShortOk(const char* s);
