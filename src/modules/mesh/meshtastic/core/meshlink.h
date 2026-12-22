#pragma once
// Mesh: text between two of these devices, carried by a public Meshtastic mesh.
//
// On the outside a packet is a Meshtastic packet, so that Meshtastic nodes pass it on: the 16-byte header, the
// channel encryption (AES-256 in counter mode) and a protobuf `Data` on the private port (256). On the inside
// it is our own small message with a keyed checksum, because Meshtastic's channel encryption has none.
// Layout and constants were taken from Meshtastic's firmware source: docs/superpowers/specs/2026-12-16-mesh-design.md.
//
//   header   to (4, always broadcast) | from (4) | id (4) | flags | channel hash | next hop | relay node      little-endian
//   flags    bits 0-2 hop limit, bit 3 want-ack (not used), bit 4 came through MQTT (refused), bits 5-7 hop start
//   payload  AES-256-CTR, nonce = id (4) | 0 (4) | from (4) | counter (4, big-endian), over:
//            08 80 02          Data.portnum = 256
//            12 <len> <bytes>  Data.payload:
//              'C' 'T' | type | name length | name | body | 8 bytes of HMAC-SHA256(mac key, from | id | all before)
//              body of a text:          message number (2) | text (1..200 printable characters)          (type 1, up to 1.25.2)
//              body of a note:          message number (2) | flags (1) | [time (4)] | [lat (4) | lon (4)] | text
//                                       (type 2 = confirmation, type 3 = note, from 1.26). Flags: 1 = the time it was written
//                                       is there (seconds since 2024-01-01 UTC), 2 = where (degrees x 1e7, signed), 4 = it is
//                                       only a location (its text is "(location)"). Nothing else may be set.
//              body of a confirmation:  node the message came from (4) | message number (2)
#include <stddef.h>
#include <stdint.h>

