// Meshtastic node (1.34): what NightGlass does on Meshtastic's public default channel ("LongFast", the public key),
// beside its own Mesh notes on the same radio settings. Pure logic: frames in, frames out, a node list, a short
// conversation, and the packets waiting for a connected phone (lib/cpcore/mtphone.h). Written for NightGlass from
// the protocol's published field numbers; no Meshtastic code is used.
//
// Role: CLIENT_MUTE to start with: this device never passes other nodes' packets on, so it adds nothing to the channel's
// load. (1.44) Role CLIENT, switched on by hand (relayOn, mtmSetRelay): it passes packets on as Meshtastic's flooding and
// next-hop routers do (see "Role CLIENT" below), within hard limits that bound what it can add to the air.
// Privacy: the public channel's key is known to everyone and the channel is often copied to internet maps, so this
// device's position goes out only when that is switched on (shareFix), and then rounded (MT_POS_PRECISION bits).
// Direct messages (1.39): locked with Meshtastic's public-key encryption (lib/cpcore/mtpki.h) when the addressee's key is
// known, so only it can read them; otherwise with the channel key of the channel that node was last heard on.
//
// Memory: about 21 KB (1.39: with room for 40 nodes' keys; 1.43: 8 waypoints, telemetry per node; 1.44: frames waiting to
// be passed on and their history), allocated by the caller only while Meshtastic is on.
#pragma once
#include <stdint.h>

#include "mtchan.h"
#include "mtnode.h"
#include "mtpki.h"
#include "mtradio.h"
#include "mttele.h"

static const int MT_NODES = 40;                       // nodes remembered (the oldest heard goes first)
static const int MT_CHAT = 16;                        // texts kept for the screen
// (NightSignal 1.1: 40 and 16 before.) What NightGlass has room for, and so what goes into the files both use; the rest is
// kept in /nightsignal/.
static const int MT_NODES_SHARED = 40;
static const int MT_CHAT_SHARED = 16;
static const int MT_TEXT_MAX = 200;                   // characters of a text kept and sent
static const int MT_PHONEQ = 8;                       // packets waiting for the phone
static const int MT_SIG_CACHE = 8;                    // (1.45) packets whose signature was verified, by digest
static const uint32_t MT_SIG_TOKEN_MS = 1000;         // (1.45) one verification a second on average, four in a row at
static const uint8_t MT_SIG_BURST = 4;                //   most: each takes about 1.7 X25519's time (about 165 ms on the
                                                      //   device, from 98 ms measured for one X25519), so at most ~17 %
static const int MT_TXQ = 6;                          // packets waiting to go out (1.45.2: was 4; MT_TXQ_ACK_ROOM
                                                      //   of them are kept for acknowledgements: 4 texts, as before)
static const int MT_TXQ_ACK_ROOM = 2;
static const int MT_APP_IDS = 20;                     // (1.46) as many as Meshtastic keeps
static const int MT_SEEN = 48;                        // recent (sender, packet id) pairs, against copies
static const int MT_HOPS = 3;                         // hop limit of what this device sends (Meshtastic's default; 1.41: the app may set 1 to 7)
static const uint32_t MT_POS_PRECISION = 13;          // bits kept of a shared position: about 2.9 km squares (sharing is off by default)
static const uint32_t MT_NODEINFO_FIRST_MS = 30000;   // the first announcement after switching on

// (1.44) Role CLIENT (off by default): passing other nodes' packets on, as Meshtastic's FloodingRouter and NextHopRouter
// (firmware 2.7.26) do for a CLIENT whose rebroadcast mode is LOCAL_ONLY:
// - a packet goes out again only if it is not from or to this device, has an id and hops left, names no other node as
//   its next hop, and a channel here reads it (or it is a private message from or to a node known here);
// - byte for byte as heard, but one hop fewer and this device's last byte as the relay (the encrypted part untouched);
// - after Meshtastic's wait: 2 x CWmax slots, then a random number of slots from a window of 2^3 to 2^8, the larger the
//   stronger the signal (so the farthest node goes first); given up if another node is heard sending it first;
// - again only when its sender is heard sending it again itself (its own retry) after this device's copy has gone,
//   or a copy with more hops left arrives while this device's still waits (it then takes that one's hop count);
// - next-hop routing: a route to a node is learned from its acknowledgement as Meshtastic does (the relay that brought
//   it back had passed on the message), used for this device's direct messages on all but the last try (that one
//   floods and forgets the route), and for a packet this device is asked to pass on as the next hop.
// Limits of its own, so it cannot flood whatever others send: a packet is passed on MT_RELAY_MAX times at most; relays
// may use MT_RELAY_BUDGET_PERMILLE of the last hour on the air; none while quiet (half a duty cycle's share used); a
// relay held more than MT_RELAY_HOLD_MS past its time (the gap, a busy channel) is dropped, not sent late.
static const int MT_RELAYQ = 4;                       // frames waiting to be passed on
static const int MT_HIST = 48;                        // packets remembered for passing on (sender, id, relays)
static const int MT_HIST_OPAQUE = 16;                 // and private messages of others, in a ring of their own (frames
                                                      //   nobody here can read never push real packets out of the history)
