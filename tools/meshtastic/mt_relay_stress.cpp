// Relay stress test (1.44): NightGlass's role CLIENT (lib/cpcore/mtmesh.cpp, the real code) in many modelled Meshtastic
// meshes, to show that it cannot flood. Run it with tools/mt_relay_stress.sh.
//   .pio/stress/mt_relay_stress [runs] [first seed]
//
// The channel: LongFast airtime from each frame's length (lib/cpcore/mtradio.cpp); every radio is half duplex (it hears
// nothing while it sends); two frames heard at one place at the same time are both lost unless one is at least 6 dB
// stronger; each link (one direction) has its own chance of getting a frame through and its own SNR. A node does not
// start sending while it hears a frame arriving (as Meshtastic's channel activity detection).
//
// Nodes:
// - Cardputers (CP): the real MtMesh, role CLIENT on (relayOn), polled every 10 ms like src/meshapp.cpp, each sending
//   its own name cards and now and then a direct message.
// - Stock Meshtastic nodes (ST), written here from Meshtastic 2.7.26's FloodingRouter / NextHopRouter, independently of
//   the Cardputer's code: rebroadcast mode ALL, the SNR-weighted wait, a CLIENT gives its copy up on hearing another, a
//   ROUTER goes in the early window and never gives up, the sender's own repeat passed on again (no limit), a copy
//   with more hops replacing the one waiting. Their own packets (texts, direct messages with acknowledgements and
//   retries, name cards) come from an MtMesh of their own with role CLIENT_MUTE.
// - A hostile node (HX) in some layouts: frames from made-up senders to a node everyone knows (private-message shaped,
//   so a Cardputer may pass them on), and replays of real frames with hop_start = hop_limit = 7 (as if the sender
//   itself tried again), as fast as the channel allows.
//
// Layouts: a clique (everyone hears everyone), a chain of Cardputers (S - CP - CP - CP - D), a ring of Cardputers, a
// random mesh, a random mesh with the hostile node, the chain with the role switched off, and (1.45) the random mesh
// with the hostile node where every node signs (Meshtastic 2.8's signing, each knowing the others' keys) and the hostile
// node also sends forged copies of signed broadcasts (the text changed, the signature kept).
//
// Checked for every frame a Cardputer sends that is not its own (a relay):
//  R1 it was heard before by that Cardputer, from another node, with hops left, an id, not to the Cardputer, and with
//     no next hop or the Cardputer's own as next hop;
//  R2 the same bytes as heard (to, from, id, channel hash, the encrypted part, hop_start, want_ack, via_mqtt), one hop
//     fewer than a copy heard, and the Cardputer's own byte as the relay;
//  R3 a packet of an honest node passed on MT_RELAY_MAX times at most (one the hostile node replays: R4 and R5 bound
//     it, as the history cannot hold everything forever; (1.46.1) counted afresh once so many other packets were
//     heard after it that it cannot be remembered (MT_HIST; private ones MT_HIST_OPAQUE): its sender's late tries come minutes later); any packet passed on promptly (within the
//     longest wait and MT_RELAY_HOLD_MS of the last copy heard), never late;
//  R4 relays' airtime in any 59 minutes within the budget (mtmRelayBudgetMs);
//  R5 no more relays than frames heard that could be passed on (each relay answers a frame heard);
//  R6 role off: no relay at all;
//  R7 the clique: on average at most 2 Cardputer relays for a broadcast (the others give their copies up);
//  R8 the chain: broadcasts from one end reach the other through Cardputers alone (half at least: the third Cardputer
//     and the first cannot hear each other, so their frames collide at the second now and then; 75 to 90 % is usual),
//     and none with the role off;
//  R9 (1.45) signing: no forged copy passed on; forged copies were judged (and refused) and real signatures checked;
//  R10 (1.45.3; 1.46: the acknowledgement of a text has its own limits, stock's) a Cardputer's own direct message: never tried again after its real acknowledgement was taken; at most
//     MT_TRIES_ALL tries; each at least MT_PROCESSING_MS + MT_TRY_EXTRA_MS after the one before, (1.46.1) the late
//     ones at least their MT_LATE_MS (also after a copy heard
//     passed on, when the tries go on: 1.45.2's rule, no try after that, is gone); across all layouts some direct
//     messages were heard passed on (the path is exercised); (1.47.1) a try under a new packet id counts for its text; the late acknowledgements taken are counted;
// and no AddressSanitizer / UndefinedBehaviorSanitizer error. tools/mt_relay_stress.sh mutate builds copies of the
// Cardputer's code broken on purpose (no history, no hop taken off, no giving up, no budget), to show the checks catch
// each. TRACE_ID=<packet id in hex> prints what each Cardputer heard and passed on of that packet.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <algorithm>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "mtmesh.h"
#include "mtradio.h"