static const float ML_BW_KHZ = 250.0f;                    // Meshtastic "Long Fast", region US
static const int ML_SF = 11, ML_CR = 5, ML_SYNC = 0x2b, ML_PREAMBLE = 16;
static const int ML_HOPS = 3;                     // the hop limit to start with (a setting from 1.27.1: 1 to 7)
static const int ML_HOPS_MAX = 7;                 // (three bits in the Meshtastic header)
static const int ML_ACK_MORE = 7;                 // other messages a confirmation names besides its own (1.29.4)
static const int ML_NAME_MAX = 10, ML_TEXT_MAX = 200, ML_FRAME_MAX = 255, ML_HEADER = 16;
static const int ML_TX_FRAME_MAX = 249;          // (1.33) the longest packet this device sends: Meshtastic's own largest
#ifndef ML_T_SENDS
#define ML_T_SENDS 3                              // (tries in a text's first round; see ML_T_* below)
#endif
static const int ML_MSGS = 30, ML_SENDS = ML_T_SENDS;
// Hold and resend (1.28; 1.29.2; 1.29.4): a message not delivered after its ML_SENDS tries waits and is tried again by
// itself, one try at a time. While the other Cardputer has been heard within ML_HEARD_RECENT_MS: every
// ML_HELD_HEARD_MAX_MS (2 min) for its first ten such tries, then every 5 min. Otherwise backing off from
// ML_HELD_FIRST_MS to ML_HELD_MAX_MS. Sooner when the other Cardputer is heard (never two within a minute this way), and
// a few seconds after a confirmation comes back (the link works: the rest follow). At most ML_HOLDS such tries, and
// only within ML_HOLD_MS of being written.
#ifndef ML_T_HOLDS
#define ML_T_HOLDS 30
#endif
static const int ML_HOLDS = ML_T_HOLDS;
static const uint16_t ML_ID_GAP = 2000;               // (1.46) numbers left out after a restart: fixed, so that it takes over 100 restarts to come round
static const uint32_t ML_HELD_FIRST_MS = 120000, ML_HELD_MAX_MS = 900000;
// Each waiting message backs off on its own (ML_HELD_FIRST_MS, doubling, at most ML_HELD_MAX_MS after its last try);
// two waiting tries are at least 20 to 40 s apart while the other side has been heard within ML_HEARD_RECENT_MS, and
// further apart (the same back-off) when it has not.
#ifndef ML_T_ACK_COPIES
#define ML_T_ACK_COPIES 2
#endif
#ifndef ML_T_HEARD_MAX
#define ML_T_HEARD_MAX 120000
#endif
static const uint32_t ML_HELD_HEARD_MAX_MS = ML_T_HEARD_MAX;     // the longest back-off while the other side is heard
static const uint32_t ML_HEARD_RECENT_MS = 1200000;      // (position updates come every 10 or 15 minutes)
static const uint32_t ML_HOLD_MS = 24u * 3600u * 1000u;
// 1.29.1, after the field test of 16 December: room on the channel. At least this long (plus up to 1.5 s at random)
// between two packets of this device, so they do not land on top of the relays' copies of the one before; and when
// the other side is heard again, one waiting message goes out again (one try), not all of them, at most once a minute.
static const uint32_t ML_TX_GAP_MS = 2500;
#ifndef ML_T_TEXT_GAP
#define ML_T_TEXT_GAP 0                           // more room after one of this device's texts (for the nodes to pass it on)
#endif
static const uint32_t ML_TEXT_GAP_MS = ML_T_TEXT_GAP;
// Timing of the engine (1.29.2: set from the stress test, tools/mesh_stress.cpp; the ML_T_* macros are only for its
// parameter sweeps, the firmware uses the values here).
#ifndef ML_T_ACK_WAIT
#define ML_T_ACK_WAIT 1500
#endif
#ifndef ML_T_ACK_SPREAD
#define ML_T_ACK_SPREAD 2000
#endif
#ifndef ML_T_RETRY1
#define ML_T_RETRY1 20000
#endif
#ifndef ML_T_RETRY2
#define ML_T_RETRY2 60000
#endif
#ifndef ML_T_PACE
#define ML_T_PACE 20000
#endif
#ifndef ML_T_PACE_SPREAD
#define ML_T_PACE_SPREAD 20000
#endif
static const uint32_t ML_ACK_WAIT_MS = ML_T_ACK_WAIT, ML_ACK_SPREAD_MS = ML_T_ACK_SPREAD;   // a confirmation goes this long after
static const uint32_t ML_RETRY1_MS = ML_T_RETRY1, ML_RETRY2_MS = ML_T_RETRY2;             // a text's second and third tries
static const uint32_t ML_PACE_MS = ML_T_PACE, ML_PACE_SPREAD_MS = ML_T_PACE_SPREAD;       // between two waiting tries, other side about
static const uint32_t ML_RESUME_GAP_MS = 60000;
#define ML_CHANNEL_NAME "CPTools"
#define ML_SALT "cardputer-tools/mesh/v1"

struct MlKeys {
    uint8_t aes[32];     // channel key
    uint8_t mac[32];     // checksum key
    uint8_t hash;        // channel hash of ML_CHANNEL_NAME with the channel key
};
bool mlWordOk(const char* word);     // 4..16 printable characters, no spaces
bool mlTextOk(const char* text);     // 1..200 printable ASCII characters
void mlDeriveKeys(const char* word, MlKeys* out);

// The frequency Meshtastic nodes in the US use for a primary channel of this name on Long Fast ("LongFast": 906.875).
float mlFrequencyMhz(const char* primaryChannelName);
uint8_t mlChannelHash(const char* name, const uint8_t* key, size_t keyLen);