static const int MT_RELAY_MAX = 3;                    // times one packet is passed on, at most
static const uint32_t MT_RELAY_BUDGET_PERMILLE = 50;  // relays: 5 % of the last hour (180 s) on the air, at most
static const uint32_t MT_RELAY_HOLD_MS = 10000;
static const int MT_CW_MIN = 3, MT_CW_MAX = 8;        // Meshtastic's contention window, as powers of 2
static const uint32_t MT_NO_LORA = 1;                 // NODENUM_BROADCAST_NO_LORA: never on the air
struct MtHist {
    uint32_t from, id, ms;
    uint8_t nextHop;                                  // the next hop the first copy named (0 = none)
    uint8_t highHop;                                  // the most hops left any copy had
    uint8_t ourTxHop;                                 // hops left in this device's own copy (0 = not sent)
    uint8_t queued, relays;                           // times queued / sent by this device
    uint8_t relayedBy[3];                             // this device's last byte, then the nodes heard passing on its copy
    bool used;
};
struct MtRelay {
    bool used;
    uint32_t from, id, dueMs;
    uint8_t hop, nextHop;                             // as it goes out
    int len;
    uint8_t f[MT_FRAME_MAX];
};
static const uint32_t MT_NODEINFO_EVERY_MS = 3u * 3600u * 1000u;
static const uint32_t MT_NODEINFO_REPLY_GAP_MS = 300000;   // answers to "who are you" at most this often
static const uint32_t MT_POS_EVERY_MS = 30u * 60u * 1000u;
// (1.36.1) A node heard without its name yet (they send it only every 3 hours) is asked for it: this device's own name
// card, sent to that node with "answer me". (1.45.1) Cut right back (RedFish's log: 247 asks to 118 nodes in 12 hours,
// 969 ms on the air each, 4 answers): asked only when it was heard directly (no relay in between: its hops are known
// and 0), or when it is opened or written to on this device (mtmAskName); with a hop limit no larger than its known
// distance (a node whose distance is not known is not asked); the same node at most once a day (Meshtastic itself
// answers one node at most once in 12 hours); at most MT_ASK_PER_HOUR asks in any hour, one a minute at most.
// Otherwise its own name card (every 3 hours) and the names the phone app has do the work.
static const uint32_t MT_ASK_GAP_MS = 60000;
static const uint32_t MT_ASK_AGAIN_MS = 24u * 3600u * 1000u;
static const int MT_ASK_PER_HOUR = 4;
// nodes asked, remembered apart from the node list (it forgets): a day's worth of asks at most, so the oldest one
// forgotten is always more than a day old
static const int MT_ASKED_N = MT_ASK_PER_HOUR * 24;
enum MtAskWhy : uint8_t { MT_ASK_DIRECT = 1, MT_ASK_OPENED, MT_ASK_WRITTEN };
// A packet that wants an acknowledgement is tried again. The wait after a try starts from Meshtastic 2.7.26's
// RadioInterface::getRetransmissionMsec: 2 x the packet's airtime + (2^CW + 2 x CWmax + 2^((CWmax + CWmin) / 2)) slots
// + 4.5 s, CW growing with the channel's use (map(util, 0, 100, 3, 8)); pending tries are pushed back by the airtime of
// each packet this device starts and of each frame heard (ReliableRouter::send and sniffReceived), as 1.45.2.
// (1.45.3) Direct messages part from Meshtastic 2.7.26 here, on purpose. RedFish's and HoChiMinh's logs (19-20 December
// 2026): a copy heard passed on by a relay is not a text that arrived (3 of 24 relayed texts heard passed on at every
// try never arrived; 4 arrived only from a later try), and acknowledgements coming back through relays took 5 to 20 s.
// So a direct message heard passed on is shown "relayed" but its tries go on until its real acknowledgement comes;
// each wait is MT_TRY_EXTRA_MS longer than Meshtastic's and gets a random part (0 .. MT_TRY_JITTER_MS), so two radios
// writing to each other cannot stay in step (1.45.1's fixed 20 s kept them 1.8 s apart for three tries running); after
// a copy heard passed on the next try waits at least MT_RELAYED_WAIT_MS from the last one (the acknowledgement's way
// back), plus the same random part (drawn once per try). MT_TRIES tries in all; with no acknowledgement a text heard passed on ends "relayed", one never heard fails.
// The numbers come from tools/mt_dm_model.sh (a model of that night's channel; docs/REPORT.md, 1.45.3); the MT_DM_*
// macros let the model's sweep build other settings. Broadcasts keep Meshtastic's rule (the first copy heard ends them).
#ifndef MT_DM_TRIES
#define MT_DM_TRIES 4
#endif
#ifndef MT_DM_EXTRA_MS
#define MT_DM_EXTRA_MS 8000
#endif
#ifndef MT_DM_JITTER_MS
#define MT_DM_JITTER_MS 4000
#endif
#ifndef MT_DM_RELAYED_WAIT_MS
#define MT_DM_RELAYED_WAIT_MS 20000
#endif
// (1.46.1) After those a direct message without its acknowledgement is tried a few times more, further and further apart
// (MT_LATE_MS, plus the random part): on the way between the owner's two Cardputers every try more finds about a quarter of
// the texts still unconfirmed (tools/mt_bench/path.sh; docs/DECISIONS-1.47.md). A newer text to the same node does not wait
// for these, and one that needs a place in the queue takes that of the oldest text at this stage. Naming a relay (next hop)
// was tried on the same bench and confirmed fewer: without the role CLIENT nothing is named, as before.
#ifndef MT_DM_LATE_TRIES
#define MT_DM_LATE_TRIES 4
#endif
#ifndef MT_DM_LATE_MS                                   // before the 5th, 6th, ... try
#define MT_DM_LATE_MS 45000, 60000, 90000, 120000
#endif
// (1.46.1) The acknowledgement of a direct text goes out twice even when a relay is heard passing the first one on (stock:
// that ends it). On that bench most texts still unconfirmed had arrived, and only their acknowledgement was lost further on.
#ifndef MT_ACK_RELAYED_TRIES
#define MT_ACK_RELAYED_TRIES 2
#endif
// (1.47.1) A relay passes a packet on again only when it hears the writer itself: a try under the same packet id ends at the
// second relay (tools/mt_bench/run.sh chain_text_lost; docs/DECISIONS-1.47.md). So:
// - an acknowledgement that goes again gets a new packet id each time (nobody is shown one, so this suits any node);
// - a private text goes again under a new id from try MT_DM_AGAIN_FROM on, with the text's own id inside the lock
//   (MtData.again): only to a node known to understand that (MtNodeRec.again: it said so in its name card, in a private
//   text or in an acknowledgement since this device was switched on). It files the text under its own id, shows it
//   once and confirms that id. To any other node (stock, NightGlass 1.47 and before) the id stays: a new one would be
//   shown there as a second text.
#ifndef MT_DM_AGAIN_FROM
#define MT_DM_AGAIN_FROM 2
#endif
static const int MT_AGAIN_FROM = MT_DM_AGAIN_FROM;
static const int MT_DM_KEPT = 16;                     // direct texts remembered apart from MT_SEEN (a busy channel empties that)
static const int MT_LATE_TRIES = MT_DM_LATE_TRIES;
static const uint32_t MT_LATE_MS[] = {MT_DM_LATE_MS};
static_assert(sizeof(MT_LATE_MS) / sizeof(MT_LATE_MS[0]) >= (unsigned)MT_LATE_TRIES, "a wait for each late try");
static const uint32_t MT_PROCESSING_MS = 4500;
static const int MT_TRIES = MT_DM_TRIES;               // a direct message
static const int MT_TRIES_ALL = MT_TRIES + MT_LATE_TRIES;
static const int MT_TRIES_BROADCAST = 3;              // a broadcast that wants an ack: Meshtastic 2.7.26's count
static const uint32_t MT_TRY_EXTRA_MS = MT_DM_EXTRA_MS, MT_TRY_JITTER_MS = MT_DM_JITTER_MS,
                      MT_RELAYED_WAIT_MS = MT_DM_RELAYED_WAIT_MS;
static const uint32_t MT_GAP_MS = 2500;               // between two packets of this device (as Mesh's ML_TX_GAP_MS)
static const uint32_t MT_PORT_NEIGHBORINFO = 71;      // (1.46)
static const uint32_t MT_ROUTING_PORT_ERR_NONE = 0, MT_ROUTING_ERR_MAX_RETRANSMIT = 5, MT_ROUTING_ERR_NO_CHANNEL = 6, MT_ROUTING_ERR_NO_RESPONSE = 8,
                      MT_ROUTING_ERR_TOO_LARGE = 7, MT_ROUTING_ERR_BAD_REQUEST = 32, MT_ROUTING_ERR_PKI_FAILED = 34,
                      MT_ROUTING_ERR_PKI_UNKNOWN_PUBKEY = 35, MT_ROUTING_ERR_NO_KEY_FOR_IT = 39;
