// Direct messages through relays (1.45.3): two Cardputers (the real lib/cpcore/mtmesh.cpp of a given version) writing
// to each other through three stock relays on a lossy, busy LongFast channel, as RedFish and HoChiMinh did on the night
// of 19 to 20 December 2026. Built three times by tools/mt_dm_model.sh, against the code of 1.45.1, 1.45.2 and the
// working tree; the same seeds give the same conversation (who writes when, text lengths) in each.
//   .pio/dmmodel/<version>/model [runs] [first seed]
//
// The model
// - Nodes: A (RedFish) and B (HoChiMinh), MtMesh each, keys known to each other (private messages); relays R1 (..78,
//   near A), R2 (..3c) and R3 (..e4) (near B). Each direction of each link has its own chance of carrying a frame
//   (LINK below), drawn per frame from a hash of (seed, sender, receiver, the sender's frame count), not from a shared
//   generator, so one version's extra frames do not shift every later draw. The relays' waits likewise: (seed, relay,
//   its count of frames passed on). The conversation and the radios' own seeds come from the seed before the hour.
// - The channel: airtime from each frame's length (LongFast); half duplex (a radio hears nothing while it sends); two
//   frames overlapping at a receiver are both lost (the "damaged frame" lines of the logs); nobody starts sending while
//   it hears a frame (listen before talk, as the device's channelBusy and Meshtastic's CAD).
// - Background: the other nodes of a busy mesh, frames at random (BG_EVERY_MS on average, 0.3 to 1.5 s long), each
//   heard at each node with its own chance: they collide with ours and hold the channel.
// - Relays as stock 2.7 nodes with rebroadcast ALL: a frame with hops left, heard from someone else, passed on once per
//   try (a copy of the same packet within RELAY_SAME_MS is not passed on again), after a wait drawn from the delays
//   measured in RedFish's and HoChiMinh's logs ("own id ... heard passed on", 86 values from 1.4 to 19.7 s, the
//   frame's own airtime taken off): busy relays on a busy channel are slow.
// - The conversation: a text every 5 s + an exponential 60 s on average, the writer changing with 55 % chance (the
//   night: 46 texts in 51 minutes), each 10 to 60 characters; an hour of it, then 12 minutes for late answers.
// - The device loop as src/meshapp.cpp: 2.5 s between two of this device's packets (from 1.45.2 acknowledgements may go
//   inside it), polled every 10 ms.
//
// Measured per text: did a copy reach the addressee (arrived); the state the sender's chat shows at the end
// (delivered / relayed / failed / sending); airtime of every frame A and B sent and of the relays' copies of them, per
// text arrived.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <algorithm>
#include <map>
#include <set>
#include <vector>

#include "mtmesh.h"
#include "mtradio.h"

#ifndef MODEL_V
#define MODEL_V 1453
#endif

static const uint32_t UNIX = 1797570000u, STEP = 10, CONVO_MS = 60u * 60u * 1000u, END_MS = CONVO_MS + 12u * 60u * 1000u;
static const int NN = 5, A = 0, B = 1;
static const uint32_t NUM[NN] = {0x3f6e45b0u, 0x01e28744u, 0x4a11d278u, 0x5b22e53cu, 0x6c33f7e4u};
// LINK[i][j]: chance that j hears a frame i sends (no collision, j not sending)
static double LINK[NN][NN];
static uint32_t BG_EVERY_MS = 2700;
static double BG_HEAR[NN] = {0.65, 0.65, 0.65, 0.65, 0.65};
static const uint32_t RELAY_SAME_MS = 8000;
static const uint16_t RELAY_DELAYS[] = {1416, 1587, 1597, 1741, 1791, 1805, 2149, 2252, 2256, 2314, 2427, 2476, 2918, 2978, 3014,
    3212, 3255, 3311, 3500, 3562, 3796, 3860, 4207, 4240, 4362, 4383, 4512, 4609, 4610, 4662, 4788, 4829, 4898, 4923, 4940,
    6015, 7123, 7848, 8945, 8978, 9122, 9915, 10699, 11463, 12392, 12734, 16978, 19715, 1411, 1687, 1766, 2179, 2268, 2430,
    2508, 2554, 2577, 2640, 2767, 2774, 2840, 2996, 3064, 3066, 3179, 3396, 3426, 3444, 3561, 3641, 3724, 4031, 4220, 4258,
    4259, 4654, 4783, 5800, 5904, 6272, 6360, 7537, 10539, 11797, 12759, 16210};