static uint64_t rs;
static uint32_t r32() { rs ^= rs << 13; rs ^= rs >> 7; rs ^= rs << 17; return (uint32_t)(rs >> 11); }
static double ru() { return (r32() & 0xffffff) / 16777216.0; }
static int ri(int a, int b) { return a + (int)(r32() % (uint32_t)(b - a + 1)); }

static const uint32_t UNIX = 1797570000u;
static const int MAXN = 12;
static const uint32_t STEP = 10;

static uint32_t airMs(int len) { return mtFrameAirMs(len, 11, 250.0f, 5); }
static uint32_t rd32(const uint8_t* p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static void wr32(uint8_t* p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }

enum Kind { CP, ST_CLIENT, ST_ROUTER, HX };
struct Link { double p, snr; };
static Link L[MAXN][MAXN];
static int N;
static Kind kind[MAXN];
static uint32_t num[MAXN];
static MtMesh mesh[MAXN];                     // CP: the Cardputer; ST: its own packets; HX: unused

struct Frame { std::vector<uint8_t> d; };
struct Tx { int who; uint32_t t0, t1; std::vector<uint8_t> d; };
static std::vector<Tx> air;
static uint32_t busyUntil[MAXN];

// ---------------------------------------------------------------- the stock node's router (from Meshtastic's source)
struct StPkt { uint8_t highHop; bool queued; size_t qi; };
struct StQ { bool used; uint32_t due; std::vector<uint8_t> d; uint32_t from, id; };
struct Stock {
    std::map<std::pair<uint32_t, uint32_t>, StPkt> hist;
    std::vector<StQ> q;
};
static Stock st[MAXN];
static const uint32_t SLOT = 28;              // LongFast: 2.5 x 8.192 ms + 7.6 ms

static uint32_t stDelay(int i, float snr) {
    long cw = ((long)snr + 20) * 5 / 30 + 3;
    if (cw < 3) cw = 3;
    if (cw > 8) cw = 8;
    if (kind[i] == ST_ROUTER) return (uint32_t)ri(0, (int)(2 * cw) - 1) * SLOT;
    return 16u * SLOT + (uint32_t)ri(0, (1 << cw) - 1) * SLOT;
}

static void stHeard(int i, const std::vector<uint8_t>& f, float snr, uint32_t now) {
    if (f.size() < 16) return;
    const uint32_t to = rd32(&f[0]), from = rd32(&f[4]), id = rd32(&f[8]);
    const uint8_t hop = f[12] & 7, hopStart = f[12] >> 5, nh = f[14];
    if (from == num[i] || to == num[i] || id == 0) return;
    const bool may = hop > 0 && (nh == 0 || nh == (num[i] & 0xff)) && to != 1;
    auto key = std::make_pair(from, id);
    auto it = st[i].hist.find(key);
    auto queue = [&](StPkt& p) {
        StQ e;
        e.used = true;
        e.due = now + stDelay(i, snr);
        e.d = f;
        e.d[12] = (uint8_t)((e.d[12] & ~7u) | (uint8_t)(hop - 1));
        e.d[14] = 0;
        e.d[15] = (uint8_t)(num[i] & 0xff);
        e.from = from;
        e.id = id;
        p.queued = true;
        p.qi = st[i].q.size();
        st[i].q.push_back(e);
    };
    if (it == st[i].hist.end()) {
        StPkt p = {hop, false, 0};
        if (may) queue(p);
        st[i].hist[key] = p;
        return;
    }
    StPkt& p = it->second;
    const bool waiting = p.queued && st[i].q[p.qi].used;
    if (hop > p.highHop) {
        p.highHop = hop;
        if (waiting && may) { st[i].q[p.qi].used = false; queue(p); return; }
    }
    if (hopStart > 0 && hopStart == hop) {               // the sender again: relayed again if not waiting
        if (!waiting && may) queue(p);
        return;
    }
    if (waiting && kind[i] == ST_CLIENT) st[i].q[p.qi].used = false;
}

// ---------------------------------------------------------------- the checks' records (per Cardputer)
// A copy as heard, without the fields a relay changes (hop limit, next hop, relay byte)
static std::vector<uint8_t> norm(const std::vector<uint8_t>& f) {
    std::vector<uint8_t> v = f;
    v[12] &= (uint8_t)~7u;
    v[14] = v[15] = 0;
    return v;
}
struct Heard { std::set<uint8_t> hops; std::set<std::vector<uint8_t>> copies; bool eligible = false; uint32_t lastMs = 0; };
struct CpRec {
    std::map<std::pair<uint32_t, uint32_t>, Heard> heard;
    std::map<std::pair<uint32_t, uint32_t>, int> relays;
    std::vector<std::pair<uint32_t, uint32_t>> last[2];   // (1.46.1) the last MT_HIST packets heard, first heard first; and
                                                          // the last MT_HIST_OPAQUE private ones of others
    std::vector<std::pair<uint32_t, uint32_t>> relayAir;   // (time, ms)
    uint64_t eligibleFrames = 0, relayCount = 0;
    std::set<uint32_t> acked;                          // (1.45.3) own direct messages whose real ack was taken
    std::set<uint32_t> ackIds;                         // (1.46) its acknowledgements that want one
    std::map<uint32_t, std::vector<uint32_t>> tries;   // (1.45.3) when each own direct message went
};
static CpRec rec[MAXN];
static std::map<std::pair<uint32_t, uint32_t>, uint32_t> firstSent;   // honest packets: when first on the air
static std::set<uint32_t> honest;
static std::set<std::pair<uint32_t, uint32_t>> replayed;            // packets the hostile node sent again
static std::set<std::vector<uint8_t>> forged;                        // (1.45) forged copies, as norm() gives them
static int fails;
static uint64_t maxRelayAir;                          // the most relay airtime of one Cardputer in 59 minutes (per layout)
static char failWhat[256];

static void fail(const char* what, int seed) {
    if (fails++ < 12) printf("  FAIL seed %d: %s\n", seed, what);
    snprintf(failWhat, sizeof(failWhat), "%s", what);
}

// R3's own count of what Cardputer i can remember: its own packets and those of others, in the order first met
static void canRecall(int i, const std::pair<uint32_t, uint32_t>& key, bool priv) {
    auto& l = rec[i].last[priv];
    if (std::find(l.begin(), l.end(), key) != l.end()) return;
    l.push_back(key);
    if (l.size() > (size_t)(priv ? MT_HIST_OPAQUE : MT_HIST)) { rec[i].relays.erase(l.front()); l.erase(l.begin()); }
}

// A frame a Cardputer heard (whole and undamaged)
static void cpHeard(int i, const std::vector<uint8_t>& f, uint32_t now) {
    if (f.size() < 16) return;
    const uint32_t from = rd32(&f[4]), id = rd32(&f[8]), to = rd32(&f[0]);
    if (from == num[i]) return;
    const auto key = std::make_pair(from, id);
    Heard& h = rec[i].heard[key];
    if (getenv("TRACE_ID") && strtoul(getenv("TRACE_ID"), 0, 16) == id) {
        const MtHist* hh = nullptr;
        for (auto& x : mesh[i].hist) if (x.used && x.from == from && x.id == id) hh = &x;
        printf("   node %d heard %08x/%08x hop %d start %d relay %02x nh %02x | hist %s queued %d relays %d\n", i, from, id, f[12] & 7, f[12] >> 5, f[15], f[14],
               hh ? "yes" : "no", hh ? hh->queued : -1, hh ? hh->relays : -1);
    }
    h.copies.insert(norm(f));
    h.hops.insert(f[12] & 7);
    h.lastMs = now;
    canRecall(i, key, f[13] == 0 && to != MT_BROADCAST);
    const uint8_t nh = f[14];
    const bool el = (f[12] & 7) > 0 && id != 0 && to != num[i] && from != 0 && to != 1 && (nh == 0 || nh == (num[i] & 0xff));
    if (el) { rec[i].eligibleFrames++; h.eligible = true; }
}

static void cpSent(int i, const std::vector<uint8_t>& f, uint32_t now, int seed, int mode) {
    const uint32_t from = rd32(&f[4]), id = rd32(&f[8]), to = rd32(&f[0]);
    if (from == num[i]) { canRecall(i, std::make_pair(from, id), false); return; }   // its own packet
    rec[i].relayCount++;
    char w[200];
    if (mode == 5) { snprintf(w, sizeof w, "R6 role off, yet node %d passed on %08x/%08x", i, from, id); fail(w, seed); return; }
    auto key = std::make_pair(from, id);
    auto it = rec[i].heard.find(key);
    if (forged.count(norm(f))) { snprintf(w, sizeof w, "R9 node %d passed on a forged copy of %08x/%08x", i, from, id); fail(w, seed); }
    if (it == rec[i].heard.end() || !it->second.eligible) {
        snprintf(w, sizeof w, "R1 node %d passed on %08x/%08x, never heard as one to pass on", i, from, id);
        fail(w, seed);
        return;
    }
    const Heard& h = it->second;
    if (to == num[i] || id == 0) { snprintf(w, sizeof w, "R1 node %d passed on a frame to itself or with id 0", i); fail(w, seed); }
    if (!h.copies.count(norm(f))) { snprintf(w, sizeof w, "R2 node %d changed %08x/%08x beyond hop, next hop and relay", i, from, id); fail(w, seed); }
    if (!h.hops.count((uint8_t)((f[12] & 7) + 1))) {
        snprintf(w, sizeof w, "R2 node %d sent %08x/%08x with %d hops, not one fewer than a copy heard", i, from, id, f[12] & 7);
        fail(w, seed);
    }
    if (f[15] != (num[i] & 0xff)) { snprintf(w, sizeof w, "R2 node %d: relay byte %02x", i, f[15]); fail(w, seed); }
    const int k = ++rec[i].relays[key];
    if (getenv("TRACE_ID") && strtoul(getenv("TRACE_ID"), 0, 16) == id) printf("   %u node %d SENT relay hop %d (%d)\n", now, i, f[12] & 7, k);
    if (honest.count(from) && !replayed.count(key)) {
        if (k > MT_RELAY_MAX) { snprintf(w, sizeof w, "R3 node %d passed on %08x/%08x %d times", i, from, id, k); fail(w, seed); }
    }
    // never late: within the longest wait (2 x 8 slots + 255 slots) and MT_RELAY_HOLD_MS of the last copy heard
    if (now - h.lastMs > 16u * SLOT + 255u * SLOT + MT_RELAY_HOLD_MS + STEP) {
        snprintf(w, sizeof w, "R3 node %d passed on %08x/%08x %u ms after the last copy heard", i, from, id, now - h.lastMs);
        fail(w, seed);
    }
    rec[i].relayAir.push_back(std::make_pair(now, airMs((int)f.size())));
    uint64_t sum = 0;
    for (auto& e : rec[i].relayAir)
        if (now - e.first < 59u * 60u * 1000u) sum += e.second;
    if (sum > maxRelayAir) maxRelayAir = sum;
    if (sum > mtmRelayBudgetMs()) { snprintf(w, sizeof w, "R4 node %d: %llu ms of relays in 59 minutes", i, (unsigned long long)sum); fail(w, seed); }
    if (rec[i].relayCount > rec[i].eligibleFrames) { snprintf(w, sizeof w, "R5 node %d: more relays than frames heard", i); fail(w, seed); }
}

// ---------------------------------------------------------------- the run
struct Stats { double clique = 0; int cliqueN = 0; int chainSent = 0, chainGot = 0; uint64_t relays = 0, hostile = 0, frames = 0, forgedSent = 0, sigBad = 0, sigOk = 0,
               relayedDone = 0, lateAcks = 0, newIds = 0; };

static void layout(int mode) {
    for (int i = 0; i < MAXN; i++)
        for (int j = 0; j < MAXN; j++) L[i][j] = {0, 0};
    auto link = [](int a, int b, double p) {
        L[a][b] = {p, -12.0 + ru() * 20.0};
        L[b][a] = {p, L[a][b].snr + (ru() - 0.5) * 4.0};
    };
    if (mode == 0) {                                     // clique: 3 stock (one ROUTER), 5 Cardputers
        N = 8;
        for (int i = 0; i < N; i++) kind[i] = i < 2 ? ST_CLIENT : i == 2 ? ST_ROUTER : CP;
        for (int i = 0; i < N; i++)
            for (int j = i + 1; j < N; j++) link(i, j, 0.9 + ru() * 0.1);
    } else if (mode == 1 || mode == 5) {                 // chain: S - CP - CP - CP - D (5: the role off)
        N = 5;
        for (int i = 0; i < N; i++) kind[i] = (i == 0 || i == 4) ? ST_CLIENT : CP;
        for (int i = 0; i + 1 < N; i++) link(i, i + 1, 0.92 + ru() * 0.08);
    } else if (mode == 2) {                              // ring of 6 Cardputers, 2 stock nodes on it
        N = 8;
        for (int i = 0; i < N; i++) kind[i] = i < 6 ? CP : ST_CLIENT;
        for (int i = 0; i < 6; i++) link(i, (i + 1) % 6, 0.85 + ru() * 0.15);
        link(6, 0, 0.9);
        link(7, 3, 0.9);
    } else {                                             // random mesh (4: with the hostile node)
        N = mode == 4 || mode == 6 ? 11 : 10;
        for (int i = 0; i < N; i++) kind[i] = i < 4 ? ST_CLIENT : i == 4 ? ST_ROUTER : CP;
        if (mode == 4 || mode == 6) kind[N - 1] = HX;
        for (int i = 0; i < N; i++)
            for (int j = i + 1; j < N; j++)
                if (ru() < 0.4) link(i, j, 0.5 + ru() * 0.5);
        for (int i = 1; i < N; i++)                      // connected
            if (L[i][i - 1].p == 0) link(i, i - 1, 0.7 + ru() * 0.3);
        if (mode == 4 || mode == 6)
            for (int j = 0; j < N - 1; j++) link(N - 1, j, 0.9);   // the hostile node is heard by everyone
    }
}

static bool hearsSomething(int j, uint32_t now) {
    for (auto& t : air)
        if (t.who != j && t.t0 <= now && now < t.t1 && L[t.who][j].p > 0) return true;
    return false;
}

static std::set<std::pair<uint32_t, uint32_t>>* chainGot;   // the chain: S's broadcasts heard by D

static void deliver(const Tx& t) {
    for (int j = 0; j < N; j++) {
        if (j == t.who || L[t.who][j].p <= 0) continue;
        bool sending = false;                            // half duplex: it sent during this frame
        for (auto& o : air)
            if (o.who == j && o.t0 < t.t1 && t.t0 < o.t1) sending = true;
        const bool dbg = getenv("CHAIN_DEBUG") && chainGot && rd32(&t.d[4]) == num[0] && rd32(&t.d[0]) == MT_BROADCAST;
        if (sending && dbg) printf("  chain %08x: node %d was sending\n", rd32(&t.d[8]), j);
        if (sending) continue;
        bool lost = false;
        for (auto& o : air) {                            // another frame at j at the same time, not 6 dB weaker
            if (&o == &t || o.who == j || L[o.who][j].p <= 0 || !(o.t0 < t.t1 && t.t0 < o.t1)) continue;
            if (L[o.who][j].snr > L[t.who][j].snr - 6.0) {
                lost = true;
                if (getenv("CHAIN_DEBUG") && chainGot && rd32(&t.d[4]) == num[0])
                    printf("  chain %08x: at node %d, node %d's frame from %08x to %08x id %08x (%u-%u vs %u-%u)\n", rd32(&t.d[8]), j, o.who,
                           rd32(&o.d[4]), rd32(&o.d[0]), rd32(&o.d[8]), o.t0, o.t1, t.t0, t.t1);
            }
        }
        if (lost && dbg) printf("  chain %08x: node %d: collision\n", rd32(&t.d[8]), j);
        if (lost) continue;
        if (ru() > L[t.who][j].p) { if (dbg) printf("  chain %08x: node %d: link loss\n", rd32(&t.d[8]), j); continue; }
        const float snr = (float)L[t.who][j].snr;
        if (getenv("CHAIN_DEBUG") && chainGot && rd32(&t.d[4]) == num[0] && rd32(&t.d[0]) == MT_BROADCAST)
            printf("  chain %08x: node %d hears node %d's copy (hop %d)\n", rd32(&t.d[8]), j, t.who, t.d[12] & 7);
        if (chainGot && j == 4 && rd32(&t.d[4]) == num[0] && rd32(&t.d[0]) == MT_BROADCAST)
            chainGot->insert(std::make_pair(rd32(&t.d[4]), rd32(&t.d[8])));
        if (kind[j] == CP) {
            cpHeard(j, t.d, t.t1);
            mtmOnFrame(&mesh[j], t.d.data(), (int)t.d.size(), -100, snr, t.t1, UNIX);
            for (int c = 0; c < mesh[j].nChat; c++)          // (R10) its own direct messages now acknowledged
                if (mesh[j].chat[c].from == num[j] && mesh[j].chat[c].state == MTC_DELIVERED) rec[j].acked.insert(mesh[j].chat[c].id);
        } else if (kind[j] != HX) {
            mtmOnFrame(&mesh[j], t.d.data(), (int)t.d.size(), -100, snr, t.t1, UNIX);
            stHeard(j, t.d, snr, t.t1);
        }
    }
}

static void runOne(int seed, int mode, Stats* s) {
    rs = 0x9E3779B97F4A7C15ull ^ (uint64_t)seed * 0x100000001B3ull ^ (uint64_t)mode << 40;
    for (int k = 0; k < 5; k++) r32();
    layout(mode);
    air.clear();
    firstSent.clear();
    honest.clear();
    replayed.clear();
    forged.clear();
    for (int i = 0; i < MAXN; i++) { rec[i] = CpRec(); st[i] = Stock(); busyUntil[i] = 0; }
    for (int i = 0; i < N; i++) {
        num[i] = 0x1000000u * (uint32_t)(i + 1) + (uint32_t)ri(1, 0xfffff) * 0x10u + (uint32_t)i;
        num[i] = (num[i] & ~0xffu) | (uint32_t)(0x10 + i * 7);     // distinct last bytes
        mtmInit(&mesh[i], num[i], "node", "ND", 0, r32() | 1u);
        mesh[i].nodeinfoDueMs = (uint32_t)ri(5000, 60000);
        if (kind[i] == CP) mtmSetRelay(&mesh[i], mode != 5);
        if (kind[i] != HX) honest.insert(num[i]);
    }
    if (mode == 6) {                                     // (1.45) every node signs; each knows the others' keys
        for (int i = 0; i < N; i++) {
            if (kind[i] == HX) continue;
            uint8_t priv[32];
            for (auto& b : priv) b = (uint8_t)r32();
            mtmSetKeys(&mesh[i], priv, r32());
            mtmSetSigning(&mesh[i], true);
        }
        for (int i = 0; i < N; i++)
            for (int j = 0; j < N; j++) {
                if (i == j || kind[i] == HX || kind[j] == HX) continue;
                MtNodeRec r;
                memset(&r, 0, sizeof(r));
                r.num = num[j];
                r.hasUser = true;
                r.hops = -1;
                snprintf(r.longName, sizeof(r.longName), "node");
                mtmRestoreNode(&mesh[i], &r);
                mtmNodeKey(&mesh[i], num[j], mesh[j].me.publicKey, 0, 0, false);
            }
    }
    const uint32_t END = (mode == 4 ? 75u : mode == 6 ? 40u : 25u) * 60u * 1000u, QUIET = END - 5u * 60u * 1000u;
    std::vector<uint32_t> nextOwn(N);
    for (int i = 0; i < N; i++) nextOwn[i] = (uint32_t)ri(20000, 90000);
    std::vector<std::vector<uint8_t>> captured;
    std::map<std::pair<uint32_t, uint32_t>, int> cliqueRelays;
    std::set<std::pair<uint32_t, uint32_t>> chainB, got;
    chainGot = (mode == 1 || mode == 5) ? &got : nullptr;
    uint32_t hxNext = 120000;
    for (uint32_t now = 0; now < END; now += STEP) {
        // frames ending now
        for (size_t k = 0; k < air.size(); k++)
            if (air[k].t1 > now - STEP && air[k].t1 <= now) deliver(air[k]);
        air.erase(std::remove_if(air.begin(), air.end(), [&](const Tx& t) { return t.t1 + 5000 < now; }), air.end());
        (void)seed;
        for (int i = 0; i < N; i++) {
            if (kind[i] != HX) mtmTick(&mesh[i], now);
            if (busyUntil[i] > now || hearsSomething(i, now)) continue;
            // own traffic now and then (not in the last minutes)
            if (kind[i] != HX && now >= nextOwn[i] && now < QUIET) {
                nextOwn[i] = now + (uint32_t)ri(60000, 240000);
                int to = ri(0, N - 1);
                if (kind[to] == HX || to == i || ri(0, 2) == 0) mtmSendText(&mesh[i], "stress", MT_BROADCAST, now, UNIX, 0);
                else mtmSendText(&mesh[i], "direct", num[to], now, UNIX, 0);
            }
            std::vector<uint8_t> out;
            if (kind[i] == HX) {
                if (now < hxNext || now >= QUIET) continue;
                hxNext = now + (uint32_t)ri(800, 2500);
                MtAir fa;
                MtData fd;
                MtKey fk;
                mtDefaultKey(&fk);
                const std::vector<uint8_t>& pick = captured.empty() ? out : captured[(size_t)ri(0, (int)captured.size() - 1)];
                if (mode == 6 && ri(0, 1) == 0 && !pick.empty() && mtAirDecode(pick.data(), (int)pick.size(), &fa) &&
                    mtOpen(&fk, fa.chHash, &fa, &fd) && fd.sigLen == MT_SIG_SIZE && fd.len > 0) {
                    // (1.45) a forged copy: the text changed, the signature kept, sealed again (a readable frame)
                    fd.payload[ri(0, fd.len - 1)] ^= (uint8_t)(1u << ri(0, 7));
                    uint8_t f2[MT_FRAME_MAX];
                    if (mtSeal(&fk, &fa, &fd)) {
                        const int n2 = mtAirEncode(&fa, f2, sizeof f2);
                        if (n2 > 0) out.assign(f2, f2 + n2);
                    }
                    if (!out.empty()) { forged.insert(norm(out)); s->forgedSent++; }
                } else if (!captured.empty() && ri(0, 1) == 0) {  // a replay, "from its sender" with all 7 hops
                    out = captured[(size_t)ri(0, (int)captured.size() - 1)];
                    out[12] = (uint8_t)(7u << 5 | (out[12] & 0x18u) | 7u);
                    out[14] = 0;
                    replayed.insert(std::make_pair(rd32(&out[4]), rd32(&out[8])));
                } else {                                         // a made-up sender, private-message shaped, to a known node
                    out.resize((size_t)ri(40, 200));
                    for (auto& b : out) b = (uint8_t)r32();
                    int to = ri(0, N - 2);
                    wr32(&out[0], num[to]);
                    wr32(&out[4], 0x70000000u | (r32() & 0xffffffu));
                    wr32(&out[8], r32() | 1u);
                    out[12] = (uint8_t)(7u << 5 | 7u);
                    out[13] = 0;
                    out[14] = 0;
                    out[15] = (uint8_t)r32();
                }
                s->hostile++;
            } else {
                uint8_t f[MT_FRAME_MAX];
                int n = 0;
                if (kind[i] != CP) {                             // stock: a relay due first, else its own packet
                    for (auto& e : st[i].q)
                        if (e.used && e.due <= now) { out = e.d; e.used = false; break; }
                    if (out.empty()) {
                        n = mtmNextTx(&mesh[i], now, UNIX, f, sizeof f);
                        if (n > 0) out.assign(f, f + n);
                    }
                } else {
                    n = mtmNextTx(&mesh[i], now, UNIX, f, sizeof f);
                    if (n > 0) out.assign(f, f + n);
                }
            }
            if (out.empty()) continue;
            Tx t;
            t.who = i;
            t.t0 = now;
            t.t1 = now + airMs((int)out.size());
            t.d = out;
            busyUntil[i] = t.t1;
            air.push_back(t);
            s->frames++;
            const uint32_t from = rd32(&out[4]), id = rd32(&out[8]);
            const auto key = std::make_pair(from, id);
            if (from == num[i] && kind[i] != HX && !firstSent.count(key)) firstSent[key] = now;
            if (kind[i] == CP && from == num[i] && rd32(&out[0]) != MT_BROADCAST && (out[12] & 8)) {   // R10: own direct, ack wanted
                char w[160];
                uint32_t text = id;                          // (1.47.1) a later try has a packet id of its own: counted by the text
                for (const auto& x : mesh[i].tx) if (x.used && x.airId == id && id) text = x.id;
                if (text != id) s->newIds++;
                if (rec[i].acked.count(text)) {
                    snprintf(w, sizeof w, "R10 node %d tried its own %08x again after taking its acknowledgement", i, id);
                    fail(w, seed);
                }
                auto& v = rec[i].tries[text];
                bool ack = false;                            // (1.46) the acknowledgement of a text: stock's own timing
                for (const auto& x : mesh[i].tx) ack |= x.used && x.id == text && x.d.portnum == MT_PORT_ROUTING;
                if (ack) rec[i].ackIds.insert(text);
                ack = rec[i].ackIds.count(text) > 0;
                const int late = (int)v.size() - MT_TRIES;   // (1.46.1) which late try this is
                const uint32_t least = ack ? MT_REACK_GAP_MS : late >= 0 && late < MT_LATE_TRIES ? MT_LATE_MS[late] : MT_PROCESSING_MS + MT_TRY_EXTRA_MS;
                if (!v.empty() && now - v.back() < least) {
                    snprintf(w, sizeof w, "R10 node %d tried %08x again %u ms after the last try", i, id, (unsigned)(now - v.back()));
                    fail(w, seed);
                }
                v.push_back(now);
                // (an ack: stock's 3, and once more for each copy of the text that still comes)
                if ((int)v.size() > (ack ? MT_TRIES_BROADCAST + MT_TRIES_ALL - 1 : MT_TRIES_ALL)) {
                    snprintf(w, sizeof w, "R10 node %d tried %08x %d times", i, id, (int)v.size());
                    fail(w, seed);
                }
            }
            if (from == num[i] && kind[i] != HX && captured.size() < 64) captured.push_back(out);
            if (kind[i] == CP) {
                if (from != num[i]) s->relays++;
                cpSent(i, out, now, seed, mode);
                if (mode == 0 && from != num[i] && rd32(&out[0]) == MT_BROADCAST && honest.count(from)) cliqueRelays[key]++;
            }
            if ((mode == 1 || mode == 5) && i == 0 && from == num[0] && rd32(&out[0]) == MT_BROADCAST) chainB.insert(key);
        }
    }
    if (mode == 6)
        for (int i = 0; i < N; i++)
            if (kind[i] == CP) { s->sigBad += mesh[i].sigBad; s->sigOk += mesh[i].sigVerified; }
    for (int i = 0; i < N; i++)
        if (kind[i] == CP) { s->relayedDone += mesh[i].relayedDone; s->lateAcks += mesh[i].lateAcks; }
    if (mode == 0) {                                     // R7: relays per broadcast of the stock nodes, over all of them
        int b = 0;
        for (auto& e : firstSent)
            if (e.first.first == num[0] || e.first.first == num[1] || e.first.first == num[2]) b++;
        int r = 0;
        for (auto& e : cliqueRelays) r += e.second;
        if (b > 0) { s->clique += (double)r / b; s->cliqueN++; }
    }
    if (mode == 1 || mode == 5) {
        s->chainSent += (int)chainB.size();
        for (auto& k : chainB) s->chainGot += got.count(k) ? 1 : 0;
    }
}

int main(int argc, char** argv) {
    const int runs = argc > 1 ? atoi(argv[1]) : 12;
    const int first = argc > 2 ? atoi(argv[2]) : 1;
    Stats s;
    static const char* names[] = {"clique", "chain", "ring", "random", "random + hostile", "chain, role off", "hostile, signed"};
    for (int mode = 0; mode < 7; mode++) {
        const int f0 = fails;
        Stats m;
        const uint64_t r0 = s.relays;
        maxRelayAir = 0;
        for (int r = 0; r < runs; r++) runOne(first + r, mode, &m);
        printf("%-18s %d runs: %llu frames, %llu Cardputer relays%s%s\n", names[mode], runs, (unsigned long long)m.frames,
               (unsigned long long)m.relays, m.hostile ? ", hostile frames " : "", m.hostile ? std::to_string(m.hostile).c_str() : "");
        if (mode == 0 && m.cliqueN) {
            const double avg = m.clique / m.cliqueN;
            printf("    Cardputer relays per stock broadcast: %.2f (5 Cardputers)\n", avg);
            if (avg > 2.0) fail("R7 the clique: more than 2 Cardputer relays per broadcast on average", first);
        }
        if (mode == 1) {
            const double pct = m.chainSent ? 100.0 * m.chainGot / m.chainSent : 0;
            printf("    broadcasts through the chain: %d of %d (%.0f %%)\n", m.chainGot, m.chainSent, pct);
            if (m.chainSent == 0 || pct < 50.0) fail("R8 the chain: fewer than half of the broadcasts through", first);
        }
        if (mode == 5) {
            printf("    broadcasts through the chain: %d of %d\n", m.chainGot, m.chainSent);
            if (m.chainGot != 0 || m.chainSent == 0) fail("R8 the chain with the role off: a broadcast got through", first);
        }
        if (mode == 6) {
            printf("    forged copies sent %llu; at the Cardputers: %llu refused for their signature, %llu signatures checked good\n",
                   (unsigned long long)m.forgedSent, (unsigned long long)m.sigBad, (unsigned long long)m.sigOk);
            if (m.forgedSent == 0 || m.sigBad == 0 || m.sigOk == 0) fail("R9 signing: no forged copy judged, or no signature checked", first);
        }
        (void)r0;
        printf("    Cardputers' direct messages heard passed on: %llu; late acknowledgements taken: %llu\n",
               (unsigned long long)m.relayedDone, (unsigned long long)m.lateAcks);
        s.relayedDone += m.relayedDone;
        s.newIds += m.newIds;
        printf("    most relay airtime of one Cardputer in 59 minutes: %.1f s (budget %.0f s)\n", maxRelayAir / 1000.0,
               mtmRelayBudgetMs() / 1000.0);
        s.relays += m.relays;
        if (fails > f0) printf("    %d failure(s)\n", fails - f0);
    }
    if (s.relayedDone == 0) fail("R10 no direct message of a Cardputer was heard passed on in any layout (the path is not exercised)", first);
    printf("tries under a new packet id: %llu\n", (unsigned long long)s.newIds);
    if (s.newIds == 0) fail("R10 no try went under a new packet id (1.47.1: the path is not exercised)", first);
    printf("%s\n", fails ? "RELAY STRESS: FAILURES" : "RELAY STRESS: all checks passed");
    return fails ? 1 : 0;
}