// (1.45.2) An acknowledgement goes as Meshtastic's does: at once, after a random 0 .. 2^CW - 1 slots (getTxDelayMsec;
// LongFast on a quiet channel: 0-196 ms), ahead of the relays, which wait 16 slots first. 1.39's 0.4-1 s rested on a
// wrong guess (the sender listens again 9-26 ms after it finished sending: measured on RedFish, 1.45.1) and put the ack
// inside the relays' window.
// (1.45.2) Own direct messages heard passed on by a relay, and the last ones finished, are remembered this long: a real
// acknowledgement that comes later still marks the message delivered, here and in the app.
static const int MT_DONE = 8;
static const uint32_t MT_DONE_KEEP_MS = 10u * 60u * 1000u;
// (1.45.2) A direct text to a node whose key is not known waits up to MT_KEY_WAIT_MS for it: this device's name card
// (with its key) goes to the node first, asking for its card; the text goes private when the key comes, else unlocked
// (channel key) and marked so. One such ask per node in MT_KEY_ASK_GAP_MS; a node asked within that time and still
// without a key gets the text unlocked at once. Meshtastic 2.7 and later refuse an unlocked direct text (error 6).
static const uint32_t MT_KEY_WAIT_MS = 20000;
static const uint32_t MT_KEY_ASK_GAP_MS = 10u * 60u * 1000u;
static const int MT_KEY_ASKS = 8;
static const int MT_KEY_MISSES = 8;                   // nodes the key store had no key for (not looked up again for 5 min)
static const uint32_t MT_KEY_MISS_MS = 5u * 60u * 1000u;
// (1.39) A copy of a direct message is acknowledged again (as Meshtastic does), but the same message at most once in
// this time: relays' copies arriving together get one acknowledgement, a try 20 s later gets another.
static const uint32_t MT_REACK_GAP_MS = 5000;
// (1.46) As Meshtastic 2.7.26 does (seen on tools/mt_bench): the acknowledgement of a direct text asks to be acknowledged
// itself and is tried again (3 times, stock's waits) until it is answered or heard passed on. Until 1.45.4 it went once
// per copy of the text, and a lost one left a text that had arrived without its mark. An acknowledgement that wants one,
// from a node heard directly, is answered with one that goes no further (hop limit 0) and wants nothing.
// (1.45.3) the shortest wait between two tries (no airtime, no slots, no random part) is longer than the gap, so every
// try that arrives gets an acknowledgement of its own
static_assert(MT_PROCESSING_MS + MT_TRY_EXTRA_MS > MT_REACK_GAP_MS, "a try that arrives must be acknowledged again");
static const uint32_t MT_KEY_RETRY_MS = 8000;         // (1.39) a private message tried again after sending this device's key
static const int MT_SHARED_CACHE = 3;                 // (1.39) shared keys kept, so X25519 runs once per contact
// (1.41) Answers to "where are you" (a position with want_response): only while sharing is on, at most this often (as
// Meshtastic's position module).
static const uint32_t MT_POS_REPLY_GAP_MS = 180000;
// (1.41) Settings the phone app may change (Settings, Device / Position): the floors this device keeps.
static const uint32_t MT_NODEINFO_MIN_S = 3600, MT_POS_MIN_S = 300;
// (1.41) Airtime, counted as Meshtastic counts it: the channel's use over the last minute (6 x 10 s, everything heard
// and sent) and this device's own sending over the last hour (60 x 1 min). For the phone app's device metrics.
static const int MT_AIR_RX_SLOTS = 6, MT_AIR_TX_SLOTS = 60;
static const uint32_t MT_ONLINE_MS = 2u * 3600u * 1000u;   // a node heard in the last 2 hours is "online" (Meshtastic)
// (1.43) Waypoints (port 8) kept, newest first out when full; telemetry (port 67) of this device: off by default, then
// every hour (Meshtastic's default) and never more often than every 30 minutes (its floor), only while the channel is
// less than 25 % busy (Meshtastic's "polite" share) and not quiet (half the hour's duty share used). Answers to "send
// me your telemetry" only while that kind is being sent, at most every 3 minutes.
static const int MT_WAYPOINTS = 8;
static const uint32_t MT_WP_CLOCK_FLOOR = 1767225600u;   // 1 Jan 2026: an expiry before it is past even without a
                                                         // clock (the app deletes a waypoint with expire = 1)
static const uint32_t MT_TELE_EVERY_S = 3600, MT_TELE_MIN_S = 1800;
static const uint32_t MT_TELE_FIRST_MS = 60000;          // the first one after switching sending on
static const uint32_t MT_TELE_REPLY_GAP_MS = 180000;
static const float MT_TELE_POLITE_UTIL = 25.0f;
// (1.43) A node's last telemetry, in memory only. Nothing heard: devMs / envMs 0.
enum : uint8_t { MT_TH_BAT = 1, MT_TH_V = 2, MT_TH_CU = 4, MT_TH_AT = 8, MT_TH_UP = 16, MT_TH_T = 32, MT_TH_H = 64, MT_TH_P = 128 };
struct MtNodeTele {
    uint32_t devMs, envMs;                            // millis() when heard (never 0 once heard)
    uint8_t has;                                      // MT_TH_* readings given
    uint8_t battery;                                  // 0-100, 101 on external power
    uint16_t mV;
    uint16_t chUtil10, airTx10;                       // tenths of a percent
    uint32_t uptime;                                  // seconds
    int16_t temp10;                                   // tenths of a degree C
    uint16_t hum10, press10;                          // tenths of a percent, tenths of hPa
};

// (1.46) What the phone app sets since 1.46, kept in /meshtastic/app.txt (lib/cpcore/mtstore: mtsAppFormat, mtsAppLine).
struct MtAppSet {
    uint8_t txPower;                                  // dBm; 0 = the most this device and region allow
    bool rxBoost;                                     // the receiver's boosted gain (on, as Meshtastic)
    bool ignoreMqtt;                                  // packets that came through MQTT are dropped
    bool unmessageable;                               // this node's card says so
    bool smart;                                       // a position also after moving smartM metres, smartS seconds apart at least
    uint16_t smartM, smartS;
    bool fixedPos;                                    // this place is told instead of the GPS's (still only while sharing)
    int32_t latI, lonI, alt;
    uint32_t pin;                                     // Bluetooth pairing (0: a new one each time)
    bool neigh, neighAir;                             // neighbour info: told to the app; and on the air (not on the public channel)
    uint32_t neighS;                                  // every so many seconds (0: MT_NEIGH_S)
};
static const uint32_t MT_NEIGH_S = 6 * 3600, MT_NEIGH_MIN_S = 4 * 3600, MT_NEIGH_REPLY_GAP_MS = 180000;
static const int MT_NEIGHBOURS = 10;                  // told at most
// (1.46) MQTT through the phone (mtmqtt.h). Private: a server's user name and password.
struct MtMqttSet {
    bool on, tls;
    char address[64], user[64], pass[32], root[32];
};
static const int MT_MQTTQ = 4;                        // packets waiting for the app
struct MtMqttPkt { uint8_t f[MT_FRAME_MAX]; uint8_t len, ch; bool pki; int16_t rssi; float snr; uint32_t unixT; };
static const uint16_t MT_SMART_M = 100, MT_SMART_S = 30;
static const uint32_t MT_POLITE_POS_UTIL = 25, MT_POLITE_CARD_UTIL = 40;   // % of the channel's use above which they wait
static const uint32_t MT_UNREAD_NAK_GAP_MS = 30000;   // "I cannot read that" said this often at most
// (1.46) A favourite is the last to make room when the list is full; nothing an ignored node sends is shown, given to the
// app or passed on; a muted one makes no sound and no banner.
enum : uint8_t { MT_NF_FAVORITE = 1, MT_NF_IGNORED = 2, MT_NF_MUTED = 4 };
struct MtNodeRec {
    uint32_t num;
    char longName[40];
    char shortName[5];
    uint32_t hw;
    uint8_t role;
    bool hasUser, hasPos;
    int32_t latI, lonI, alt;
    uint32_t posTime;
    uint32_t heardMs;                                 // millis() when last heard
    uint32_t heardUnix;                               // the clock then (0 = not known)
    float snr;
    int rssi;
    int8_t hops;                                      // hops away (-1 = not known)
    bool asked;                                       // (1.36.1) asked for its name (at askedMs)
    uint32_t askedMs;
    uint8_t ch;                                       // (1.39) the channel it was last heard on (0 LongFast, 1 the second)
    bool heard;                                       // (1.39) heard since switching on (false: only its saved key so far)
    bool hasKey;                                      // (1.39) its public key (the first one heard is kept)
    uint8_t key[32];
    bool restored;                                    // (1.41) from the card (heard before a restart): listed, not heard yet
    MtNodeTele tele;                                  // (1.43)
    uint8_t nextHop;                                  // (1.44) the relay (its last byte) a direct message to it goes through; RAM only
    bool keyKept : 1;                                    // (1.46.1) its key is in the card's store already; RAM only
    bool again : 1;                                   // (1.47.1) knows a text sent again under a new id; RAM only (in one byte
                                                      //   with keyKept: a byte more would take 4 for each of 40 nodes)
    bool keyClash;                                    // (1.45.2) a name card with another key was heard for it; RAM only
    char rawShort[5], rawLong[40];                    // (1.46) its names as they came, for the app; empty: the same
    uint8_t flags;                                    // (1.46) MT_NF_*: set from the phone app, kept on the card
    bool unmsg;                                       // (1.46) its card says: not to be written to; RAM only
    bool viaMqtt;                                     // (1.46) its last packet had come through MQTT
    bool signer;                                      // (1.45) a packet of its was verified (signing on): its unsigned
                                                      //   name card no longer changes its name or role; RAM only
};
// (1.43) A waypoint kept: from the mesh, or from this device's phone app (from = this device).
struct MtWpRec {
    MtWaypoint w;
    uint32_t from;
    uint32_t heardMs, heardUnix;
    uint8_t ch;
};
enum MtWpIn { MTW_ADDED, MTW_UPDATED, MTW_DELETED, MTW_EXPIRED, MTW_LOCKED, MTW_NOPOS, MTW_BAD };