static const int N_DELAYS = (int)(sizeof(RELAY_DELAYS) / sizeof(RELAY_DELAYS[0]));

static uint64_t mix(uint64_t x) {
    x ^= x >> 30; x *= 0xbf58476d1ce4e5b9ull; x ^= x >> 27; x *= 0x94d049bb133111ebull; x ^= x >> 31;
    return x;
}
static double unit(uint64_t h) { return (double)(mix(h) >> 11) / 9007199254740992.0; }
static uint64_t rs;                                     // the conversation's generator (used before the hour starts)
static uint64_t runSeed;
static uint64_t relayJobs[5];                           // each relay's jobs so far: its waits are keyed on (seed, relay, count)
static uint32_t r32() { rs = mix(rs + 0x9E3779B97F4A7C15ull); return (uint32_t)rs; }
static double ru() { return (double)r32() / 4294967296.0; }

static uint32_t rd32(const uint8_t* p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static uint32_t airMs(int bytes) {
    float bw; int sf, cr;
    mtPresetParams(MT_PRESET_LONG_FAST, false, &bw, &sf, &cr);
    return mtFrameAirMs(bytes, sf, bw, cr);
}

struct Tx { int who; uint32_t t0, t1; std::vector<uint8_t> d; bool bg; uint64_t key; };
static std::vector<Tx> air;
static uint32_t busyUntil[NN];
static uint64_t frameNo[NN];
static MtMesh mesh[2];
static uint32_t lastOwnTx[2];

struct RelayJob { uint32_t due; std::vector<uint8_t> d; };
static std::vector<RelayJob> relayQ[NN];
static std::map<std::pair<uint32_t, uint32_t>, uint32_t> relayed[NN];

struct Text { int from; uint32_t id; uint32_t sentMs; bool arrived = false, arrivedRelayed = false, heardRelayed = false; int state = -1; };
static std::vector<Text> texts;
static std::map<std::pair<int, uint32_t>, int> textOf;   // (sender, id) -> index in texts

struct Run {
    int sent = 0, arrived = 0, arrivedDirect = 0, delivered = 0, failedArrived = 0, failedLost = 0, relayedArrived = 0,
        relayedLost = 0, stillGoing = 0, heardRelayed = 0;
    double airAll = 0, airCp = 0;
    uint64_t framesCp = 0;
};

static bool hearing(int j, uint32_t now) {
    for (const auto& t : air)
        if (t.t0 <= now && t.t1 > now && t.who != j && (t.bg ? unit(t.key ^ (uint64_t)j * 0x51) < BG_HEAR[j] : LINK[t.who][j] > 0.05)) return true;
    return false;
}

static void startTx(int who, const std::vector<uint8_t>& d, uint32_t now, Run* r, bool ownPacketOfAB) {
    Tx t;
    t.who = who;
    t.t0 = now;
    t.t1 = now + airMs((int)d.size());
    t.d = d;
    t.bg = false;
    t.key = mix(runSeed ^ 0x77 ^ ((uint64_t)who << 56) ^ frameNo[who]++);   // (seed, sender, its frame count) only
    busyUntil[who] = t.t1;
    air.push_back(t);
    if (ownPacketOfAB) r->airAll += t.t1 - t.t0;
    if (who <= B) { r->airCp += t.t1 - t.t0; r->framesCp++; lastOwnTx[who] = now; }
}

// Frames ending now: who hears them
static void deliver(const Tx& t, uint32_t now) {
    if (t.bg) return;
    for (int j = 0; j < NN; j++) {
        if (j == t.who) continue;
        if (unit(runSeed ^ t.key ^ ((uint64_t)j << 40)) >= LINK[t.who][j]) continue;
        bool lost = busyUntil[j] > t.t0;                     // it was sending (half duplex)
        for (const auto& o : air) {
            if (&o == &t || o.who == j || o.t1 <= t.t0 || o.t0 >= t.t1) continue;
            const bool heard = o.bg ? unit(o.key ^ (uint64_t)j * 0x51) < BG_HEAR[j] : unit(runSeed ^ o.key ^ ((uint64_t)j << 40)) < LINK[o.who][j];
            if (heard) { lost = true; break; }
        }
        if (lost) continue;
        const uint32_t to = rd32(&t.d[0]), from = rd32(&t.d[4]), id = rd32(&t.d[8]);
        const int hop = t.d[12] & 7, start = t.d[12] >> 5;
        if (j <= B) {
            const int sender = from == NUM[A] ? A : from == NUM[B] ? B : -1;
            auto it = sender >= 0 ? textOf.find(std::make_pair(sender, id)) : textOf.end();
            if (it != textOf.end()) {
                Text& x = texts[it->second];
                if (j != sender && to == NUM[j] && !x.arrived) { x.arrived = true; x.arrivedRelayed = t.who > B; }
                if (j == sender && t.who > B) x.heardRelayed = true;
            }
            mtmOnFrame(&mesh[j], t.d.data(), (int)t.d.size(), -100, 6.0f, now, UNIX);
        } else if (hop > 0 && from != NUM[j] && start >= hop) {   // a relay: passed on once per try
            auto k = std::make_pair(from, id);
            auto f = relayed[j].find(k);
            if (f != relayed[j].end() && now - f->second < RELAY_SAME_MS) continue;
            relayed[j][k] = now;
            uint32_t wait = RELAY_DELAYS[mix(runSeed ^ 0x5e1a ^ ((uint64_t)j << 48) ^ relayJobs[j]++) % N_DELAYS];
            const uint32_t own = airMs((int)t.d.size());
            wait = wait > own + 300 ? wait - own : 300;
            RelayJob q;
            q.due = now + wait;
            q.d = t.d;
            q.d[12] = (uint8_t)((q.d[12] & ~7u) | (uint8_t)(hop - 1));
            q.d[15] = (uint8_t)(NUM[j] & 0xff);
            relayQ[j].push_back(q);
        }
    }
}

static void trackStates() {
    for (int s = 0; s <= B; s++)
        for (int i = 0; i < mesh[s].nChat; i++) {
            const MtChat& c = mesh[s].chat[i];
            if (c.from != NUM[s]) continue;
            auto it = textOf.find(std::make_pair(s, c.id));
            if (it != textOf.end()) texts[it->second].state = c.state;
        }
}

static void setLinks() {
    for (auto& row : LINK) for (auto& v : row) v = 0;
    auto both = [](int a, int b, double p) { LINK[a][b] = LINK[b][a] = p; };
    double v[10] = {0.33, 0.55, 0.33, 0.55, 0.20, 0.55, 0.18, 0.40, 0.30, 0.60};   // calibrated (REPORT, 1.45.3)
    if (const char* e = getenv("LINKS"))                     // calibration: A-B, A-R1, R1-B, B-R2, R2-A, B-R3, R3-A, R1-R2, R1-R3, R2-R3
        for (int i = 0; i < 10 && e && *e; i++) { v[i] = atof(e); e = strchr(e, ','); if (e) e++; }
    both(A, B, v[0]);
    both(A, 2, v[1]); both(2, B, v[2]);
    both(B, 3, v[3]); both(3, A, v[4]);
    both(B, 4, v[5]); both(4, A, v[6]);
    both(2, 3, v[7]); both(2, 4, v[8]); both(3, 4, v[9]);
    if (const char* e = getenv("BG_HEAR")) { double h = atof(e); for (auto& x : BG_HEAR) x = h; }
}

static void runOne(int seed, Run* r) {
    runSeed = mix((uint64_t)seed * 0x100000001B3ull);
    rs = runSeed;
    air.clear();
    texts.clear();
    textOf.clear();
    for (int i = 0; i < NN; i++) { busyUntil[i] = 0; frameNo[i] = 0; relayJobs[i] = 0; relayQ[i].clear(); relayed[i].clear(); }
    // the conversation, fixed by the seed alone
    struct Plan { uint32_t t; int from; int len; };
    std::vector<Plan> plan;
    {
        uint32_t t = 20000;
        int who = (int)(r32() & 1);
        while (t < CONVO_MS) {
            plan.push_back({t, who, 10 + (int)(r32() % 51)});
            t += 5000 + (uint32_t)(-60000.0 * log(1.0 - ru()));
            if (ru() < 0.55) who = 1 - who;
        }
    }
    uint8_t priv[2][32];
    for (int s = 0; s <= B; s++) {
        mtmInit(&mesh[s], NUM[s], s == A ? "RedFish" : "HoChiMinh", s == A ? "RF" : "HC", 0, r32() | 1u);
        mesh[s].nodeinfoDueMs = END_MS * 2;                  // no name cards in the hour (the same in every version)
        for (auto& b : priv[s]) b = (uint8_t)r32();
        mtmSetKeys(&mesh[s], priv[s], r32());
        lastOwnTx[s] = 0;
    }
    for (int s = 0; s <= B; s++) {
        const int o = 1 - s;
        MtNodeRec n;
        memset(&n, 0, sizeof(n));
        n.num = NUM[o];
        n.hasUser = true;
        n.hops = -1;
        snprintf(n.longName, sizeof(n.longName), o == A ? "RedFish" : "HoChiMinh");
        mtmRestoreNode(&mesh[s], &n);
        mtmNodeKey(&mesh[s], NUM[o], mesh[o].me.publicKey, 0, 0, false);
    }
    uint64_t bgKey = mix(runSeed ^ 0xb6);
    uint32_t bgNext = (uint32_t)(-(double)BG_EVERY_MS * log(1.0 - unit(bgKey)));
    size_t nextPlan = 0;
    for (uint32_t now = 0; now < END_MS; now += STEP) {
        for (size_t k = 0; k < air.size(); k++)
            if (air[k].t1 > now - STEP && air[k].t1 <= now) deliver(air[k], now);
        air.erase(std::remove_if(air.begin(), air.end(), [&](const Tx& t) { return t.t1 + 2000 < now; }), air.end());
        while (now >= bgNext) {                              // the rest of the mesh
            Tx t;
            t.who = -1;
            t.t0 = bgNext;
            t.t1 = bgNext + 300 + (uint32_t)(unit(bgKey ^ 0x1) * 1200);
            t.bg = true;
            t.key = bgKey;
            air.push_back(t);
            bgKey = mix(bgKey + 1);
            bgNext += 50 + (uint32_t)(-(double)BG_EVERY_MS * log(1.0 - unit(bgKey)));
        }
        while (nextPlan < plan.size() && plan[nextPlan].t <= now) {
            const Plan& p = plan[nextPlan++];
            char txt[64];
            memset(txt, 'a' + (int)(nextPlan % 26), (size_t)p.len);
            txt[p.len] = 0;
            if (mtmSendText(&mesh[p.from], txt, NUM[1 - p.from], now, UNIX, 0)) {
                const MtChat& c = mesh[p.from].chat[mesh[p.from].nChat - 1];
                Text x;
                x.from = p.from;
                x.id = c.id;
                x.sentMs = now;
                textOf[std::make_pair(p.from, c.id)] = (int)texts.size();
                texts.push_back(x);
            }
        }
        for (int i = 0; i < NN; i++) {
            if (i <= B) mtmTick(&mesh[i], now);
            if (busyUntil[i] > now || hearing(i, now)) continue;
            if (i <= B) {
                const bool gap = lastOwnTx[i] && now - lastOwnTx[i] < MT_GAP_MS;
#if MODEL_V >= 1452
                if (gap && !mtmAckDue(&mesh[i], now)) continue;
#else
                if (gap) continue;
#endif
                uint8_t f[MT_FRAME_MAX];
                const int n = mtmNextTx(&mesh[i], now, UNIX, f, sizeof f);
#ifdef MT_DM_AGAIN_FROM                                      // (1.47.1) a later try has a packet id of its own: the same text
                if (n > 0)
                    for (const auto& x : mesh[i].tx) {
                        auto it = x.used && x.airId && x.airId == rd32(f + 8) ? textOf.find(std::make_pair(i, x.id)) : textOf.end();
                        if (it != textOf.end()) { const auto which = it->second; textOf[std::make_pair(i, x.airId)] = which; }
                    }
#endif
                if (n > 0) startTx(i, std::vector<uint8_t>(f, f + n), now, r, true);
            } else {
                for (size_t q = 0; q < relayQ[i].size(); q++)
                    if (relayQ[i][q].due <= now) {
                        const uint32_t from = rd32(&relayQ[i][q].d[4]);
                        startTx(i, relayQ[i][q].d, now, r, from == NUM[A] || from == NUM[B]);
                        relayQ[i].erase(relayQ[i].begin() + (long)q);
                        break;
                    }
            }
        }
        if (now % 500 == 0) trackStates();
    }
    trackStates();
    for (const auto& x : texts) {
        r->sent++;
        r->arrived += x.arrived;
        r->arrivedDirect += x.arrived && !x.arrivedRelayed;
        r->heardRelayed += x.heardRelayed;
        if (x.state == MTC_DELIVERED) r->delivered++;
        else if (x.state == MTC_FAILED) (x.arrived ? r->failedArrived : r->failedLost)++;
        else if (x.state == MTC_HEARD) (x.arrived ? r->relayedArrived : r->relayedLost)++;
        else r->stillGoing++;
    }
}

int main(int argc, char** argv) {
    const int runs = argc > 1 ? atoi(argv[1]) : 50;
    const int first = argc > 2 ? atoi(argv[2]) : 1;
    if (getenv("BG_EVERY_MS")) BG_EVERY_MS = (uint32_t)atoi(getenv("BG_EVERY_MS"));
    setLinks();
    Run r;
    for (int s = first; s < first + runs; s++) runOne(s, &r);
    const double n = r.sent ? r.sent : 1;
    printf("version %d, %d runs (seeds %d-%d)\n", MODEL_V, runs, first, first + runs - 1);
    printf("texts sent                         %6d\n", r.sent);
    printf("arrived                            %6d  %5.1f %%  (direct first: %.1f %% of those)\n", r.arrived, 100 * r.arrived / n,
           r.arrived ? 100.0 * r.arrivedDirect / r.arrived : 0);
    printf("sender heard it passed on          %6d  %5.1f %%\n", r.heardRelayed, 100 * r.heardRelayed / n);
    printf("shown delivered                    %6d  %5.1f %%\n", r.delivered, 100 * r.delivered / n);
    printf("shown failed, had arrived          %6d  %5.1f %%\n", r.failedArrived, 100 * r.failedArrived / n);
    printf("shown failed, never arrived        %6d  %5.1f %%\n", r.failedLost, 100 * r.failedLost / n);
    printf("shown relayed, had arrived         %6d  %5.1f %%\n", r.relayedArrived, 100 * r.relayedArrived / n);
    printf("shown relayed, never arrived       %6d  %5.1f %%\n", r.relayedLost, 100 * r.relayedLost / n);
    printf("other (still sending at the end)   %6d\n", r.stillGoing);
    printf("airtime per text arrived, all      %8.0f ms\n", r.arrived ? r.airAll / r.arrived : 0);
    printf("airtime per text arrived, Cardputers %6.0f ms  (%llu frames)\n", r.arrived ? r.airCp / r.arrived : 0, (unsigned long long)r.framesCp);
    printf("CSV,%d,%d,%d,%d,%d,%d,%d,%d,%d,%.0f,%.0f\n", MODEL_V, r.sent, r.arrived, r.delivered, r.failedArrived, r.failedLost,
           r.relayedArrived, r.relayedLost, r.heardRelayed, r.arrived ? r.airAll / r.arrived : 0, r.arrived ? r.airCp / r.arrived : 0);
    return 0;
}