enum MlType : uint8_t { ML_TEXT = 1, ML_ACK = 2, ML_NOTE = 3 };
enum { ML_F_TIME = 1, ML_F_POS = 2, ML_F_LOC = 4, ML_F_UPDATE = 8, ML_F_SEEN = 16, ML_F_SOS = 32 };
static const uint8_t ML_F_KNOWN = 63;
// ML_F_SOS (1.33): the note is an SOS: the other Cardputer sounds its alarm. One text, tried and confirmed like any
// other (no repeats on a timer: the mesh is other people's). Sent with the flag only to a device known to read it.
#define ML_SOS_TEXT "SOS - I need help"
// ML_F_SEEN (1.33): the note also names the latest messages its sender has from one other device ("seen"): that
// device's number (ackFrom) and 1 to ML_SEEN_MAX message ids (more[]), after the time and place and before the text.
// Any text or position update then confirms too. Sent only to a device known to read it (mlPeerSeesAlong).
static const int ML_SEEN_MAX = 4;
// lastRx/lastTx.type of a position update (1.27): a note with ML_F_UPDATE, sent once, never confirmed, never
// part of the conversation.
static const uint8_t ML_UPDATE_TX = 4;
#define ML_LOCATION_TEXT "(location)"
// When and where a message was written (1.26). Fields not flagged are 0.
struct MlStamp {
    uint8_t flags;
    uint32_t sec;            // seconds since 2024-01-01 00:00 UTC
    int32_t latE7, lonE7;    // degrees x 1e7
};
double mlStampJd(uint32_t sec);
uint32_t mlJdToStampSec(double jd);           // 0 for a time before 2024
struct MlPacket {
    uint32_t from, id;
    uint8_t hopLimit, hopStart;
    uint8_t type;
    char name[ML_NAME_MAX + 1];
    uint16_t msgId;
    char text[ML_TEXT_MAX + 1];      // TEXT
    uint32_t ackFrom;                // ACK: whose message is confirmed
    uint8_t nMore;                   // ACK (1.29.4): and these other ones of theirs, received lately
    uint16_t more[7];
    MlStamp stamp;                   // NOTE: when and where it was written
};
int mlEncode(const MlKeys* keys, const MlPacket* p, uint8_t* out, int cap);          // length, or -1
bool mlDecode(const MlKeys* keys, const uint8_t* in, int len, MlPacket* out);        // true only for a packet of this channel, intact

enum MlState : uint8_t { ML_RECEIVED, ML_PENDING, ML_DELIVERED, ML_FAILED };
struct MlMsg {
    uint8_t state;
    bool mine;
    char name[ML_NAME_MAX + 1];
    char text[ML_TEXT_MAX + 1];
    uint32_t fromNum;
    uint16_t msgId;
    uint8_t sends;
    uint32_t nextMs, atMs;
    double whenJd;                   // UTC as a Julian date, 0 = not known (set by the app)
    uint8_t hops;                    // received: how many times it was passed on
    uint8_t tag;                     // for the app's own bookkeeping
    MlStamp stamp;                   // when and where it was written (from 1.26; flags 0 = not known)
    bool hasDist;                    // set by the app when it arrives: how far away and which way the sender was,
    bool distApprox;                 // (measured from the last known place, not a fix)
    float distFt;
    int16_t brgDeg;
    uint8_t holds;                   // mine: rounds sent again by itself after "not delivered" (1.28)
    bool noHold;                     // mine: never sent again by itself (a ping; one read back after a restart)
    uint8_t sendsMax;                // tries in this round: ML_SENDS, or 1 when sent again by itself (1.29.1)
    uint32_t triedMs;                // mine: when it last went out (1.29.2: the waiting one tried longest ago goes next)
};