// MTC_HEARD: a broadcast heard passed on (done); (1.45.2) a direct message heard passed on by a relay: "relayed", no
// more tries, its acknowledgement still awaited (MT_DONE_KEEP_MS)
enum MtChatState : uint8_t { MTC_RECEIVED, MTC_SENDING, MTC_SENT, MTC_HEARD, MTC_DELIVERED, MTC_FAILED };
// (1.45.2) why a direct message did not get through
enum MtWhy : uint8_t {
    MTW_NONE,
    MTW_NO_ACK,          // tried MT_TRIES times, nobody passed it on, no acknowledgement
    MTW_OLD_KEY,         // private, refused with error 6: the other radio holds an old key for this node (or this one
                         //   holds an old key of its): it must remove and re-add this node
    MTW_WANTS_PRIVATE,   // unlocked, refused with error 6: the node takes private direct messages only (its key is needed)
    MTW_REFUSED,         // refused with another error
};
static const int MT_RAW_KEPT = 8;
struct MtChat {
    uint32_t from, to, id;
    uint32_t unixT;                                   // 0 = clock not known
    uint32_t ms;
    uint8_t state;
    bool fromPhone;
    uint8_t ch;                                       // (1.37) the channel: 0 the primary, 1..7 (1.42)
    bool phoneHas;                                    // (1.36.1) the phone app has it (sent live, or caught up on connect)
    bool pki;                                         // (1.39) a private message (public-key encryption)
    bool reaction;                                    // (1.41) a reaction (Data.emoji) to the message replyId
    uint32_t replyId;                                 // (1.41) the message it answers or reacts to (0 = none)
    char emo[16];                                     // (1.41) a reaction's own bytes (UTF-8, up to 15), for the app
    bool sigOk;                                       // (1.45) its signature verified (signing on); RAM only
    bool unlocked;                                    // (1.45.2) a direct message sent with the channel key (no key came
                                                      //   for its addressee in time); RAM only
    uint8_t why;                                      // (1.45.2) MtWhy: why it failed, or that it was refused; RAM only
    char text[MT_TEXT_MAX + 1];
    uint8_t rawLen, rawAt;                            // (1.46) the text as it came (accents, emoji, past 200 bytes), for the
                                                      //   app: MtMesh.rawText[rawAt - 1]; 0: the same as text, or let go
    bool unread;                                      // (1.47) not yet shown on this device's screen (RAM only)
    bool bell;                                        // (1.46) with a bell, or an alert: rings louder (RAM only)
    bool kept;                                        // (NightSignal 1.1) it is in the file of older texts; RAM only
    // (1.47.1) what became of this device's text and the phone app has not been told (it was away, or never read it): RAM only
    uint8_t owed, owedErr;                            // MTC_HEARD, MTC_DELIVERED, MTC_FAILED (with the error); 0: nothing
    uint32_t owedId;                                  // the id the app knows the text by
};

// A packet as the phone sees it (FromRadio.packet).
struct MtPhonePacket {
    uint32_t from, to, id;
    uint8_t ch;                                       // (1.37) the channel's index for the app (0 or 1)
    bool pki;                                         // (1.39) it came as a private message
    uint32_t rxTime;
    float snr;
    int rssi;
    uint8_t hopLimit, hopStart;
    bool wantAck;
    bool sigOk;                                       // (1.45) MeshPacket.xeddsa_signed: its signature verified here
    bool notice;                                      // (1.45.2) not a packet: a ClientNotification (the text in d.payload,
                                                      //   d.requestId its reply_id), shown by both apps as an alert
    MtData d;
    bool viaMqtt;                                     // (1.46) as heard on the air
    uint8_t nextHop, relay;
};
// (1.45.2) A direct message reported relayed (waiting for its acknowledgement) or finished, kept MT_DONE_KEEP_MS.
struct MtDone {
    bool used;
    uint32_t id, appId, to, ms;                       // ms: its last try
    uint32_t airId;                                   // (1.47.1) the packet id of its last try, when that was a new one
    uint8_t state;                                    // MTC_HEARD (relayed), MTC_FAILED, MTC_DELIVERED
    bool fromPhone, pki;
};

struct MtTx {
    bool used;
    bool marked;                                      // (1.47.1) the last try carried MtData.mark
    uint32_t to, id;
    bool wantAck, fromPhone;
    uint8_t hopLimit;
    uint8_t ch;                                       // (1.37) 0 LongFast, 1 the second channel
    bool pki;                                         // (1.39) locked for its addressee (channel hash 0)
    bool keyRetried;                                  // (1.39) tried again once after sending this device's key
    uint32_t appId;                                   // (1.39) the id the phone app knows it by, when the retry took a new one
    int tries;                                        // made so far
    uint32_t nextMs;
    uint32_t lastTryMs;                               // (1.45.2) when the last try went (retries are pushed back)
    uint32_t seq;                                     // (1.45.2) order queued: one node's messages go in order
    bool keyWait;                                     // (1.45.2) waiting for the addressee's key, until nextMs
    bool keyAskDue;                                   // (1.45.2) this device's card (asking for the node's) still to go
    bool hurry;                                       // (1.46) an acknowledgement asked for again: as urgent as its first try
    bool heard;                                       // (1.45.3) a copy heard passed on by a relay (shown "relayed")
    uint16_t jitter;                                  // (1.45.3) this try's random part (ms), also on the wait after a copy
    uint32_t airId, airId2;                           // (1.47.1) the packet ids of the last try and the one before, when not id
    int chat;                                         // the conversation line it belongs to, -1 none
    MtData d;
};

// (1.39.1) What happened to direct messages, for the card's log (/meshtastic/log.txt): what was sent and tried again,
// acknowledgements made and received, refusals and failures. Ids and node numbers only: never a text or a key.
enum MtEvKind : uint8_t {
    MTE_TX,            // a frame to one node left the queue (peer, id, port, tryNo; ref = the acknowledged id for an ack)
    MTE_ACKED,         // one of this device's direct messages was acknowledged (peer, id = ours, ref = ms since the try)
    MTE_REFUSED,       // ... refused (err): failed, or (MTE_KEY_RETRY) tried again after sending the key
    MTE_KEY_RETRY,     // refused for an unknown key: this device's card goes first, then a new try (ref = the new id)
    MTE_FAILED,        // tried MT_TRIES times with no acknowledgement
    MTE_DM_IN,         // a direct message to this device (peer, id, port; copy: a copy of one already had)
    MTE_ACK_DUE,       // an acknowledgement queued (peer, ref = the id acknowledged, err; ms when it will go)
    MTE_ACK_SKIPPED,   // a copy not acknowledged again: one went out for it less than MT_REACK_GAP_MS ago
    MTE_OWN_HEARD,     // one of this device's direct messages heard passed on by a relay (peer = the relay's last byte)
    MTE_ACK_STRAY,     // an acknowledgement to this device that matches nothing waiting (late, or after FAILED; ref = its id)
    MTE_RELAYED,       // (1.45.2) own direct message heard passed on, the first time (peer = addressee, ref = the relay's
                       //   last byte); (1.45.3) its tries go on until its ack
    MTE_LATE_ACK,      // (1.45.2) an ack (err) for a message already reported relayed or failed (peer, id; ref = ms since
                       //   its last try; tryNo = MtChatState it had)
    MTE_KEY_WAIT,      // (1.45.2) a direct text held for the addressee's key; its card asked for (ref = 1) or not
    MTE_KEY_CAME,      // (1.45.2) the key came: the held text goes private (ref = ms waited)
    MTE_UNLOCKED,      // (1.45.2) no key came: the held text goes unlocked (channel key)
    MTE_KEY_FOUND,     // (1.45.2) a node's key found in the card's key store (ref = 1: for a message received)
    MTE_HEARD,         // (1.49) a packet of a node this device has a private conversation with, and no other line tells of it
                       //   (peer, id; ref its port, 0: not readable here; err 0 to everyone, 1 to this device, 2 to another; pki)
    MTE_PATH_COPY,     // (1.49) the path test's question heard passed on (peer = the relay's last byte, ref = relays so far)
    MTE_PATH,          // (1.49) the path test's state changed (tryNo = MtPathState; peer, id; ref = ms since it went)
    MTE_RELAYED_END,   // (1.45.3) tried MT_TRIES times, heard passed on, no ack: stays "relayed" (late acks still taken)
};
struct MtEvent {
    uint32_t ms, peer, id, ref, err;
    int16_t rssi;
    int8_t snr;
    uint8_t kind, port, tryNo, ch;
    bool pki, fromPhone, copy;
    uint8_t via, hops;                                // (1.46.1) the relay that brought it (0: heard straight from its sender), hops taken
};
static const int MT_EVENTS = 8;

// (1.49) When num was last heard, by any packet: seconds ago (secs) and whether that came through MQTT. False: not since
// the start, and no time from before it (unixNow 0: the clock is not known).
struct MtMesh;
bool mtmLastHeard(const MtMesh* m, uint32_t num, uint32_t nowMs, uint32_t unixNow, uint32_t* secs, bool* mqtt);
// "heard 6 min ago", "not heard for 1 h 4 min" (from MT_HEARD_LATELY_S on), "not heard since the start"
static const uint32_t MT_HEARD_LATELY_S = 900;
void mtHeardWords(char* out, int cap, bool known, uint32_t secs, bool mqtt);
void mtHeardShort(char* out, int cap, bool known, uint32_t secs);   // "6m", "1h", "3d", "" (not known)
// (1.49) Asks for the path to a node. 0: asked; above 0: seconds to wait first; -1: no free place (texts go first); -2: nobody to ask
int mtmPathAsk(MtMesh* m, uint32_t to, uint32_t nowMs);

enum MtRx {
    MTR_NOT_OURS,      // not the public channel, or not readable: for someone else (Mesh) to look at
    MTR_DUP,           // a copy of something already handled
    MTR_OWN,           // a node passing on one of this device's packets (an implicit acknowledgement)
    MTR_TEXT,          // a text for the screen (chat[nChat - 1])
    MTR_NODEINFO,
    MTR_POSITION,
    MTR_ACK,           // an acknowledgement of one of this device's packets
    MTR_OTHER,         // read and passed to the phone, nothing to show
    MTR_TELEMETRY,     // (1.43) a node's telemetry (its record's tele)
    MTR_WAYPOINT,      // (1.43) a waypoint added, changed or deleted
    MTR_REFUSED,       // (1.45) signing on: a bad or damaged signature, or no time to check one; dropped
};

// This device's figures (see mtmPhoneTelemetry). battery: 0-100, 101 = powered.
struct MtDeviceStats { uint32_t battery, voltageMv, uptimeS, heapFree, heapTotal; };
// (1.49) When the nodes of private conversations were last on the air, by any packet of theirs: also copies, packets for
// others and ones that cannot be read here, which leave a node's record (heard, channel, hops) as it is. RAM only.
struct MtAirSeen { uint32_t num, ms, id; bool mqtt; };
static const int MT_AIR_SEEN = 8;

// (1.49) The path test: one traceroute asked on the device itself, as a stock node asks it (an empty RouteDiscovery that
// wants a response, on the node's channel), but without want_ack: never repeated, so it never holds a text back.
static const uint32_t MT_PATH_GAP_MS = 30000;              // between two questions (stock and both apps: 30 s)
static const uint32_t MT_PATH_WAIT_MS = 60000;             // then "no answer"; a later one is still taken
enum MtPathState : uint8_t { MTPA_NONE, MTPA_ASKED, MTPA_ANSWERED, MTPA_REFUSED, MTPA_NO_ANSWER };
struct MtPath {
    uint32_t to, id, ms, doneMs;                      // ms: asked, then when it left; doneMs: answered or given up
    uint32_t err;                                     // MTPA_REFUSED: the routing error it answered with (0: a plain acknowledgement)
    MtRoute r;                                        // answered: there and back; before that: the longest way heard passed on
    uint8_t state, copies, lastRelay;                 // copies heard passed on; the last byte of the relay furthest on
    bool sent;
};