struct MlNode {
    MlKeys keys;
    uint32_t num;
    char name[ML_NAME_MAX + 1];
    uint32_t rng;
    MlMsg msgs[ML_MSGS];
    int nMsg;
    uint16_t nextMsgId;
    struct { bool used; uint32_t to; uint16_t msgId; uint32_t dueMs; uint8_t again, sent; } acks[8];    // again: copies still to follow; sent: copies gone (1.29.4)
    uint32_t newPeers[4];            // (1.29.4) devices that have sent a confirmation with names in it: they read ours
    int nNewPeers, newPeerAt;
    uint32_t lastPeer;               // (1.33) the other device heard last
    uint32_t alongPeers[4];          // (1.33) devices that read confirmations riding on texts and updates (ML_F_SEEN)
    int nAlongPeers, alongPeerAt;
    // texts received (a late try of one can come a day later: 1.29.2 keeps 128, and position updates apart)
    struct { uint32_t from; uint16_t msgId; uint32_t ackedMs; bool acked; uint32_t pktId; } seen[128];   // pktId: the try confirmed last
    int nSeen, seenAt;
    struct { uint32_t from; uint16_t msgId; } upd[16];                // position updates received (only copies passed on)
    int nUpd, updAt;
    uint32_t lastTxMs;
    bool sentAny;
    uint32_t rxOk, rxBad, txCount;
    bool peerOld;                    // the last text from the other side was the old kind (firmware before 1.26)
    bool heard;                      // something of this channel has been received since the start ...
    uint32_t heardMs;                // ... last at this time,
    int16_t rssi;                    // with this signal (of the node that passed it on, or of the device itself),
    uint8_t heardHops;               // after this many relays,
    char heardName[ML_NAME_MAX + 1]; // from this name
    // what was last received and sent, for the field-test log (src/meshapp: /mesh/range.csv)
    struct { uint8_t type; uint32_t from; uint16_t msgId; uint8_t hops, relay; int16_t rssi; float snr; bool forMe; MlStamp stamp; } lastRx;
    uint32_t waitingLost;            // (1.46) own waiting texts that had to make room (30 waiting already)
    uint16_t ackedNow[8];            // (1.29.4) own messages the last packet received confirmed (newly delivered)
    int nAckedNow;
    struct { uint8_t type; uint16_t msgId; uint8_t tryNo; uint32_t ackTo; uint8_t holds; } lastTx;   // holds > 0: a round sent again by itself
    struct { bool due; uint16_t msgId; MlStamp stamp; } update;     // a position update waiting to go out
    uint8_t hopLimit;                // how many times nodes may pass on what this device sends (1..7)
    uint32_t resumed;                // waiting messages put back to sending (a running count): when the other side was heard ...
    uint32_t resumedByTimer;         // ... or by the timer, or after a confirmation (1.29.2; included in resumed)
    uint32_t lastResumeMs, txGapMs;  // (1.29.1) when one was last put back; the wait before this device's next packet
    bool resumedAny;
    uint32_t heldNextMs, heldWaitMs;  // (1.29.2) when the next waiting message is tried again by itself; the wait after that
    uint32_t drainUntilMs;            // (1.29.2) after a confirmation: waiting messages follow without their own back-off ...
    bool drainOn;                     // ... while this is set (1.29.3: cleared when it ends, so a time from long ago is never read as now)
};

void mlInit(MlNode* n, const MlKeys* keys, uint32_t num, const char* name, uint32_t seed, uint32_t nowMs);
bool mlPeerSeesAlong(const MlNode* n, uint32_t peer);                                    // (1.33) it reads ML_F_SEEN
uint32_t mlSignedId(uint32_t from, uint32_t random);   // (1.33) a packet id that shows the sender reads ML_F_SEEN
bool mlIdSigned(uint32_t from, uint32_t id);
bool mlSetHops(MlNode* n, int hops);                                                   // 1..7; false (unchanged) otherwise
int mlSendText(MlNode* n, const char* text, uint32_t nowMs);                          // index in msgs[], or -1
int mlSendNote(MlNode* n, const char* text, const MlStamp* stamp, uint32_t nowMs);    // the same, with when and where
// How many characters of text fit in one frame with this name and these flags (196 for a 10-letter name with
// the time and the place; 200 at most).
int mlNoteRoom(const char* name, uint8_t flags);
// A position update (1.27): where I am, sent once (a newer one replaces one not yet sent). Needs ML_F_POS.
bool mlSendUpdate(MlNode* n, const MlStamp* stamp, uint32_t nowMs);
bool mlResend(MlNode* n, int index, uint32_t nowMs);                                  // a "not delivered" message again
void mlRestore(MlNode* n, const MlMsg* m);                                            // from the card, at start
void mlClear(MlNode* n);
enum MlRx { MLX_BAD, MLX_OWN, MLX_DUP, MLX_TEXT, MLX_ACK, MLX_POS, MLX_POS_AGAIN };
MlRx mlOnReceive(MlNode* n, const uint8_t* buf, int len, int rssi, float snr, uint32_t nowMs);
int mlNextTx(MlNode* n, uint32_t nowMs, uint8_t* out, int cap);                       // the packet due now (length), 0 = none
bool mlTxDue(const MlNode* n, uint32_t nowMs);     // whether mlNextTx() would send now; changes nothing (1.29.3)