struct MtMesh {
    uint32_t myNum;
    MtUser me;
    // (1.42) up to 8 channels (lib/cpcore/mtchan.h), each with its own key: 0 the primary, 1..7 secondary. 1.37's
    // second channel (NCMesh) is channel 1 with the default key. chKey/chHash/chOn follow from chans (mtmSetChannels).
    MtChannels chans;
    MtKey chKey[MT_CHANNELS];
    uint8_t chHash[MT_CHANNELS];
    bool chOn[MT_CHANNELS];
    char presetName[12];                              // the name a channel without one goes by ("LongFast")
    uint32_t region, preset, channelNum;              // (1.42) the radio as set (for the app; the caller tunes it)
    MtAppSet app;                                     // (1.46)
    int32_t posSentLatI, posSentLonI;                 // (1.46) the place last told, and when (posSentMs; 0: none)
    uint32_t posSentMs;
    uint32_t nodeinfoReplyId;                         // (1.46) the request a name card answers
    uint32_t unreadNakMs;
    MtMqttSet mqtt;                                   // (1.46) lib/cpcore/mtmqtt.h
    MtMqttPkt* mq;                                    // the packets waiting for the app: MT_MQTTQ of them, only while on (mtmMqttSet)
    int mqHead, mqN;
    uint32_t mqttUp, mqttDown, mqttDropped;
    uint8_t mqttRx;                                   // what the last one from the server was (MtRx)
    bool mqttIn;                                      // the frame being read came from the server
    uint8_t sealCh;                                   // the last own frame: its channel, or private
    bool sealPki;
    uint32_t neighDueMs, neighReplyMs;                // (1.46) neighbour info on the air
    bool keyCopySaid;                                 // (1.46) the app told of another node with this device's key
    bool metric;                                      // (1.46) the screens' units, for the app's display page
    uint32_t ignoredFrames;                           // (1.46) dropped: from a node ignored
    bool quiet;                                       // (1.42) half the hour's duty share used: no name card or position of its own
    uint32_t nextId;
    MtNodeRec nodes[MT_NODES];
    int nNodes;
    MtChat chat[MT_CHAT];
    int nChat;                                        // oldest first
    uint8_t rawText[MT_RAW_KEPT][MT_DATA_PAYLOAD_MAX];   // (1.46) of the last texts that are not as shown (heap is short)
    uint8_t rawNext;
    int unread;
    struct { uint32_t from, id; } seen[MT_SEEN];
    int seenAt;
    uint32_t dmKept[MT_DM_KEPT];                      // (1.47.1) sender and id folded into one number (dmKey)
    uint8_t dmKeptAt;
    bool rxMark;                                      // (1.47.1) the private text being handled carries the mark
    bool sealMark;                                    // (1.47.1) for the frame being sealed: the mark, and the text's id when it goes
    uint32_t sealAgain;                               //   under a new one
    MtTx tx[MT_TXQ];
    uint32_t appIds[MT_APP_IDS];                      // (1.46) the app's last packets, so that one sent twice goes once
    uint8_t appIdAt;
    uint32_t lastTxMs;
    bool everSent;
    uint32_t nodeinfoDueMs, lastNodeinfoReplyMs;
    bool nodeinfoReplyDue;
    uint32_t nodeinfoReplyTo;
    bool askDue, everAsked;                           // (1.36.1) a node's name to ask for (askTo)
    uint32_t askTo, lastAskMs;
    uint8_t askHops, askWhy;                          // (1.45.1) the hop limit of that ask, and why (MtAskWhy)
    uint32_t askedNum[MT_ASKED_N], askedMs[MT_ASKED_N];   // (1.45.1) who was asked when (0: free); RAM only
    uint32_t askHourMs[MT_ASK_PER_HOUR];              // (1.45.1) the last asks' times (0: none)
    uint32_t asksSent;                                // (1.45.1) since switching on, for the log
    // the position, if sharing is on
    bool shareFix, hasFix;
    int32_t fixLatI, fixLonI, fixAlt;
    uint32_t posDueMs;
    // the phone
    bool phoneOn;                                     // a phone is connected and wants packets
    MtPhonePacket phoneQ[MT_PHONEQ];
    int phoneHead, phoneN;
    uint32_t phoneDropped;
    uint32_t heardFrames, sentFrames;
    uint32_t lastFrom;                                // (1.36.1) the node the last frame (not a copy) came from
    // (1.39) private messages: this device's key pair (the public key is me.publicKey), shared keys worked out
    bool pkiOn;
    uint8_t priv[32];
    struct { uint32_t num; uint8_t key[32]; uint32_t usedMs; bool used; } shared[MT_SHARED_CACHE];
    uint32_t rnd;                                     // for the extra nonce
    bool nodeinfoCh2Due;                              // the broadcast name card, again on the second channel
    uint8_t nodeinfoReplyCh;
    bool keySendDue;                                  // this device's name card (with its key) to keySendTo
    uint32_t keySendTo;
    uint8_t keySendCh;
    uint32_t keysLearned;                             // counts up when a node's key is learned (the app saves them)
    struct { uint32_t from, id, ms; } acked[4];       // the last acknowledgements made (MT_REACK_GAP_MS)
    int ackedAt;
    uint32_t pkiSent, pkiReceived, pkiRefused, sharedWorked;
    MtEvent ev[MT_EVENTS];                            // (1.39.1) the log's events not yet taken (oldest first)
    uint8_t evHead, evN;
    uint32_t evLost;                                  // events dropped because nobody took them
    // (1.41) settings the phone app may change (Settings: LoRa hop limit, Device, Position)
    uint8_t hops;                                     // hop limit of what this device sends (MT_HOPS to start with)
    uint32_t nodeinfoEveryMs, posEveryMs;
    bool okToMqtt;                                    // LoRa, "OK to MQTT": this device's packets may be uploaded (off)
    // (1.41) "where are you": answered with the shared position
    bool posReplyDue;
    uint32_t posReplyTo, lastPosReplyMs, posReplyId;
    uint8_t posReplyCh, posReplyHops;
    bool everPosReplied;
    // (1.41) airtime (ms) and counters, for the phone app
    uint32_t airRx[MT_AIR_RX_SLOTS], airTx[MT_AIR_TX_SLOTS];
    uint32_t airRxSlot, airTxSlot, airRxIdx, airTxIdx;   // when the current 10 s / 1 min slot began; which it is
    bool airStarted;
    uint32_t rxDupes, rxBad, traceAnswered;
    MtAirSeen airSeen[MT_AIR_SEEN];                   // (1.49)
    MtPath path;                                      // (1.49)
    uint32_t rxPort;                                  // (1.49) the port of the packet being handled (0: not read)
    uint32_t storeGen;                                // (1.41) counts up when the node list or the conversation changes
    uint32_t tickMs;                     // (1.41.1) millis() at the last mtmTick: the node list's ages are counted from it
    // (1.43) waypoints, oldest first; wpGen counts up when they change (the app saves them)
    MtWpRec wp[MT_WAYPOINTS];
    int nWp;
    uint32_t wpGen, wpLocked;
    uint8_t wpLast;                                   // MtWpIn of the last waypoint heard (for the app's log)
    uint32_t wpLastId;
    bool wpToMe;                                      // (1.48) it was sent to this node alone
    // (1.43) this device's telemetry: what is sent (off by default), when, and the readings the caller gives
    bool teleDev, teleEnv;
    uint32_t teleEveryMs, teleDevDueMs, teleEnvDueMs;
    MtDeviceStats devStats;
    bool hasDevStats;
    MtTelemetry env;                                  // kind MT_TELE_ENV when a reading is there
    bool teleReplyDue, everTeleReplied;
    uint32_t teleReplyTo, teleReplyId, lastTeleReplyMs;
    uint8_t teleReplyCh, teleReplyHops, teleReplyKind;
    uint32_t teleSent, teleHeard;
    // (1.44) role CLIENT: off by default (relayOn); everything below is used only while it is on
    bool relayOn;
    MtRelay rq[MT_RELAYQ];
    MtHist hist[MT_HIST + MT_HIST_OPAQUE];             // [0, MT_HIST): readable packets; then the others' private messages
    int histAt, histOpaqueAt;
    MtDuty relayAir;                                  // relays' time on the air, by the minute
    uint8_t rxVia;                                    // (1.46.1) the relay that brought the packet being handled (0: heard straight from its sender)
    uint8_t sealNextHop;                              // the next hop for the frame being sealed
    uint32_t relayed, relayCancelled, relayDropped, relayOverBudget, relayAgain;
    uint32_t routesLearned, routesDropped;
    uint32_t lastRelayFrom;                           // (for the app's log)
    // (1.45) packet signing as Meshtastic 2.8 (pre-release) signs: off by default (signOn); needs the private key
    bool signOn;
    bool edReady;                                     // edA / edPub made from the private key
    uint8_t edA[32], edPub[32];                       // the XEdDSA key pair (secret scalar, Ed25519 public key)
    uint32_t sigTokMs;                                // verifications allowed: a token every MT_SIG_TOKEN_MS, MT_SIG_BURST at most
    uint8_t sigTokens;
    struct { uint32_t from, id; uint8_t dig[16]; } sigGood[MT_SIG_CACHE];   // copies already verified (relays' copies)
    int sigGoodAt;
    uint32_t signedSent, sigVerified, sigBad, sigNoKey, sigSkipped, identityKept;
    // (1.45.2) direct messages relayed or finished (late acknowledgements), the queue's order, keys
    MtDone done[MT_DONE];
    int doneAt;
    uint32_t txSeq;
    struct { uint32_t num, ms; } keyAsk[MT_KEY_ASKS];
    int keyAskAt;
    struct { uint32_t num, ms; } keyMiss[MT_KEY_MISSES];
    int keyMissAt;
    // the caller's key store (the card's keys.txt): a node's key and channel, or false; null = none
    void (*heavy)(bool start);                        // (1.46) told around each key calculation (null: nobody)
    bool (*keyLookup)(void* ctx, uint32_t num, uint8_t key[32], uint8_t* ch);
    void* keyCtx;
    uint32_t keysFound, relayedDone, lateAcks, keyWaits, keyCame, sentUnlocked;
    uint32_t relayedEnded;                            // (1.45.3) ended "relayed" after MT_TRIES tries without an ack
    uint32_t dmPeer[8];                               // (1.45.3) the last nodes direct texts went to or came from (newest
    uint8_t dmPeerAt;                                 //   last): they make room last in a full node list
};
// (1.45) Packet signing on or off. On (with a private key): this device signs what Meshtastic 2.8 signs except its name
// card (2.8 takes a signed name card only from a node whose number is the CRC-32 of its key, and this device keeps its
// number): broadcasts and its position, never traceroutes, private messages or packets it passes on, and only when the
// 66 bytes fit. Packets heard are judged as 2.8 judges them: a bad or damaged signature, dropped (not shown, not passed
// on); a good one, marked; none, or no key to check it with, taken unmarked. A node once verified keeps its name and
// role against unsigned name cards (2.8's Balanced policy). Off: as 1.44 (the signature field is not looked at).
// The working block (ed25519WorkBytes) is taken here when switched on and kept until off: false, and signing left off,
// if the heap cannot give it.
bool mtmSetSigning(MtMesh* m, bool on);
// (1.44) Role CLIENT on or off. Off: nothing waiting is sent, the history and the routes are forgotten, the name card says
// CLIENT_MUTE again.
void mtmSetRelay(MtMesh* m, bool on);
// Relays' airtime in the last hour (ms) and their share allowed (ms).
uint32_t mtmRelayAirMs(MtMesh* m, uint32_t nowMs);
uint32_t mtmRelayBudgetMs();

bool mtmEventPop(MtMesh* m, MtEvent* out);           // (1.39.1) the oldest event not yet taken
void mtmInit(MtMesh* m, uint32_t myNum, const char* longName, const char* shortName, uint32_t nowMs, uint32_t idSeed);
// A frame from the radio. `unixNow`: the clock (0 if not known).
MtRx mtmOnFrame(MtMesh* m, const uint8_t* f, int n, int rssi, float snr, uint32_t nowMs, uint32_t unixNow);
// The next frame to send, if one is due (0: nothing). The caller sends it at once.
int mtmNextTx(MtMesh* m, uint32_t nowMs, uint32_t unixNow, uint8_t* frame, int cap);
// (1.41.1) Call every loop: keeps the time for the node list's order and the position's deadline from going stale
// while nothing can be sent (no fix, sharing off), so neither reads wrong once millis() has moved on 24.8 days.
void mtmTick(MtMesh* m, uint32_t nowMs);
bool mtmTxDue(const MtMesh* m, uint32_t nowMs);
// (1.45.2) An acknowledgement is due: it goes even inside the 2.5 s between two packets of this device (as Meshtastic's).
bool mtmAckDue(const MtMesh* m, uint32_t nowMs);
// (1.46) An acknowledgement not sent yet: the ms until it is due (0: now), -1 none waiting.
int mtmAckWaitMs(const MtMesh* m, uint32_t nowMs);
// A text typed on this device: to MT_BROADCAST or a node. false: too many waiting.
// (1.39) A direct message goes private when the addressee's key is known (else on the channel it was last heard on).
bool mtmSendText(MtMesh* m, const char* text, uint32_t to, uint32_t nowMs, uint32_t unixNow, uint8_t ch = 0);
// (1.41) A reply to a message (replyId), or a reaction to it (emoji: the text is the emoji itself).
bool mtmSendReply(MtMesh* m, const char* text, uint32_t to, uint32_t replyId, bool emoji, uint32_t nowMs, uint32_t unixNow,
                  uint8_t ch = 0);