// Listen before talk (1.29.3): whether to hold a send back now. Call on every pass with whether something is due
// (mlTxDue) and whether a packet is arriving (ask the radio only when something is due). Holds while one is arriving,
// ML_LBT_MAX_MS at most for one thing waiting to go; the hold ends when it is sent (mlLbtSent) or nothing is due.
static const uint32_t ML_LBT_MAX_MS = 2500;        // (the longest Long Fast packet is on the air about 2.2 s)
// (1.46) `backoffMs`, set by the caller before each call (0: none, as before): once the channel falls free, that long is
// waited too, so that everyone who held back for the same packet does not start at the same moment.
struct MlLbt { bool holding; uint32_t sinceMs; bool capped; uint32_t maxMs; uint32_t backoffMs, freeAtMs; bool backing; };   // capped: a hold ran out at least once (say so)
                                                   // maxMs (1.42.1): the cap for a slower preset (0: ML_LBT_MAX_MS)
bool mlLbtHold(MlLbt* l, bool due, bool arriving, uint32_t nowMs);
void mlLbtSent(MlLbt* l);
bool mlLbtBacking(const MlLbt* l, uint32_t nowMs);   // in that wait: a cheap look at the channel is enough

// (1.46) What the radio's receive flags say about the channel. "Preamble" comes at the start of a packet, "header" about
// 0.23 s in (LongFast). A preamble with no header after `headerMs` was noise: the flags say nothing then, and the caller
// asks the radio for a scan.
struct MlSense { bool seen; uint32_t sinceMs; };
bool mlSenseBusy(MlSense* s, bool header, bool preamble, uint32_t headerMs, uint32_t nowMs);

// The conversation on the card, one line each (text is last, so it may hold anything printable):
//   M <UTC as Julian date> <I|O> <node, hex> <message number> <R|P|D|F> <hops> <name> <text>     tab-separated
//   S <message number> <D|F>                                                                    the outcome of one of mine
//   X <message number> <node, hex> <flags> <time> <lat x 1e7> <lon x 1e7> [<feet> <bearing> <~>] when and where (after its M line),
//                                                                       and how far away it was when it arrived (~ 1 = from the last place)
struct MlLog {
    MlMsg m[ML_MSGS];
    int n, lines, bad;
    // (1.29.2) beyond the last ML_MSGS: who sent the last 128 texts received and their numbers, and the newest number
    // this device used, so that after a restart a late try is still a copy and new numbers start clear of old ones
    struct { uint32_t from; uint16_t msgId; } got[128];
    int nGot, gotAt;
    bool anyOwn;
    uint16_t lastOwnId;
};
int mlLogMsg(char* out, size_t cap, const MlMsg* m);       // with the newline; 0 if it does not fit
int mlLogState(char* out, size_t cap, const MlMsg* m);
void mlLogReset(MlLog* l);
void mlLogFeed(MlLog* l, const char* line);                // one line, without the newline
void mlRestoreLog(MlNode* n, const MlLog* l);              // after mlRestore of l->m[]: what is known beyond them (1.29.2)
// (1.46) Both, in the order that keeps the newest names newest: everything known, then the conversation.
void mlRestoreAll(MlNode* n, const MlLog* l);