// (1.41) The node list and the conversation from the card, after a restart (lib/cpcore/mtstore.h): a node is listed
// (and given to the phone app) but not counted as heard; a text keeps its state, except one still being sent (failed).
void mtmRestoreNode(MtMesh* m, const MtNodeRec* r);
void mtmRestoreChat(MtMesh* m, const MtChat* c);
// (1.41) Forget one node (the phone app's "remove node"): its name, place and key. False if it is not known.
bool mtmRemoveNode(MtMesh* m, uint32_t num);
bool mtmNodeFlag(MtMesh* m, uint32_t num, uint8_t flag, bool on);   // (1.46) false: no such node
void mtmClearNodes(MtMesh* m, bool keepFavorites);          // (1.46) the whole list, keys and all
// (1.41) A node or text added as a contact from the phone app (its card or QR code): name and key, not heard yet.
bool mtmAddContact(MtMesh* m, uint32_t num, const MtUser* u, uint32_t nowMs);
uint32_t mtmRandom(MtMesh* m);
// (1.45.2) How long until a packet of `bytes` (whole frame) that wants an acknowledgement is tried again, as
// Meshtastic 2.7.26 (see MT_TRIES); and the delay of an acknowledgement (0 .. 2^CW - 1 slots).
uint32_t mtmRetryMs(MtMesh* m, int bytes, uint32_t nowMs);
// (1.45.3) (1.46: an acknowledgement that wants one itself is tried as often as Meshtastic tries anything)
inline int mtmTriesOf(const MtTx* t) { return t->to == MT_BROADCAST || t->d.portnum == MT_PORT_ROUTING ? MT_TRIES_BROADCAST : MT_TRIES_ALL; }
// (1.46.1) its quick tries are over, only late ones are left
inline bool mtmTxLate(const MtTx* t) { return t->used && t->wantAck && t->to != MT_BROADCAST && t->d.portnum != MT_PORT_ROUTING && t->tries >= MT_TRIES; }
int mtmTxRoom(const MtMesh* m);       // (1.46.1) places a new text could have: the free ones and those of texts in their late tries
uint32_t mtmAckDelayMs(MtMesh* m, uint32_t nowMs);
bool mtmTxSoon(const MtMesh* m, uint32_t nowMs, uint32_t withinMs);   // (1.47.1) a text's next try (late ones too) or an acknowledgement is due within that time
// (1.45.2) A notice for the phone app (a ClientNotification: both apps show it as an alert), about packet replyId (0 none).
// (1.46) The nodes heard directly, for the app (reqId: it asked). False: none, or switched off.
bool mtmTextWaits(const MtMesh* m, bool quickOnly = false);   // (1.46.1) quickOnly: not those in their late tries                    // a text of this device is not through yet
bool mtmPhoneNeighbours(MtMesh* m, uint32_t nowMs, uint32_t unixNow, uint32_t reqId = 0);
void mtmPhoneNotice(MtMesh* m, uint32_t replyId, const char* text, uint32_t unixNow);
// (1.45.2) The key store (keys.txt): looked up when writing to a node without a key, and when a private message comes
// from one. `fn` null: none.
void mtmSetKeyStore(MtMesh* m, bool (*fn)(void* ctx, uint32_t num, uint8_t key[32], uint8_t* ch), void* ctx);
// (1.41) Airtime: a frame heard (tx false) or sent, `ms` long; and the shares Meshtastic reports, in percent.
void mtmAirtime(MtMesh* m, uint32_t nowMs, uint32_t ms, bool tx);
float mtmChannelUtil(MtMesh* m, uint32_t nowMs);
float mtmAirUtilTx(MtMesh* m, uint32_t nowMs);
// How long a LoRa frame of `bytes` takes on the air at LongFast (SF11, 250 kHz, 4/5, 16-symbol preamble, CRC on).
uint32_t mtLongFastAirtimeMs(int bytes);
int mtmOnlineNodes(const MtMesh* m, uint32_t nowMs);
// (1.41) This device's telemetry for the phone app only (never sent on the air), as a Meshtastic node gives it to its
// own app: device metrics (every minute) or local stats (every 15 minutes).
void mtmPhoneTelemetry(MtMesh* m, const MtDeviceStats* st, bool local, uint32_t nowMs, uint32_t unixNow, uint32_t reqId = 0);
// (1.43) Telemetry on the air. What this device sends (both off by default; every `everyS` seconds, at least
// MT_TELE_MIN_S); its readings (the device's: battery, voltage, uptime; the environment: null when no unit is fitted
// or its reading is old). Others' telemetry is read into their node records (MTR_TELEMETRY).
void mtmTeleSend(MtMesh* m, bool dev, bool env, uint32_t everyS, uint32_t nowMs);
void mtmTeleReadings(MtMesh* m, const MtDeviceStats* st, const MtTelemetry* env);
// (1.43) Waypoints: one heard (or from this device's app, from = myNum). The rules of Meshtastic's apps: an expiry in
// the past (or before MT_WP_CLOCK_FLOOR, as the app's delete with expire = 1) deletes it; 0 never expires; a waypoint
// locked to a node is changed or deleted only by that node; one without a position (or at 0, 0) is not kept.
MtWpIn mtmWaypointIn(MtMesh* m, const MtWaypoint* w, uint32_t from, uint8_t ch, uint32_t nowMs, uint32_t unixNow);
bool mtmWaypointRemove(MtMesh* m, uint32_t id);            // from this device only (the list's x)
void mtmWaypointsExpire(MtMesh* m, uint32_t unixNow);
// (1.43) A waypoint from the card (in the order saved: oldest first). Not taken: a duplicate, one past its expiry
// (MT_WP_CLOCK_FLOOR, or the clock if known), one without a position, or a full list. Does not count as a change.
bool mtmWaypointRestore(MtMesh* m, const MtWpRec* r, uint32_t unixNow);
// (1.39) Private messages on: this device's private key (32 random bytes, clamped here) and a random seed.
void mtmSetKeys(MtMesh* m, const uint8_t priv[32], uint32_t seed);
// (1.39) A node's public key from elsewhere (saved on the card, or from the phone app): kept if it has none yet.
// `heard` false: the node is not heard yet (not listed until it is). False for a bad key or one that differs.
bool mtmNodeKey(MtMesh* m, uint32_t num, const uint8_t key[32], uint8_t ch, uint32_t nowMs, bool heard);
// (1.39) Forget every node's key (a node that made a new key is otherwise refused for good: the first key is kept).
void mtmForgetKeys(MtMesh* m);
// (1.39) Whether a direct message to `to` would go private now.
bool mtmPkiFor(const MtMesh* m, uint32_t to);
// (1.37) The second channel (1 to 11 characters, the default public key), or none with "". False for a bad name.
// (1.42) It is channel 1: this sets channel 1 to that name with the default key, or switches it off.
bool mtmSetChannel2(MtMesh* m, const char* name);
// (1.42) The channels and the preset's name (for a channel without a name of its own). Texts and nodes on a channel
// that is switched off stay listed; what is sent goes on the primary instead.
void mtmSetChannels(MtMesh* m, const MtChannels* c, const char* presetName);
bool mtmChannelOn(const MtMesh* m, int ch);
bool mtChannelNameOk(const char* name);
// A packet from the phone (ToRadio.packet, already decoded): its id is kept when set. A position (the phone's own
// location) follows this device's rule: refused while sharing is off, rounded and without height when it is on.
// (1.39) `pki`: the app asks for a private message, with the addressee's key in `pubKey` (32 bytes, or null); the
// key is learned if this device has none. MTSEND_NOKEY: private asked but no key; MTSEND_TOOLARGE: no room for the lock.
enum MtPhoneSend { MTSEND_QUEUED, MTSEND_FULL, MTSEND_PRIVATE, MTSEND_NOKEY, MTSEND_TOOLARGE };
MtPhoneSend mtmSendFromPhone(MtMesh* m, uint32_t to, uint32_t id, bool wantAck, uint8_t hopLimit, const MtData* d, uint32_t nowMs,
                             uint32_t unixNow, uint8_t ch = 0, bool pki = false, const uint8_t* pubKey = nullptr);
int mtmTxFree(const MtMesh* m);
void mtmPhoneEnv(MtMesh* m, uint32_t unixNow);             // (1.46) this device's own environment readings, for the app
uint32_t mtmPosBits(const MtMesh* m, int ch);              // (1.46) 0: no position on this channel
void mtmSetFix(MtMesh* m, bool hasFix, double lat, double lon, int altM);
void mtmShareFix(MtMesh* m, bool on, uint32_t nowMs);
// The phone's queue.
void mtmPhoneOn(MtMesh* m, bool on);
bool mtmPhonePop(MtMesh* m, MtPhonePacket* out);
void mtmPhonePush(MtMesh* m, const MtPhonePacket* p);
// (1.36.1) Texts the phone app has not had yet (received or written here while it was away), oldest first, put in its
// queue while there is room; as a Meshtastic radio does, so the app's channel shows what the Cardputer shows.
void mtmPhoneHas(MtMesh* m, uint32_t from, uint32_t id, bool has);   // (1.46) handed over / not read after all
int mtmPhoneBacklog(const MtMesh* m);
// (1.47.1) What a routing packet for the app says about one of this device's texts (MtChatState; 0: nothing), and owing it.
uint8_t mtmPhoneSays(const MtMesh* m, const MtPhonePacket* p);
void mtmPhoneOwe(MtMesh* m, uint32_t appId, uint8_t state);
void mtmChatRaw(MtMesh* m, MtChat* c, const uint8_t* b, int n);         // (1.46) keeps a text's own bytes when text is not the same
void mtmPhoneFill(MtMesh* m);
// A routing answer for the phone about one of its packets (Routing.error_reason; 0 = delivered).
void mtmPhoneRouting(MtMesh* m, uint32_t requestId, uint32_t err, uint32_t unixNow);
const MtNodeRec* mtmNode(const MtMesh* m, uint32_t num);
// A name to show for a node: its long name, else its short name, else "!xxxxxxxx".
void mtmNodeName(const MtMesh* m, uint32_t num, char* out, int cap);
// (1.45.1) The node is opened (why MT_ASK_OPENED) or written to (MT_ASK_WRITTEN) on this device: asked for its name if
// it has none yet, its distance is known and the limits allow (see MT_ASK_GAP_MS). True when an ask was queued.
bool mtmAskName(MtMesh* m, uint32_t num, uint32_t nowMs, uint8_t why);
// Asks in the last hour (for the log and the tests).
int mtmAsksLastHour(const MtMesh* m, uint32_t nowMs);
// Nodes by when they were last heard, newest first: up to `cap` indexes into m->nodes.
// (NightSignal 1.1) the nodes for the card, the ones to keep first in front: marked ones, those written to, then the
// newest heard. Not a node of which only the key is known.
int mtmNodesToKeep(const MtMesh* m, int* idx, int cap);
int mtmNodesByHeard(const MtMesh* m, int* idx, int cap);
// Text cleaned for the screen: printable ASCII kept; accents dropped (e -> e); common emoji by name, "(wave)"
// (1.35.3), other pictographs "(emoji)"; other alphabets and broken bytes '?', one per character.
void mtmCleanText(const uint8_t* in, int len, char* out, int cap);
