#include "scratch.h"
#include "mtmqtt.h"
#include "mtmesh.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "ed25519.h"
#include "pb.h"
#include "sha256.h"
#include "x25519.h"

static void copyName(char* dst, int cap, const char* src) {
    int i = 0;
    for (; src && src[i] && i < cap - 1; i++) dst[i] = src[i];
    dst[i] = 0;
}

void mtmInit(MtMesh* m, uint32_t myNum, const char* longName, const char* shortName, uint32_t nowMs, uint32_t idSeed) {
    memset(m, 0, sizeof(*m));
    m->app.rxBoost = m->app.smart = true;                    // (1.46) as mtsAppDefaults
    m->app.smartM = MT_SMART_M;
    m->app.smartS = MT_SMART_S;
    m->myNum = myNum;
    mtUserId(myNum, m->me.id);
    copyName(m->me.longName, sizeof(m->me.longName), longName);
    if (shortName && shortName[0]) copyName(m->me.shortName, sizeof(m->me.shortName), shortName);
    else mtShortName(myNum, m->me.shortName);
    m->me.hwModel = MT_HW_CARDPUTER_ADV;                     // (1.41) Meshtastic's own number for this device (was PRIVATE_HW)
    m->me.role = MT_ROLE_CLIENT_MUTE;
    m->me.again = true;                                      // (1.47.1)
    MtChannels c;
    mtChDefaults(&c);
    mtmSetChannels(m, &c, "LongFast");
    m->region = 1;                                           // (1.42) US, LongFast, the slot from the name (the caller sets them)
    m->teleEveryMs = MT_TELE_EVERY_S * 1000u;
    m->nextId = idSeed ? idSeed : 0x5eed1234u;
    m->rnd = (idSeed ? idSeed : 1u) ^ 0x9e3779b9u;           // (1.39) acknowledgement timing; mtmSetKeys reseeds it
    m->nodeinfoDueMs = nowMs + MT_NODEINFO_FIRST_MS;
    m->neighDueMs = nowMs + 600000;                          // (1.46) once somebody was heard
    m->lastNodeinfoReplyMs = nowMs - MT_NODEINFO_REPLY_GAP_MS;
    m->hops = MT_HOPS;                                       // (1.41) the app may change these
    m->nodeinfoEveryMs = MT_NODEINFO_EVERY_MS;
    m->posEveryMs = MT_POS_EVERY_MS;
}

uint32_t mtmRandom(MtMesh* m);

bool mtChannelNameOk(const char* name) {
    const int n = name ? (int)strlen(name) : 0;
    if (n < 1 || n > 11) return false;
    for (int i = 0; i < n; i++) if (name[i] <= ' ' || name[i] > '~') return false;
    return strcmp(name, "LongFast") != 0;
}

static void channelGone(MtMesh* m, int ch);
void mtmSetChannels(MtMesh* m, const MtChannels* c, const char* presetName) {
    MtKey oldKey[MT_CHANNELS];
    uint8_t oldHash[MT_CHANNELS];
    bool oldOn[MT_CHANNELS];
    memcpy(oldKey, m->chKey, sizeof(oldKey));
    memcpy(oldHash, m->chHash, sizeof(oldHash));
    memcpy(oldOn, m->chOn, sizeof(oldOn));
    m->chans = *c;
    copyName(m->presetName, sizeof(m->presetName), presetName && presetName[0] ? presetName : "LongFast");
    for (int i = 0; i < MT_CHANNELS; i++) {
        m->chOn[i] = mtChKey(&m->chans, i, m->presetName, &m->chKey[i], &m->chHash[i]);
        if (!m->chOn[i]) { memset(&m->chKey[i], 0, sizeof(m->chKey[i])); m->chHash[i] = 0; }
    }
    // (1.42.1) a channel that was on, replaced or switched off: the nodes last heard on it go back to the primary, so a direct
    // message to one of them is never sealed with a key it does not have (texts keep their page)
    for (int i = 1; i < MT_CHANNELS; i++) {
        const bool same = oldOn[i] == m->chOn[i] && oldHash[i] == m->chHash[i] && oldKey[i].len == m->chKey[i].len &&
                          !memcmp(oldKey[i].k, m->chKey[i].k, sizeof(oldKey[i].k));
        // (1.46) what still waits for a channel that is gone or has another key now ends here: sent on, it would leave under
        // a key others hold (the public one, if the channel was switched off)
        if (oldOn[i] && (!m->chOn[i] || oldKey[i].len != m->chKey[i].len || memcmp(oldKey[i].k, m->chKey[i].k, sizeof(oldKey[i].k))))
            channelGone(m, i);
        if (oldOn[i] && !same)                               // (switched on where it was off: as 1.41, nothing changes)
            for (int n = 0; n < m->nNodes; n++) if (m->nodes[n].ch == i) m->nodes[n].ch = 0;
    }
    memset(oldKey, 0, sizeof(oldKey));
    if (!m->chOn[0]) {                                       // never without a primary: Meshtastic's default
        MtChannels d;
        mtChDefaults(&d);
        m->chans.ch[0] = d.ch[0];
        m->chOn[0] = mtChKey(&m->chans, 0, m->presetName, &m->chKey[0], &m->chHash[0]);
    }
}

bool mtmChannelOn(const MtMesh* m, int ch) { return ch >= 0 && ch < MT_CHANNELS && m->chOn[ch]; }

bool mtmSetChannel2(MtMesh* m, const char* name) {
    MtChannels c = m->chans;
    if (!name || !name[0]) memset(&c.ch[1], 0, sizeof(c.ch[1]));
    else {
        if (!mtChannelNameOk(name)) return false;
        memset(&c.ch[1], 0, sizeof(c.ch[1]));
        c.ch[1].role = MT_CH_SECONDARY;
        copyName(c.ch[1].name, sizeof(c.ch[1].name), name);
        c.ch[1].psk[0] = 1;
        c.ch[1].pskLen = 1;
    }
    mtmSetChannels(m, &c, m->presetName);
    return true;
}

// ------------------------------------------------------------------ (1.39) private messages
static uint32_t rand32(MtMesh* m) {                          // xorshift32 from the app's random seed: the extra nonce
    uint32_t x = m->rnd ? m->rnd : 0x9e3779b9u;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    m->rnd = x;
    return x;
}

uint32_t mtmRandom(MtMesh* m) { return rand32(m); }

void mtmSetKeys(MtMesh* m, const uint8_t priv[32], uint32_t seed) {
    memcpy(m->priv, priv, 32);                               // (1.40) kept as given (a key from the app comes back to it
    x25519Base(m->me.publicKey, m->priv);                    //   unchanged); x25519 clamps it where it is used
    m->me.publicKeyLen = 32;
    m->pkiOn = true;
    m->rnd = seed ? seed : 0x2545f491u;
    for (int i = 0; i < MT_SHARED_CACHE; i++) m->shared[i].used = false;
    m->edReady = m->signOn && xeddsaKeyPair(m->priv, m->edA, m->edPub);   // (1.45) a new key: a new signing pair
}

// (1.45) what a signature covers, for signing and for checking (never both at once)
static uint8_t sigBytes[MT_SIGNED_HEADER + MT_DATA_PAYLOAD_MAX];

bool mtmSetSigning(MtMesh* m, bool on) {
    const bool got = !on || ed25519Ready();                  // on: the working block first (kept until off)
    if (!got) on = false;                                    // no memory for it: off, all of it
    m->signOn = on;
    m->edReady = on && m->pkiOn && xeddsaKeyPair(m->priv, m->edA, m->edPub);
    if (!on) {
        memset(m->edA, 0, sizeof(m->edA));
        ed25519Release();                                    // the working block back to the heap
    }
    m->sigTokens = MT_SIG_BURST;
    m->sigGoodAt = 0;
    memset(m->sigGood, 0, sizeof(m->sigGood));
    for (int i = 0; i < m->nNodes; i++) m->nodes[i].signer = false;   // learnt again once on
    return got;
}

static bool keyOk(const MtMesh* m, const uint8_t key[32]) {
    if (x25519IsZero(key)) return false;
    return !m->pkiOn || memcmp(key, m->me.publicKey, 32) != 0;   // a node claiming this device's own key: not taken
}

bool mtmNodeKey(MtMesh* m, uint32_t num, const uint8_t key[32], uint8_t ch, uint32_t nowMs, bool heard);
static void keyArrived(MtMesh* m, uint32_t num, uint32_t nowMs);   // (1.45.2) texts held for this key go private now

// The key this device shares with node `r`, from the cache or worked out (one X25519).
static bool sharedFor(MtMesh* m, const MtNodeRec* r, uint8_t key[32], uint32_t nowMs) {
    if (!m->pkiOn || !r->hasKey) return false;
    int slot = 0;
    for (int i = 0; i < MT_SHARED_CACHE; i++) {
        if (m->shared[i].used && m->shared[i].num == r->num) {
            memcpy(key, m->shared[i].key, 32);
            m->shared[i].usedMs = nowMs;
            return true;
        }
        if (!m->shared[i].used) slot = i;
        else if (m->shared[slot].used && (int32_t)(m->shared[i].usedMs - m->shared[slot].usedMs) < 0) slot = i;
    }
    if (m->heavy) m->heavy(true);
    const bool worked = mtPkiShared(m->priv, r->key, key);
    if (m->heavy) m->heavy(false);
    if (!worked) return false;
    m->sharedWorked++;
    m->shared[slot].used = true;
    m->shared[slot].num = r->num;
    m->shared[slot].usedMs = nowMs;
    memcpy(m->shared[slot].key, key, 32);
    return true;
}

// Ports Meshtastic never sends privately (its own rule): name cards, acknowledgements, positions, route traces.
static bool pkiPort(uint32_t port) {
    return port != MT_PORT_NODEINFO && port != MT_PORT_ROUTING && port != MT_PORT_POSITION && port != 70;
}

void mtmForgetKeys(MtMesh* m) {
    int keep = 0;
    for (int i = 0; i < m->nNodes; i++) {
        MtNodeRec* r = &m->nodes[i];
        r->hasKey = false;
        r->signer = false;                                   // (1.45) no key: nothing to hold its name against
        memset(r->key, 0, sizeof(r->key));
        if (r->heard || r->restored) m->nodes[keep++] = *r;  // a node known only by its saved key goes altogether
    }
    m->nNodes = keep;
    for (int i = 0; i < MT_SHARED_CACHE; i++) m->shared[i].used = false;
    m->keysLearned++;                                        // (the app saves the now empty list)
}

bool mtmPkiFor(const MtMesh* m, uint32_t to) {
    if (!m->pkiOn || to == MT_BROADCAST || to == m->myNum || to == 0) return false;
    const MtNodeRec* r = mtmNode(m, to);
    return r && r->hasKey;
}

// The channel a direct message to `to` goes on when it is not private: the one the node was last heard on.
static uint8_t dmChannel(const MtMesh* m, uint32_t to, uint8_t asked) {
    if (to == MT_BROADCAST) return asked;
    const MtNodeRec* r = mtmNode(m, to);
    if (!r || !(r->heard || r->restored)) return asked;   // (1.41) or as it was before a restart
    return mtmChannelOn(m, r->ch) ? r->ch : 0;
}

static uint32_t newId(MtMesh* m) {
    m->nextId = m->nextId * 1664525u + 1013904223u;          // spread out, never 0
    if (m->nextId == 0) m->nextId = 1;
    return m->nextId;
}

static bool seenHas(const MtMesh* m, uint32_t from, uint32_t id) {   // (1.46) looked at, not filed
    for (const auto& s : m->seen) if (s.id == id && s.from == from && (id || from)) return true;
    return false;
}
static bool seenBefore(MtMesh* m, uint32_t from, uint32_t id) {
    for (int i = 0; i < MT_SEEN; i++)
        if (m->seen[i].id == id && m->seen[i].from == from && (id || from)) return true;
    m->seen[m->seenAt].from = from;
    m->seen[m->seenAt].id = id;
    m->seenAt = (m->seenAt + 1) % MT_SEEN;
    return false;
}

static MtNodeRec* nodeFind(MtMesh* m, uint32_t num) {
    for (int i = 0; i < m->nNodes; i++)
        if (m->nodes[i].num == num) return &m->nodes[i];
    return nullptr;
}

const MtNodeRec* mtmNode(const MtMesh* m, uint32_t num) { return nodeFind(const_cast<MtMesh*>(m), num); }

// (1.45.3) Direct messages with this node: among the last nodes written to or heard from directly, in the
// conversation kept here (also from the card), or one waiting to go to it
static void dmPeerAdd(MtMesh* m, uint32_t num) {
    const int n = (int)(sizeof(m->dmPeer) / sizeof(m->dmPeer[0]));
    for (int i = 0; i < n; i++)
        if (m->dmPeer[i] == num) return;
    m->dmPeer[m->dmPeerAt] = num;
    m->dmPeerAt = (uint8_t)((m->dmPeerAt + 1) % n);
}
static bool talksWith(const MtMesh* m, uint32_t num) {
    for (uint32_t p : m->dmPeer)
        if (p == num && num) return true;
    for (int i = 0; i < m->nChat; i++) {
        const MtChat* c = &m->chat[i];
        if (c->to != MT_BROADCAST && (c->from == num || c->to == num)) return true;
    }
    for (int i = 0; i < MT_TXQ; i++)
        if (m->tx[i].used && m->tx[i].to == num && m->tx[i].d.portnum == MT_PORT_TEXT) return true;
    return false;
}

static MtNodeRec* nodeTouch(MtMesh* m, uint32_t num, uint32_t nowMs) {
    MtNodeRec* r = nodeFind(m, num);
    if (r) return r;
    if (m->nNodes < MT_NODES) r = &m->nodes[m->nNodes++];
    else {                                                   // full: the one heard longest ago makes room
        // (1.39) a saved key not heard yet goes before any heard node; (1.41) then a node from the card (oldest first);
        // (1.45.3) a node this device exchanges direct messages with (in the conversation, or a message to it waiting)
        // goes last, the same rules among those (HoChiMinh lost RedFish minutes after dozens of texts, 19 December)
        auto rank = [m](const MtNodeRec* x) { return (x->heard ? 2 : x->restored ? 1 : 0) + (talksWith(m, x->num) ? 3 : 0) + (x->flags ? 6 : 0); };   // (1.46: marked ones last of all)
        r = &m->nodes[0];
        for (int i = 1; i < m->nNodes; i++) {
            const MtNodeRec* c = &m->nodes[i];
            const int rc = rank(c), rr = rank(r);
            if (rc < rr || (rc == rr && (rc == 1 ? c->heardUnix < r->heardUnix : (uint32_t)(nowMs - c->heardMs) > (uint32_t)(nowMs - r->heardMs))))
                r = &m->nodes[i];
        }
        for (int i = 0; i < MT_SHARED_CACHE; i++)            // its shared key goes with it
            if (m->shared[i].used && m->shared[i].num == r->num) m->shared[i].used = false;
    }
    memset(r, 0, sizeof(*r));
    r->num = num;
    r->hops = -1;
    r->heardMs = nowMs;
    return r;
}

bool mtmNodeKey(MtMesh* m, uint32_t num, const uint8_t key[32], uint8_t ch, uint32_t nowMs, bool heard) {
    if (num == m->myNum || num == MT_BROADCAST || num == 0 || !keyOk(m, key)) return false;
    MtNodeRec* r = nodeFind(m, num);
    if (r && r->hasKey) return memcmp(r->key, key, 32) == 0;   // the first key heard is kept (as Meshtastic does)
    if (!r) {
        r = nodeTouch(m, num, nowMs);
        r->heard = heard;
        r->ch = ch;
        if (!heard) r->heardMs = 0;
    }
    memcpy(r->key, key, 32);
    r->hasKey = true;
    m->keysLearned++;
    keyArrived(m, num, nowMs);
    return true;
}

void mtmNodeName(const MtMesh* m, uint32_t num, char* out, int cap) {
    if (cap <= 0) return;
    if (num == MT_BROADCAST) { snprintf(out, (size_t)cap, "everyone"); return; }
    if (num == m->myNum) { snprintf(out, (size_t)cap, "%s", m->me.longName[0] ? m->me.longName : m->me.shortName); return; }
    const MtNodeRec* r = mtmNode(m, num);
    if (r && r->hasUser && r->longName[0]) snprintf(out, (size_t)cap, "%s", r->longName);
    else if (r && r->hasUser && r->shortName[0]) snprintf(out, (size_t)cap, "%s", r->shortName);
    else snprintf(out, (size_t)cap, "!%08lx", (unsigned long)num);
}

// (1.41) a before b in the list: heard since switching on (newest first), then nodes from the card (newest by the clock)
// (1.41.1) the ages counted from the last mtmTick, unsigned: a node heard over 24.8 days ago no longer sorts as newest
static bool listedBefore(const MtNodeRec* a, const MtNodeRec* b, uint32_t nowMs) {
    if (a->heard != b->heard) return a->heard;
    if (a->heard) return (uint32_t)(nowMs - a->heardMs) < (uint32_t)(nowMs - b->heardMs);
    return a->heardUnix > b->heardUnix;
}

int mtmNodesByHeard(const MtMesh* m, int* idx, int cap) {
    int n = 0;
    for (int i = 0; i < m->nNodes && n < cap; i++)
        if (m->nodes[i].heard || m->nodes[i].restored) idx[n++] = i;   // (1.39) not a saved key whose node is not heard yet
    for (int i = 1; i < n; i++) {                            // insertion sort: newest first
        const int v = idx[i];
        int j = i - 1;
        while (j >= 0 && listedBefore(&m->nodes[v], &m->nodes[idx[j]], m->tickMs)) { idx[j + 1] = idx[j]; j--; }
        idx[j + 1] = v;
    }
    return n;
}

int mtmNodesToKeep(const MtMesh* m, int* idx, int cap) {
    int n = 0;
    const auto rank = [m](const MtNodeRec* x) { return (x->flags ? 2 : 0) + (talksWith(m, x->num) ? 1 : 0); };
    for (int i = 0; i < m->nNodes && n < cap; i++)
        if (m->nodes[i].heard || m->nodes[i].restored || m->nodes[i].flags) idx[n++] = i;
    for (int i = 1; i < n; i++) {
        const int v = idx[i], rv = rank(&m->nodes[v]);
        int j = i - 1;
        for (; j >= 0; j--) {
            const int rj = rank(&m->nodes[idx[j]]);
            if (rj > rv || (rj == rv && !listedBefore(&m->nodes[v], &m->nodes[idx[j]], m->tickMs))) break;
            idx[j + 1] = idx[j];
        }
        idx[j + 1] = v;
    }
    return n;
}

void mtmRestoreNode(MtMesh* m, const MtNodeRec* in) {
    if (in->num == m->myNum || in->num == MT_BROADCAST || in->num == 0) return;
    MtNodeRec* r = nodeFind(m, in->num);
    if (r && r->heard) return;                               // heard already since switching on: that is newer
    if (!r) {
        r = nodeTouch(m, in->num, m->tickMs);               // (1.41.1) ages counted from the last tick, not from 0
        r->heardMs = 0;
    }
    const bool hadKey = r->hasKey, kept = r->keyKept;
    uint8_t key[32];
    memcpy(key, r->key, 32);                                 // a key comes only from keys.txt (loadPeerKeys), never from here
    *r = *in;
    r->heard = false;
    r->restored = true;
    r->signer = false;                                       // (1.45) learnt from signatures heard, never from the card
    r->asked = false;
    r->heardMs = 0;
    r->hasKey = hadKey;
    r->keyKept = hadKey && kept;
    memcpy(r->key, key, 32);
    if (!hadKey) memset(r->key, 0, 32);
    r->longName[sizeof(r->longName) - 1] = 0;
    r->shortName[sizeof(r->shortName) - 1] = 0;
    memset(&r->tele, 0, sizeof(r->tele));                   // (1.43) telemetry is never on the card
    r->nextHop = 0;                                          // (1.44) nor a route
    if (r->ch > 1) r->ch = 0;
    if (r->hops < -1 || r->hops > 7) r->hops = -1;
}

static MtChat* chatAdd(MtMesh* m);

void mtmRestoreChat(MtMesh* m, const MtChat* in) {
    MtChat* c = chatAdd(m);
    *c = *in;
    c->sigOk = false;                                        // (1.45) a verdict of this session only
    c->text[MT_TEXT_MAX] = 0;
    c->emo[sizeof(c->emo) - 1] = 0;
    c->ms = 0;
    if (c->ch > 1) c->ch = 0;
    if (c->state > MTC_FAILED) c->state = MTC_RECEIVED;
    if (c->state == MTC_SENDING) c->state = MTC_FAILED;      // it was still waiting to go when the device went off
}

bool mtmRemoveNode(MtMesh* m, uint32_t num) {
    for (int i = 0; i < m->nNodes; i++) {
        if (m->nodes[i].num != num) continue;
        for (int k = 0; k < MT_SHARED_CACHE; k++)
            if (m->shared[k].used && m->shared[k].num == num) m->shared[k].used = false;
        const bool hadKey = m->nodes[i].hasKey;
        memmove(&m->nodes[i], &m->nodes[i + 1], sizeof(MtNodeRec) * (size_t)(m->nNodes - i - 1));
        m->nNodes--;
        if (hadKey) m->keysLearned++;                        // (the app saves keys.txt again, without it)
        m->storeGen++;
        return true;
    }
    return false;
}

bool mtmNodeFlag(MtMesh* m, uint32_t num, uint8_t flag, bool on) {
    MtNodeRec* r = nodeFind(m, num);
    if (!r) return false;
    if (((r->flags & flag) != 0) == on) return true;
    r->flags = (uint8_t)(on ? r->flags | flag : r->flags & ~flag);
    if (on && flag == MT_NF_IGNORED) {                       // as Meshtastic: what it told is forgotten (its key is kept here)
        r->hasPos = false;
        r->latI = r->lonI = r->alt = 0;
        memset(&r->tele, 0, sizeof(r->tele));
        r->flags &= (uint8_t)~MT_NF_FAVORITE;
    } else if (on && flag == MT_NF_FAVORITE) r->flags &= (uint8_t)~MT_NF_IGNORED;
    m->storeGen++;
    return true;
}
void mtmClearNodes(MtMesh* m, bool keepFavorites) {
    for (int i = m->nNodes - 1; i >= 0; i--)
        if (!(keepFavorites && (m->nodes[i].flags & MT_NF_FAVORITE))) mtmRemoveNode(m, m->nodes[i].num);
    m->storeGen++;
}

bool mtmAddContact(MtMesh* m, uint32_t num, const MtUser* u, uint32_t nowMs) {
    if (num == m->myNum || num == MT_BROADCAST || num == 0) return false;
    if (u->publicKeyLen == 32 && !keyOk(m, u->publicKey)) return false;
    MtNodeRec* r = nodeFind(m, num);
    if (r && r->hasKey && u->publicKeyLen == 32 && memcmp(r->key, u->publicKey, 32) != 0) return false;   // the first key is kept
    if (!r) {
        r = nodeTouch(m, num, nowMs);
        r->heard = false;
        r->heardMs = 0;
    }
    if (!r->heard) r->restored = true;                       // listed, as a node from the card is
    r->hasUser = true;
    mtmCleanText((const uint8_t*)u->longName, (int)strlen(u->longName), r->longName, sizeof(r->longName));
    mtmCleanText((const uint8_t*)u->shortName, (int)strlen(u->shortName), r->shortName, sizeof(r->shortName));
    r->hw = u->hwModel;
    r->role = (uint8_t)u->role;
    if (u->publicKeyLen == 32 && !r->hasKey) {
        memcpy(r->key, u->publicKey, 32);
        r->hasKey = true;
        m->keysLearned++;
        keyArrived(m, num, nowMs);
    }
    m->storeGen++;
    return true;
}

// (1.35.3) Emoji the screen cannot draw, by name: a greeting (often a single wave, or a reaction) showed as a lone '?'.
struct MtEmojiName { uint32_t cp; const char* name; };
static const MtEmojiName EMOJI[] = {
    {0x2600, "sun"}, {0x2601, "cloud"}, {0x2614, "rain"}, {0x26A0, "warning"}, {0x26A1, "lightning"}, {0x26C5, "cloudy"},
    {0x26F0, "mountain"}, {0x2705, "check"}, {0x270C, "peace"}, {0x2714, "check"}, {0x2728, "sparkles"}, {0x274C, "x"},
    {0x2753, "question mark"}, {0x2757, "exclamation"}, {0x2764, "heart"}, {0x2B50, "star"},
    {0x1F308, "rainbow"}, {0x1F327, "rain"}, {0x1F389, "party"}, {0x1F3D4, "mountain"}, {0x1F436, "dog"}, {0x1F440, "eyes"},
    {0x1F44B, "wave"}, {0x1F44C, "ok"}, {0x1F44D, "thumbs up"}, {0x1F44E, "thumbs down"}, {0x1F44F, "clap"},
    {0x1F4A9, "poop"}, {0x1F4AA, "strong"}, {0x1F4AF, "100"}, {0x1F4CD, "pin"}, {0x1F4E1, "antenna"}, {0x1F4F6, "signal"},
    {0x1F525, "fire"}, {0x1F600, "grin"}, {0x1F601, "grin"}, {0x1F602, "laugh"}, {0x1F603, "smile"}, {0x1F604, "smile"},
    {0x1F605, "phew"}, {0x1F606, "laugh"}, {0x1F609, "wink"}, {0x1F60A, "smile"}, {0x1F60D, "love"}, {0x1F60E, "cool"},
    {0x1F610, "meh"}, {0x1F615, "confused"}, {0x1F61B, "tongue"}, {0x1F621, "angry"}, {0x1F622, "sad"}, {0x1F62D, "cry"},
    {0x1F62E, "wow"}, {0x1F642, "smile"}, {0x1F643, "upside down"}, {0x1F64C, "hooray"}, {0x1F64F, "thanks"},
    {0x1F680, "rocket"}, {0x1F697, "car"}, {0x1F914, "thinking"}, {0x1F918, "rock on"}, {0x1F919, "call me"},
    {0x1F91D, "handshake"}, {0x1F923, "laugh"}, {0x1F970, "love"}, {0x1F973, "party"}, {0x1FAE1, "salute"},
};

static const char* emojiName(uint32_t cp) {
    for (const MtEmojiName& e : EMOJI) if (e.cp == cp) return e.name;
    return nullptr;
}

// (1.41) A reaction's own bytes, kept for the app when they are short and hold no 0 or control byte.
static void keepEmoji(MtChat* c, const uint8_t* p, int n) {
    c->emo[0] = 0;
    if (n <= 0 || n >= (int)sizeof(c->emo)) return;
    for (int i = 0; i < n; i++) if (p[i] < 32 || p[i] == 127) return;
    memcpy(c->emo, p, (size_t)n);
    c->emo[n] = 0;
}

// (1.41) A reaction kept as "reacted (name)" back to its emoji (the first one of that name), for the phone app; 0 if not.
static int emojiBack(const char* text, char* out) {
    if (strncmp(text, "reacted (", 9) != 0) return 0;
    const char* nm = text + 9;
    const size_t n = strlen(nm);
    if (n < 2 || nm[n - 1] != ')') return 0;
    for (const MtEmojiName& e : EMOJI) {
        if (strlen(e.name) != n - 1 || strncmp(e.name, nm, n - 1) != 0) continue;
        if (e.cp < 0x10000) {
            out[0] = (char)(0xE0 | e.cp >> 12); out[1] = (char)(0x80 | (e.cp >> 6 & 0x3F)); out[2] = (char)(0x80 | (e.cp & 0x3F));
            return 3;
        }
        out[0] = (char)(0xF0 | e.cp >> 18); out[1] = (char)(0x80 | (e.cp >> 12 & 0x3F));
        out[2] = (char)(0x80 | (e.cp >> 6 & 0x3F)); out[3] = (char)(0x80 | (e.cp & 0x3F));
        return 4;
    }
    return 0;
}

// Latin-1 letters (U+00C0..U+00FF) without their accents; '?' where there is no plain letter.
static const char LATIN1[] = "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYTsaaaaaaaceeeeiiiidnooooo/ouuuuyty";

// One UTF-8 character at in[i]: its code point and length, or false if it is not well formed.
static bool utf8At(const uint8_t* in, int len, int i, uint32_t* cp, int* n) {
    const uint8_t c = in[i];
    int k;
    uint32_t v, min;
    if (c >= 0xC2 && c <= 0xDF) { k = 2; v = c & 0x1Fu; min = 0x80; }
    else if (c >= 0xE0 && c <= 0xEF) { k = 3; v = c & 0x0Fu; min = 0x800; }
    else if (c >= 0xF0 && c <= 0xF4) { k = 4; v = c & 0x07u; min = 0x10000; }
    else return false;
    if (i + k > len) return false;
    for (int j = 1; j < k; j++) {
        if ((in[i + j] & 0xC0) != 0x80) return false;
        v = (v << 6) | (in[i + j] & 0x3Fu);
    }
    if (v < min || v > 0x10FFFF || (v >= 0xD800 && v <= 0xDFFF)) return false;
    *cp = v;
    *n = k;
    return true;
}

// Adds s to out if it all fits; otherwise a single '?' if that fits. False when out is full.
static bool put(char* out, int cap, int* o, const char* s) {
    const int n = (int)strlen(s);
    if (*o + n <= cap - 1) { memcpy(out + *o, s, (size_t)n); *o += n; return true; }
    if (*o < cap - 1) out[(*o)++] = '?';
    return false;
}

void mtmCleanText(const uint8_t* in, int len, char* out, int cap) {
    if (cap <= 0) return;
    int o = 0;
    bool full = false;
    for (int i = 0; i < len && !full && o < cap - 1;) {
        const uint8_t c = in[i];
        if (c < 0x80) {
            if (c >= 0x20 && c < 0x7f) out[o++] = (char)c;
            else out[o++] = (c == '\n' || c == '\r' || c == '\t') ? ' ' : '?';
            i++;
            continue;
        }
        uint32_t cp = 0;
        int n = 1;
        if (!utf8At(in, len, i, &cp, &n)) { out[o++] = '?'; i++; continue; }   // a broken byte: one '?'
        i += n;
        if (cp == 0xFE0F || cp == 0xFE0E || cp == 0x200D || (cp >= 0x1F3FB && cp <= 0x1F3FF)) continue;  // style, joiner, skin tone
        char word[24];
        if (cp >= 0xC0 && cp <= 0xFF) { word[0] = LATIN1[cp - 0xC0]; word[1] = 0; }
        else if (cp == 0xA0) snprintf(word, sizeof(word), " ");
        else if (cp == 0xB0) snprintf(word, sizeof(word), " deg");
        else if (cp == 0x2018 || cp == 0x2019) snprintf(word, sizeof(word), "'");
        else if (cp == 0x201C || cp == 0x201D) snprintf(word, sizeof(word), "\"");
        else if (cp == 0x2013 || cp == 0x2014) snprintf(word, sizeof(word), "-");
        else if (cp == 0x2026) snprintf(word, sizeof(word), "...");
        else if (const char* nm = emojiName(cp)) snprintf(word, sizeof(word), "(%s)", nm);
        else if (cp >= 0x2190) snprintf(word, sizeof(word), "(emoji)");   // arrows, symbols, pictographs
        else snprintf(word, sizeof(word), "?");                               // another alphabet: one '?' a letter
        full = !put(out, cap, &o, word);
    }
    out[o] = 0;
}

static MtChat* chatAdd(MtMesh* m) {
    if (m->nChat == MT_CHAT) {
        memmove(&m->chat[0], &m->chat[1], sizeof(MtChat) * (MT_CHAT - 1));
        m->nChat--;
    }
    MtChat* c = &m->chat[m->nChat++];
    memset(c, 0, sizeof(*c));
    m->storeGen++;
    return c;
}

static MtChat* chatById(MtMesh* m, uint32_t id) {
    for (int i = m->nChat - 1; i >= 0; i--)
        if (m->chat[i].from == m->myNum && m->chat[i].id == id) return &m->chat[i];
    return nullptr;
}

// ------------------------------------------------------------------ the phone's queue
void mtmPhoneOn(MtMesh* m, bool on) {
    if (!on) m->mqHead = m->mqN = 0;                         // (1.46) the server is reached through the phone only
    m->phoneOn = on;
    if (!on) m->phoneHead = m->phoneN = 0;
}

void mtmPhonePush(MtMesh* m, const MtPhonePacket* p) {
    if (!m->phoneOn) return;
    if (m->phoneN == MT_PHONEQ) {                            // full: the oldest goes
        m->phoneHead = (m->phoneHead + 1) % MT_PHONEQ;
        m->phoneN--;
        m->phoneDropped++;
    }
    m->phoneQ[(m->phoneHead + m->phoneN) % MT_PHONEQ] = *p;
    m->phoneN++;
}

// (1.46) a text already in the queue for the phone
static bool phoneWaiting(const MtMesh* m, const MtChat* c) {
    for (int i = 0; i < m->phoneN; i++) {
        const MtPhonePacket* p = &m->phoneQ[(m->phoneHead + i) % MT_PHONEQ];
        if (!p->notice && p->d.portnum == MT_PORT_TEXT && p->from == c->from && p->id == c->id) return true;
    }
    return false;
}
// (1.46) A text is the phone's once it is handed over (has), and no longer when it was never read (a disconnect).
void mtmPhoneHas(MtMesh* m, uint32_t from, uint32_t id, bool has) {
    for (int i = 0; i < m->nChat; i++)
        if (m->chat[i].from == from && m->chat[i].id == id && m->chat[i].phoneHas != has) { m->chat[i].phoneHas = has; return; }
}
// (1.47.1) What became of a text, for the app. A Meshtastic node keeps its routing packets for the app while the phone is
// away and gives them on reconnecting; here the last word on each text is kept with it instead. It is owed from the
// moment it happens until a packet that says it is handed over (mtmPhonePop), and again if the phone never read that one.
// Both apps mark a text "delivered to recipient" only by a packet from its addressee.
uint8_t mtmPhoneSays(const MtMesh* m, const MtPhonePacket* p) {
    if (p->notice || p->d.portnum != MT_PORT_ROUTING || !p->d.requestId) return 0;
    uint32_t err = 0;
    PbR r;
    PbField f;
    pbReader(&r, p->d.payload, p->d.len);
    while (pbNext(&r, &f)) if (f.field == 3 && f.wireType == PB_VARINT) err = (uint32_t)f.v;
    return err ? MTC_FAILED : p->from == m->myNum ? MTC_HEARD : MTC_DELIVERED;
}
void mtmPhoneOwe(MtMesh* m, uint32_t appId, uint8_t state) {   // handed over, but never read
    for (int i = 0; i < m->nChat; i++) {
        MtChat* c = &m->chat[i];
        if (c->from == m->myNum && c->owedId == appId && appId && !c->owed) { c->owed = state; return; }   // (something newer stands)
    }
}
static void owe(MtMesh* m, uint32_t id, uint32_t appId, uint8_t state, uint32_t err) {
    MtChat* c = chatById(m, id);
    if (!c) return;
    c->owed = state;
    c->owedErr = (uint8_t)err;
    c->owedId = appId;
}
static bool owedNow(const MtMesh* m, const MtChat* c) { return c->owed && c->phoneHas && !phoneWaiting(m, c); }   // (its text first)
int mtmPhoneBacklog(const MtMesh* m) {
    int n = 0;
    for (int i = 0; i < m->nChat; i++) n += (!m->chat[i].phoneHas && !phoneWaiting(m, &m->chat[i])) || owedNow(m, &m->chat[i]);
    return m->phoneOn ? n : 0;
}

void mtmChatRaw(MtMesh* m, MtChat* c, const uint8_t* b, int n) {
    c->rawLen = c->rawAt = 0;
    if (n <= 0 || n > MT_DATA_PAYLOAD_MAX || (n == (int)strlen(c->text) && memcmp(b, c->text, (size_t)n) == 0)) return;
    const int at = m->rawNext;                               // the oldest place: its text then goes to the app as shown
    m->rawNext = (uint8_t)((at + 1) % MT_RAW_KEPT);
    for (int i = 0; i < m->nChat; i++) if (m->chat[i].rawAt == at + 1) m->chat[i].rawLen = m->chat[i].rawAt = 0;
    memcpy(m->rawText[at], b, (size_t)n);
    c->rawAt = (uint8_t)(at + 1);
    c->rawLen = (uint8_t)n;
}

void mtmPhoneFill(MtMesh* m) {
    if (!m->phoneOn) return;
    for (int i = 0; i < m->nChat && m->phoneN < MT_PHONEQ; i++) {
        MtChat* c = &m->chat[i];
        if (c->phoneHas || phoneWaiting(m, c)) continue;
        MtPhonePacket p;
        memset(&p, 0, sizeof(p));
        p.from = c->from;
        p.to = c->to;
        p.id = c->id;
        p.rxTime = c->unixT;
        p.ch = c->ch;
        p.pki = c->pki;                                      // (1.46) a private text given later: still marked so
        p.sigOk = c->sigOk;                                  // (1.45) given later: still marked
        p.d.portnum = MT_PORT_TEXT;
        p.d.replyId = c->replyId;                            // (1.41) the app shows it under the message it answers
        int e = 0;
        if (c->reaction && c->emo[0]) { e = (int)strlen(c->emo); memcpy(p.d.payload, c->emo, (size_t)e); }   // its own bytes
        else if (c->reaction) e = emojiBack(c->text, (char*)p.d.payload);   // (from an older chat.txt: by its name)
        if (e) { p.d.len = e; p.d.emoji = 1; }               // a reaction: the emoji again, marked as one
        else if (c->rawLen) { p.d.len = c->rawLen; memcpy(p.d.payload, m->rawText[c->rawAt - 1], c->rawLen); }   // (1.46) as it came
        else {
            p.d.len = (int)strlen(c->text);
            if (p.d.len > (int)sizeof(p.d.payload)) p.d.len = (int)sizeof(p.d.payload);
            memcpy(p.d.payload, c->text, (size_t)p.d.len);
        }
        mtmPhonePush(m, &p);                                 // (1.46: marked as given in mtmPhonePop)
    }
    for (int i = 0; i < m->nChat && m->phoneN < MT_PHONEQ; i++) {   // (1.47.1) then what became of texts while it was away
        MtChat* c = &m->chat[i];
        if (!owedNow(m, c)) continue;
        bool waits = false;                                  // (said by a packet in the queue already)
        for (int k = 0; k < m->phoneN && !waits; k++) {
            const MtPhonePacket* q = &m->phoneQ[(m->phoneHead + k) % MT_PHONEQ];
            waits = !q->notice && q->d.requestId == c->owedId && mtmPhoneSays(m, q) == c->owed;
        }
        if (waits) continue;
        mtmPhoneRouting(m, c->owedId, c->owed == MTC_FAILED ? c->owedErr : MT_ROUTING_PORT_ERR_NONE, c->unixT);
        MtPhonePacket* p = &m->phoneQ[(m->phoneHead + m->phoneN - 1) % MT_PHONEQ];
        if (c->owed == MTC_DELIVERED) { p->from = c->to; p->ch = c->ch; }
    }
}

bool mtmPhonePop(MtMesh* m, MtPhonePacket* out) {
    if (m->phoneN == 0) return false;
    *out = m->phoneQ[m->phoneHead];
    m->phoneHead = (m->phoneHead + 1) % MT_PHONEQ;
    m->phoneN--;
    if (!out->notice && out->d.portnum == MT_PORT_TEXT) mtmPhoneHas(m, out->from, out->id, true);
    if (const uint8_t says = mtmPhoneSays(m, out))           // (1.47.1) told
        for (int i = 0; i < m->nChat; i++) {
            MtChat* c = &m->chat[i];
            if (c->from == m->myNum && c->phoneHas && c->owedId == out->d.requestId && c->owed == says) c->owed = 0;   // (before its text: said again after it)
        }
    return true;
}

// A routing answer to the phone about one of its packets (Routing.error_reason; 0 = delivered).
void mtmPhoneRouting(MtMesh* m, uint32_t requestId, uint32_t err, uint32_t unixNow) {
    MtPhonePacket p;
    memset(&p, 0, sizeof(p));
    p.from = m->myNum;
    p.to = m->myNum;
    p.id = newId(m);
    p.rxTime = unixNow;
    p.d.portnum = MT_PORT_ROUTING;
    PbW w;
    pbInit(&w, p.d.payload, sizeof(p.d.payload));
    pbU32(&w, 3, err, true);                                 // error_reason: present even when NONE
    p.d.len = w.n;
    p.d.requestId = requestId;
    mtmPhonePush(m, &p);
}

// (1.45.2) A ClientNotification for the app (both apps show it as an alert): the text, the packet it is about.
void mtmPhoneNotice(MtMesh* m, uint32_t replyId, const char* text, uint32_t unixNow) {
    MtPhonePacket p;
    memset(&p, 0, sizeof(p));
    p.notice = true;
    p.from = p.to = m->myNum;
    p.rxTime = unixNow;
    const int n = (int)strnlen(text, sizeof(p.d.payload));
    memcpy(p.d.payload, text, (size_t)n);
    p.d.len = n;
    p.d.requestId = replyId;
    mtmPhonePush(m, &p);
}

// ------------------------------------------------------------------ sending
int mtmTxFree(const MtMesh* m) {
    int n = 0;
    for (int i = 0; i < MT_TXQ; i++) n += !m->tx[i].used;
    return n;
}

// (1.39.1) the log's events: kept until taken; the oldest gives way when nobody takes them
static MtEvent* evAdd(MtMesh* m, uint8_t kind, uint32_t nowMs, uint32_t peer, uint32_t id) {
    if (m->evN == MT_EVENTS) {
        m->evHead = (uint8_t)((m->evHead + 1) % MT_EVENTS);
        m->evN--;
        m->evLost++;
    }
    MtEvent* e = &m->ev[(m->evHead + m->evN) % MT_EVENTS];
    m->evN++;
    memset(e, 0, sizeof(*e));
    e->kind = kind;
    e->ms = nowMs;
    e->peer = peer;
    e->id = id;
    return e;
}
// ------------------------------------------------------------------ (1.49) last heard, and the path test
static MtTx* txAdd(MtMesh* m, int room = 0);
bool mtmLastHeard(const MtMesh* m, uint32_t num, uint32_t nowMs, uint32_t unixNow, uint32_t* secs, bool* mqtt) {
    const MtNodeRec* r = mtmNode(m, num);
    bool known = false;
    uint32_t age = 0;
    *secs = 0;
    *mqtt = false;
    if (r && r->heard) { known = true; age = nowMs - r->heardMs; *mqtt = r->viaMqtt; }
    for (const auto& s : m->airSeen)
        if (s.num == num && num && (!known || nowMs - s.ms <= age)) { known = true; age = nowMs - s.ms; *mqtt = s.mqtt; }
    if (known) { *secs = age / 1000; return true; }
    if (!r || !r->heardUnix || !unixNow || unixNow < r->heardUnix) return false;   // (from the card: before the start)
    *secs = unixNow - r->heardUnix;
    return true;
}
void mtHeardWords(char* out, int cap, bool known, uint32_t secs, bool mqtt) {
    char t[24];
    const unsigned long min = secs / 60, h = min / 60;
    if (!known) { snprintf(out, (size_t)cap, "not heard since the start"); return; }
    if (min < 1) snprintf(t, sizeof(t), "%lu s", (unsigned long)secs);
    else if (h < 1) snprintf(t, sizeof(t), "%lu min", min);
    else if (h >= 48) snprintf(t, sizeof(t), "%lu days", h / 24);
    else if (min % 60) snprintf(t, sizeof(t), "%lu h %lu min", h, min % 60);
    else snprintf(t, sizeof(t), "%lu h", h);
    const char* by = mqtt ? " by MQTT" : "";
    if (secs < MT_HEARD_LATELY_S) snprintf(out, (size_t)cap, "heard %s ago%s", t, by);
    else snprintf(out, (size_t)cap, "not heard for %s%s", t, mqtt ? " (MQTT)" : "");
}
void mtHeardShort(char* out, int cap, bool known, uint32_t secs) {
    out[0] = 0;
    if (!known) return;
    if (secs < 60) snprintf(out, (size_t)cap, "<1m");
    else if (secs < 3600) snprintf(out, (size_t)cap, "%lum", (unsigned long)(secs / 60));
    else if (secs < 48 * 3600u) snprintf(out, (size_t)cap, "%luh", (unsigned long)(secs / 3600));
    else snprintf(out, (size_t)cap, "%lud", (unsigned long)(secs / 86400));
}
// The table's entry for a node, made if need be (the one longest silent makes room).
static MtAirSeen* airSeenOf(MtMesh* m, uint32_t num, uint32_t nowMs) {
    MtAirSeen* old = &m->airSeen[0];
    for (auto& s : m->airSeen) {
        if (s.num == num) return &s;
        if (old->num && (!s.num || nowMs - s.ms > nowMs - old->ms)) old = &s;
    }
    memset(old, 0, sizeof(*old));
    old->num = num;
    return old;
}

int mtmPathAsk(MtMesh* m, uint32_t to, uint32_t nowMs) {
    if (!to || to == MT_BROADCAST || to == m->myNum) return -2;
    MtPath* p = &m->path;
    if (p->state != MTPA_NONE && nowMs - p->ms < MT_PATH_GAP_MS) return (int)((MT_PATH_GAP_MS - (nowMs - p->ms) + 999) / 1000);
    if (p->state == MTPA_ASKED && !p->sent) return (int)(MT_PATH_GAP_MS / 1000);   // (the last one has not left yet)
    if (mtmTxFree(m) <= MT_TXQ_ACK_ROOM) return -1;          // only a place that is free: no text's later tries end for it
    MtTx* t = txAdd(m, MT_TXQ_ACK_ROOM);
    if (!t) return -1;
    t->to = to;
    t->id = newId(m);
    t->hopLimit = m->hops;
    t->nextMs = nowMs;
    t->ch = dmChannel(m, to, 0);
    t->d.portnum = MT_PORT_TRACEROUTE;
    t->d.wantResponse = true;
    memset(p, 0, sizeof(*p));
    p->to = to;
    p->id = t->id;
    p->ms = nowMs;
    p->state = MTPA_ASKED;
    return 0;
}
static void pathState(MtMesh* m, uint8_t state, uint32_t nowMs) {
    MtPath* p = &m->path;
    p->state = state;
    p->doneMs = nowMs;
    MtEvent* e = evAdd(m, MTE_PATH, nowMs, p->to, p->id);
    e->tryNo = state;
    e->ref = nowMs - p->ms;
    e->err = p->err;
}
// The question heard passed on: every relay adds its number, so the longest copy shows how far it was seen to go.
static void pathCopy(MtMesh* m, const MtAir* a, const MtData* d, uint32_t nowMs) {
    MtPath* p = &m->path;
    MtRoute r;
    if (!p->id || a->id != p->id || p->state == MTPA_ANSWERED || !mtRouteDecode(d->payload, d->len, &r)) return;
    if (p->copies < 255) p->copies++;
    if (p->copies == 1 || r.nTowards > p->r.nTowards) { p->r = r; p->lastRelay = a->relay; }
    evAdd(m, MTE_PATH_COPY, nowMs, a->relay, a->id)->ref = (uint32_t)r.nTowards;
}
static void pathTick(MtMesh* m, uint32_t nowMs) {
    MtPath* p = &m->path;
    if (p->state != MTPA_ASKED || nowMs - p->ms < MT_PATH_WAIT_MS) return;
    if (!p->sent) for (auto& t : m->tx) if (t.used && t.id == p->id) t.used = false;   // (it never found its turn)
    pathState(m, MTPA_NO_ANSWER, nowMs);
}

bool mtmEventPop(MtMesh* m, MtEvent* out) {
    if (!m->evN) return false;
    *out = m->ev[m->evHead];
    m->evHead = (uint8_t)((m->evHead + 1) % MT_EVENTS);
    m->evN--;
    return true;
}

// (1.45.2) `room`: free places that must stay free (MT_TXQ_ACK_ROOM for texts: acknowledgements always find one)
static void giveUp(MtMesh* m, MtTx* t, uint32_t nowMs, uint32_t unixNow);
int mtmTxRoom(const MtMesh* m) {
    int n = 0;
    for (const auto& t : m->tx) n += !t.used || mtmTxLate(&t);
    return n;
}
static MtTx* txAdd(MtMesh* m, int room) {
    // (1.46) An acknowledgement that has already gone out, waiting to be tried again, gives its place up (the oldest
    // first): but only when that leaves `room` places free besides the new one's.
    const auto spare = [](const MtTx& t) { return t.used && t.d.portnum == MT_PORT_ROUTING && t.wantAck && t.tries > 0; };
    int can = mtmTxFree(m);
    for (const auto& t : m->tx) can += spare(t) || mtmTxLate(&t);   // (1.46.1) then the oldest text in its late tries
    if (can <= room) return nullptr;
    while (mtmTxFree(m) <= room) {
        MtTx* old = nullptr;
        for (auto& t : m->tx)
            if (spare(t) && (!old || (int32_t)(t.seq - old->seq) < 0)) old = &t;
        if (old) { old->used = false; continue; }
        for (auto& t : m->tx)
            if (mtmTxLate(&t) && (!old || (int32_t)(t.seq - old->seq) < 0)) old = &t;
        giveUp(m, old, m->tickMs, 0);
    }
    for (int i = 0; i < MT_TXQ; i++)
        if (!m->tx[i].used) {
            memset(&m->tx[i], 0, sizeof(MtTx));
            m->tx[i].used = true;
            m->tx[i].chat = -1;
            m->tx[i].seq = ++m->txSeq;
            return &m->tx[i];
        }
    return nullptr;
}

static MtTx* txById(MtMesh* m, uint32_t id) {
    for (int i = 0; i < MT_TXQ; i++)
        if (m->tx[i].used && id && (m->tx[i].id == id || m->tx[i].airId == id || m->tx[i].airId2 == id)) return &m->tx[i];   // (1.47.1)
    return nullptr;
}

static uint32_t appIdOf(const MtTx* t) { return t->appId ? t->appId : t->id; }

static void evWay(const MtMesh* m, MtEvent* e, const MtAir* a) {   // (1.46.1)
    e->via = m->rxVia;
    e->hops = a->hopStart >= a->hopLimit ? (uint8_t)(a->hopStart - a->hopLimit) : 0;
}
// (1.45.2) A direct message reported relayed or finished: kept MT_DONE_KEEP_MS for an acknowledgement that comes later.
static void doneAdd(MtMesh* m, const MtTx* t, uint8_t state) {
    if (t->to == MT_BROADCAST || !t->wantAck || t->d.portnum == MT_PORT_ROUTING) return;
    MtDone* k = &m->done[m->doneAt];
    m->doneAt = (m->doneAt + 1) % MT_DONE;
    k->used = true;
    k->id = t->id;
    k->airId = t->airId;
    k->appId = appIdOf(t);
    k->to = t->to;
    k->ms = t->lastTryMs;
    k->state = state;
    k->fromPhone = t->fromPhone;
    k->pki = t->pki;
}
static MtDone* doneFind(MtMesh* m, uint32_t id, uint32_t from, uint32_t nowMs) {
    for (int i = 0; i < MT_DONE; i++) {
        MtDone* k = &m->done[i];
        if (k->used && nowMs - k->ms > MT_DONE_KEEP_MS) k->used = false;
        if (k->used && id && (k->id == id || k->airId == id) && k->to == from) return k;
    }
    return nullptr;
}

// A packet of this device is through: heard passed on (`implicit`), or acknowledged by its addressee.
static void txDone(MtMesh* m, MtTx* t, bool implicit, uint32_t unixNow) {
    MtChat* c = chatById(m, t->id);
    if (c) c->state = implicit ? MTC_HEARD : MTC_DELIVERED;
    if (c && (t->fromPhone || !implicit)) owe(m, t->id, appIdOf(t), c->state, 0);   // (1.47.1)
    if (t->fromPhone && implicit) mtmPhoneRouting(m, appIdOf(t), MT_ROUTING_PORT_ERR_NONE, unixNow);   // (an explicit one reaches the phone itself)
    if (!implicit) doneAdd(m, t, MTC_DELIVERED);             // (1.45.2) a copy of the ack is then no stray
    t->used = false;
}

// (1.45.2) Channel use as Meshtastic's contention window: map(util, 0, 100, CWmin, CWmax) (Arduino's integer map).
static int cwNow(MtMesh* m, uint32_t nowMs) {
    long u = (long)mtmChannelUtil(m, nowMs);
    if (u < 0) u = 0;
    if (u > 100) u = 100;
    return (int)(u * (MT_CW_MAX - MT_CW_MIN) / 100 + MT_CW_MIN);
}
static uint32_t slotMs(const MtMesh* m);
static uint32_t frameAirMs(const MtMesh* m, int bytes) {
    float bw;
    int sf, cr;
    mtPresetParams(m->preset, false, &bw, &sf, &cr);
    return mtFrameAirMs(bytes, sf, bw, cr);
}
uint32_t mtmRetryMs(MtMesh* m, int bytes, uint32_t nowMs) {
    const uint32_t slot = slotMs(m);
    return 2u * frameAirMs(m, bytes) + ((1u << cwNow(m, nowMs)) + 2u * MT_CW_MAX + (1u << ((MT_CW_MAX + MT_CW_MIN) / 2))) * slot +
           MT_PROCESSING_MS;
}

uint32_t mtmAckDelayMs(MtMesh* m, uint32_t nowMs) { return (rand32(m) % (1u << cwNow(m, nowMs))) * slotMs(m); }

// (1.45.2) Pending tries pushed back by `ms` (a packet this device starts, a frame heard), as ReliableRouter does;
// `except`: the packet just sent.
static void pushBack(MtMesh* m, uint32_t ms, const MtTx* except) {
    for (int i = 0; i < MT_TXQ; i++) {
        MtTx* t = &m->tx[i];
        if (t->used && t != except && t->wantAck && t->tries > 0 && t->tries <= mtmTriesOf(t)) t->nextMs += ms;
    }
}

// (1.45.2) The card's key store: a node without a key here is looked up there (the nodes it had none for are not
// looked up again for MT_KEY_MISS_MS). True when the node now has a key.
static bool keyFor(MtMesh* m, uint32_t num, uint32_t nowMs, bool forRx) {
    if (!m->pkiOn || num == MT_BROADCAST || num == 0 || num == m->myNum) return false;
    const MtNodeRec* r = nodeFind(m, num);
    if (r && r->hasKey) return true;
    if (!m->keyLookup) return false;
    for (int i = 0; i < MT_KEY_MISSES; i++)
        if (m->keyMiss[i].num == num && nowMs - m->keyMiss[i].ms < MT_KEY_MISS_MS) return false;
    uint8_t key[32];
    uint8_t ch = 0;
    if (m->keyLookup(m->keyCtx, num, key, &ch) && mtmNodeKey(m, num, key, ch, nowMs, false)) {
        if (MtNodeRec* k = nodeFind(m, num)) k->keyKept = true;   // (1.46.1) nothing to save
        m->keysLearned--;
        memset(key, 0, sizeof(key));
        m->keysFound++;
        evAdd(m, MTE_KEY_FOUND, nowMs, num, 0)->ref = forRx ? 1 : 0;
        return true;
    }
    m->keyMiss[m->keyMissAt].num = num;
    m->keyMiss[m->keyMissAt].ms = nowMs;
    m->keyMissAt = (m->keyMissAt + 1) % MT_KEY_MISSES;
    return false;
}
void mtmSetKeyStore(MtMesh* m, bool (*fn)(void* ctx, uint32_t num, uint8_t key[32], uint8_t* ch), void* ctx) {
    m->keyLookup = fn;
    m->keyCtx = ctx;
    memset(m->keyMiss, 0, sizeof(m->keyMiss));
}

// (1.45.2) A direct text to a node without a key: held for it (its card asked for), unless asked lately with no answer.
static void keyWait(MtMesh* m, MtTx* t, MtChat* c, uint32_t nowMs) {
    if (!m->pkiOn || t->pki || t->to == MT_BROADCAST || t->d.portnum != MT_PORT_TEXT) return;
    for (int i = 0; i < MT_KEY_ASKS; i++)
        if (m->keyAsk[i].num == t->to && nowMs - m->keyAsk[i].ms < MT_KEY_ASK_GAP_MS) {   // asked lately: unlocked now
            for (int k = 0; k < MT_TXQ; k++)                 // (unless a text before it still waits for that answer)
                if (&m->tx[k] != t && m->tx[k].used && m->tx[k].keyWait && m->tx[k].to == t->to) {
                    t->keyWait = true;
                    t->nextMs = m->tx[k].nextMs;
                    return;
                }
            if (c) c->unlocked = true;
            m->sentUnlocked++;
            evAdd(m, MTE_UNLOCKED, nowMs, t->to, t->id);
            return;
        }
    m->keyAsk[m->keyAskAt].num = t->to;
    m->keyAsk[m->keyAskAt].ms = nowMs;
    m->keyAskAt = (m->keyAskAt + 1) % MT_KEY_ASKS;
    t->keyWait = true;
    t->keyAskDue = true;
    t->nextMs = nowMs + MT_KEY_WAIT_MS;
    m->keyWaits++;
    evAdd(m, MTE_KEY_WAIT, nowMs, t->to, t->id)->ref = 1;
}
static int dataSize(const MtData* d);
static void keyArrived(MtMesh* m, uint32_t num, uint32_t nowMs) {
    for (int i = 0; i < MT_TXQ; i++) {
        MtTx* t = &m->tx[i];
        if (!t->used || !t->keyWait || t->to != num) continue;
        const bool fits = dataSize(&t->d) + MT_PKI_OVERHEAD <= MT_FRAME_MAX - MT_HEADER;
        t->keyWait = false;
        t->keyAskDue = false;
        evAdd(m, MTE_KEY_CAME, nowMs, num, t->id)->ref = MT_KEY_WAIT_MS - (t->nextMs - nowMs);
        t->nextMs = nowMs;
        if (!fits) continue;
        t->pki = true;
        m->keyCame++;
        if (MtChat* c = chatById(m, t->id)) c->pki = true;
    }
}

bool mtmSendText(MtMesh* m, const char* text, uint32_t to, uint32_t nowMs, uint32_t unixNow, uint8_t ch) {
    const int len = (int)strnlen(text, MT_TEXT_MAX);
    if (len == 0) return false;
    if (!mtmChannelOn(m, ch)) return false;
    MtTx* t = txAdd(m, MT_TXQ_ACK_ROOM);
    if (!t) return false;
    if (to != MT_BROADCAST) keyFor(m, to, nowMs, false);     // (1.45.2) the card's key store
    if (to != MT_BROADCAST) dmPeerAdd(m, to);                // (1.45.3) kept in the node list
    t->to = to;
    t->id = newId(m);
    t->wantAck = true;                                       // a broadcast: confirmed when a node is heard passing it on
    t->hopLimit = m->hops;
    t->nextMs = nowMs;
    t->d.portnum = MT_PORT_TEXT;
    t->pki = mtmPkiFor(m, to);                               // (1.39) private when its key is known
    ch = dmChannel(m, to, ch);                               // (1.39) a direct message: the node's own channel
    t->ch = ch;
    memcpy(t->d.payload, text, (size_t)len);
    t->d.len = len;
    MtChat* c = chatAdd(m);
    c->ch = ch;
    c->from = m->myNum;
    c->to = to;
    c->id = t->id;
    c->unixT = unixNow;
    c->ms = nowMs;
    c->state = MTC_SENDING;
    c->pki = t->pki;
    memcpy(c->text, text, (size_t)len);
    c->text[len] = 0;
    keyWait(m, t, c, nowMs);                                 // (1.45.2) no key: held for it a while
    if (to != MT_BROADCAST) mtmAskName(m, to, nowMs, MT_ASK_WRITTEN);   // (1.45.1) written to: its name, if it has none
    return true;
}

// (1.41) A reply (Data.reply_id) or a reaction (Data.emoji = 1, the text being the emoji), as Meshtastic's apps send them.
bool mtmSendReply(MtMesh* m, const char* text, uint32_t to, uint32_t replyId, bool emoji, uint32_t nowMs, uint32_t unixNow, uint8_t ch) {
    if (!mtmSendText(m, text, to, nowMs, unixNow, ch)) return false;
    MtChat* c = &m->chat[m->nChat - 1];
    MtTx* t = txById(m, c->id);
    if (t) {
        t->d.replyId = replyId;
        t->d.emoji = emoji ? 1 : 0;
    }
    c->replyId = replyId;
    c->reaction = emoji;
    if (emoji) {                                             // shown as a received one is: "reacted X"
        keepEmoji(c, (const uint8_t*)text, (int)strlen(text));
        char e[MT_TEXT_MAX + 1 - 8];
        mtmCleanText((const uint8_t*)text, (int)strlen(text), e, sizeof(e));
        snprintf(c->text, sizeof(c->text), "reacted %s", e);
    }
    return true;
}

// Rounded as Meshtastic rounds a channel's position: the low bits dropped, the middle of the square kept.
static int32_t roundPos(int32_t v, uint32_t bits);

// (1.46) How exact a position may be on channel ch: this device's limit, or what the app set for the channel if that is
// coarser; 0 = no position on this channel. Until the app has set it: this device's limit.
uint32_t mtmPosBits(const MtMesh* m, int ch) {
    if (ch < 0 || ch >= MT_CHANNELS || (!m->chans.ch[ch].posSet && !m->chans.ch[ch].posPrecision)) return MT_POS_PRECISION;
    const uint32_t b = m->chans.ch[ch].posPrecision;
    return b < (uint32_t)MT_POS_PRECISION ? b : (uint32_t)MT_POS_PRECISION;
}
// (1.46) Positions go out now: sharing on, a place known, and not switched off for the primary channel in the app.
static bool sharesNow(const MtMesh* m) { return m->shareFix && m->hasFix && mtmPosBits(m, 0) != 0; }
// (1.46) A position due: at its interval, or ("smart", as Meshtastic) once this device has moved far enough and the
// rounded place it tells is another one than last time (stock sends the same rounded place again and again).
static int32_t roundPos(int32_t v, uint32_t bits);
static bool posDue(const MtMesh* m, uint32_t nowMs) {
    if (m->quiet || !sharesNow(m)) return false;
    bool due = (int32_t)(nowMs - m->posDueMs) >= 0;
    if (!due && m->app.smart && m->posSentMs && nowMs - m->posSentMs >= (uint32_t)m->app.smartS * 1000u) {
        const uint32_t bits = mtmPosBits(m, 0);
        const double la = (double)(m->fixLatI - m->posSentLatI) * 0.0111195, lo = (double)(m->fixLonI - m->posSentLonI) * 0.0111195 * cos(m->fixLatI * 1e-7 * 0.01745329252);
        due = la * la + lo * lo >= (double)m->app.smartM * m->app.smartM &&
              (roundPos(m->fixLatI, bits) != roundPos(m->posSentLatI, bits) || roundPos(m->fixLonI, bits) != roundPos(m->posSentLonI, bits));
    }
    return due && mtmChannelUtil(const_cast<MtMesh*>(m), nowMs) < MT_POLITE_POS_UTIL;   // a busy channel: it waits
}
// (1.46) The name card's own turn (not one asked for): waits while the channel is busy, as Meshtastic's.
static bool cardDue(const MtMesh* m, uint32_t nowMs) {
    return !m->quiet && (int32_t)(nowMs - m->nodeinfoDueMs) >= 0 && mtmChannelUtil(const_cast<MtMesh*>(m), nowMs) < MT_POLITE_CARD_UTIL;
}
// (1.46) What `d` takes in a frame as seal() sends it, flags field and all (too large to encode: more than any frame).
static int dataSize(const MtData* d) {
    MT_WORK(MtData, x);
    MT_WORK(uint8_t[MT_FRAME_MAX], tmp);
    x = *d;
    x.hasBitfield = true;
    x.bitfield |= 1u;
    x.sigLen = 0;
    const int n = mtDataEncode(&x, tmp, sizeof(tmp));
    return n > 0 ? n : MT_FRAME_MAX;
}
MtPhoneSend mtmSendFromPhone(MtMesh* m, uint32_t to, uint32_t id, bool wantAck, uint8_t hopLimit, const MtData* d, uint32_t nowMs,
                             uint32_t unixNow, uint8_t ch, bool pki, const uint8_t* pubKey) {
    MtData pos;
    if (id) for (uint32_t x : m->appIds) if (x == id) return MTSEND_QUEUED;   // (1.46) taken already: once is enough
    if (!mtmChannelOn(m, ch)) return MTSEND_FULL;
    const bool direct = to != MT_BROADCAST && to != m->myNum && to != 0;
    if (pki && direct && pubKey && m->pkiOn) mtmNodeKey(m, to, pubKey, 0, nowMs, false);   // (1.39) the app's key for it
    if (direct && pkiPort(d->portnum)) keyFor(m, to, nowMs, false);   // (1.45.2) the card's key store
    bool lock = direct && pkiPort(d->portnum) && mtmPkiFor(m, to);
    if (pki && !lock) return MTSEND_NOKEY;                   // asked for private, and it cannot be: not sent unlocked
    if (dataSize(d) + (lock ? MT_PKI_OVERHEAD : 0) > MT_FRAME_MAX - MT_HEADER) return MTSEND_TOOLARGE;   // (1.46: always looked at)
    if (direct) ch = dmChannel(m, to, ch);                   // (1.39) a direct message: the node's own channel
    if (d->portnum == MT_PORT_POSITION) {                   // the phone's own location: the same rule as this device's
        MtPosition p;
        const uint32_t bits = direct ? (uint32_t)MT_POS_PRECISION : mtmPosBits(m, ch);
        if (!m->shareFix || !bits) {
            // (1.46) "where are you": the question goes out, this device's own place does not go with it
            if (!direct || !d->wantResponse) return MTSEND_PRIVATE;
            pos = *d;
            pos.len = 0;
            d = &pos;
        } else {
        if (!mtPositionDecode(d->payload, d->len, &p)) return MTSEND_PRIVATE;
        p.latI = p.hasLat ? roundPos(p.latI, bits) : 0;
        p.lonI = p.hasLon ? roundPos(p.lonI, bits) : 0;
        p.hasAlt = false;
        p.alt = 0;
        p.precisionBits = bits;
        pos = *d;
        pos.len = mtPositionEncode(&p, pos.payload, sizeof(pos.payload));
        if (pos.len <= 0) return MTSEND_PRIVATE;
        d = &pos;
        }
    }
    MtTx* t = txAdd(m, MT_TXQ_ACK_ROOM);
    if (!t) return MTSEND_FULL;
    if (id) { m->appIds[m->appIdAt] = id; m->appIdAt = (uint8_t)((m->appIdAt + 1) % MT_APP_IDS); }
    if (d->portnum == MT_PORT_WAYPOINT && (to == MT_BROADCAST || to == m->myNum)) {   // (1.43) kept here as well
        MtWaypoint w;
        if (mtWaypointDecode(d->payload, d->len, &w)) mtmWaypointIn(m, &w, m->myNum, ch, nowMs, unixNow);
    }
    t->to = to;
    t->id = id ? id : newId(m);
    t->wantAck = wantAck;
    t->fromPhone = true;
    t->ch = ch;
    t->pki = lock;
    t->hopLimit = hopLimit >= 1 && hopLimit <= 7 ? hopLimit : m->hops;
    t->nextMs = nowMs;
    t->d = *d;
    if (d->portnum == MT_PORT_TEXT && (to == MT_BROADCAST || to != m->myNum)) {   // shown here as well
        MtChat* c = chatAdd(m);
        c->from = m->myNum;
        c->to = to;
        c->id = t->id;
        c->unixT = unixNow;
        c->ms = nowMs;
        c->state = MTC_SENDING;
        c->fromPhone = true;
        c->ch = ch;
        c->pki = lock;
        c->phoneHas = true;                                // (1.36.1) the app wrote it
        c->replyId = d->replyId;                           // (1.41) a reply or a reaction from the app
        c->reaction = d->emoji != 0;
        if (d->emoji) {
            char e[MT_TEXT_MAX + 1 - 8];
            keepEmoji(c, d->payload, d->len);
            mtmCleanText(d->payload, d->len, e, sizeof(e));
            snprintf(c->text, sizeof(c->text), "reacted %s", e);
        } else mtmCleanText(d->payload, d->len, c->text, sizeof(c->text));
    }
    if (direct && d->portnum == MT_PORT_TEXT) dmPeerAdd(m, to);          // (1.45.3) kept in the node list
    if (direct && wantAck) keyWait(m, t, chatById(m, t->id), nowMs);   // (1.45.2) no key: held for it a while
    if (direct && d->portnum == MT_PORT_TEXT) mtmAskName(m, to, nowMs, MT_ASK_WRITTEN);   // (1.45.1) written to from the app
    return MTSEND_QUEUED;
}

void mtmSetFix(MtMesh* m, bool hasFix, double lat, double lon, int altM) {
    m->hasFix = hasFix && lat >= -90 && lat <= 90 && lon >= -180 && lon <= 180;
    if (!m->hasFix) return;
    m->fixLatI = (int32_t)lround(lat * 1e7);
    m->fixLonI = (int32_t)lround(lon * 1e7);
    m->fixAlt = altM;
}

void mtmShareFix(MtMesh* m, bool on, uint32_t nowMs) {
    if (on && !m->shareFix) m->posDueMs = nowMs + 10000;
    m->shareFix = on;
}

static int32_t roundPos(int32_t v, uint32_t bits) {
    if (bits == 0 || bits >= 32) return v;
    const uint32_t mask = 0xffffffffu << (32 - bits);
    return (int32_t)(((uint32_t)v & mask) + (1u << (31 - bits)));
}

static const int MT_AGAIN_BYTES = 7;                         // (1.47.1) the mark with an id: 2 for the field's number, up to 5
static int seal(MtMesh* m, uint32_t to, uint32_t id, bool wantAck, uint8_t hops, const MtData* d0, uint8_t* frame, int cap,
                uint8_t ch = 0, bool pki = false, uint32_t nowMs = 0) {
    // (1.41) As a Meshtastic node sends everything: the bitfield present, "OK to MQTT" (bit 0) as set (off to start with)
    MT_WORK(MtData, dd);
    dd = *d0;
    dd.hasBitfield = true;
    // bit 0 "OK to MQTT" as set, bit 1 "wants a response" as Meshtastic's router sets them (Router.cpp, 2.8.3)
    dd.bitfield = (dd.bitfield & ~3u) | (m->okToMqtt ? 1u : 0u) | (dd.wantResponse ? 2u : 0u);
    dd.sigLen = 0;                                           // (1.45) a signature set by the app is never sent
    dd.mark = m->sealMark;                                   // (1.47.1)
    dd.again = m->sealAgain;
    m->sealMark = false;
    m->sealAgain = 0;
    // (1.45) Signed as Meshtastic 2.8 signs (Router.cpp, perhapsEncode): broadcasts and positions, not private messages,
    // not traceroutes; and here not the name card either (see mtmSetSigning). Only when the 66 bytes still fit.
    if (m->signOn && m->edReady && !pki && (to == MT_BROADCAST || dd.portnum == MT_PORT_POSITION) &&
        dd.portnum != MT_PORT_NODEINFO && dd.portnum != MT_PORT_TRACEROUTE) {
        dd.sigLen = MT_SIG_SIZE;
        const int fits = mtDataEncode(&dd, sigBytes, MT_FRAME_MAX);   // the size with the signature (the bytes unused)
        const int n = mtSignedBytes(m->myNum, id, to, &dd, sigBytes, sizeof(sigBytes));
        dd.sigLen = 0;
        if (fits > 0 && fits + MT_HEADER <= MT_FRAME_MAX && n > 0) {
            uint8_t z[64];
            for (int i = 0; i < 64; i += 4) {
                const uint32_t v = rand32(m);
                memcpy(z + i, &v, 4);
            }
            if (m->heavy) m->heavy(true);                    // (1.46) at full speed, as the key calculations
            const bool done = xeddsaSign(dd.sig, m->edA, m->edPub, sigBytes, (size_t)n, z);
            if (m->heavy) m->heavy(false);
            if (done) {
                dd.sigLen = MT_SIG_SIZE;
                m->signedSent++;
            }
        }
    }
    const MtData* d = &dd;
    MtAir a;
    memset(&a, 0, sizeof(a));
    a.to = to;
    a.from = m->myNum;
    a.id = id;
    a.hopLimit = hops;
    a.hopStart = hops;
    a.wantAck = wantAck && to != MT_BROADCAST;               // (1.46) as Meshtastic: never asked for on the air of a broadcast
    if (!mtmChannelOn(m, ch)) ch = 0;
    m->sealCh = ch;                                          // (1.46)
    m->sealPki = pki;
    a.chHash = m->chHash[ch];
    a.relay = (uint8_t)(m->myNum & 0xff);
    a.nextHop = m->sealNextHop;                              // (1.44) 0 unless a route is used (role CLIENT)
    m->sealNextHop = 0;
    if (pki) {                                               // (1.39) locked for its addressee: channel hash 0
        const MtNodeRec* r = mtmNode(m, to);
        uint8_t key[32], plain[MT_FRAME_MAX];
        if (!r || !sharedFor(m, r, key, nowMs)) return 0;
        const int n = mtDataEncode(d, plain, sizeof(plain));
        if (n <= 0 || n + MT_PKI_OVERHEAD > (int)sizeof(a.body)) return 0;
        a.bodyLen = mtPkiSeal(key, a.from, a.id, rand32(m), plain, n, a.body);
        memset(key, 0, sizeof(key));
        if (a.bodyLen <= 0) return 0;
        a.chHash = 0;
        m->pkiSent++;
    } else if (!mtSeal(&m->chKey[ch], &a, d)) return 0;
    const int n = mtAirEncode(&a, frame, cap);
    if (n > 0) seenBefore(m, m->myNum, id);
    return n;
}

// ------------------------------------------------------------------ (1.44) role CLIENT: passing packets on
static uint8_t lastByte(uint32_t n) { return (uint8_t)(n & 0xffu); }
static uint32_t rd32(const uint8_t* p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

// Meshtastic's slot time for an SX126x (RadioInterface::computeSlotTimeMsec): 2.5 symbols of channel activity
// detection, then 0.2 + 0.4 + 7 ms of propagation, turnaround and processing. LongFast: 28 ms.
static uint32_t slotMs(const MtMesh* m) {
    float bw;
    int sf, cr;
    mtPresetParams(m->preset, false, &bw, &sf, &cr);
    return mtSlotMs(sf, bw);
}

// RadioInterface::getTxDelayMsecWeighted for a CLIENT: the window grows with the signal (map(snr, -20, 10, CWmin,
// CWmax), Arduino's integer map; kept inside CWmin..CWmax here), after 2 x CWmax slots left for routers.
static uint32_t relayDelayMs(MtMesh* m, float snr) {
    const long s = (long)snr;
    long cw = (s + 20) * (MT_CW_MAX - MT_CW_MIN) / 30 + MT_CW_MIN;
    if (cw < MT_CW_MIN) cw = MT_CW_MIN;
    if (cw > MT_CW_MAX) cw = MT_CW_MAX;
    const uint32_t slot = slotMs(m);
    return 2u * MT_CW_MAX * slot + (rand32(m) % (1u << cw)) * slot;
}

static MtHist* histFind(MtMesh* m, uint32_t from, uint32_t id) {
    for (auto& h : m->hist)
        if (h.used && h.from == from && h.id == id) return &h;
    return nullptr;
}

static MtHist* histAdd(MtMesh* m, uint32_t from, uint32_t id, uint32_t nowMs, bool opaque = false) {
    MtHist* h;
    if (opaque) {
        h = &m->hist[MT_HIST + m->histOpaqueAt];
        m->histOpaqueAt = (m->histOpaqueAt + 1) % MT_HIST_OPAQUE;
    } else {
        h = &m->hist[m->histAt];
        m->histAt = (m->histAt + 1) % MT_HIST;
    }
    memset(h, 0, sizeof(*h));
    h->used = true;
    h->from = from;
    h->id = id;
    h->ms = nowMs;
    return h;
}

// A node heard passing on this device's copy (or this device itself, at the front, as PacketHistory keeps it)
static void addRelayer(MtHist* h, uint8_t b, bool front) {
    if (!b) return;
    for (uint8_t x : h->relayedBy)
        if (x == b) return;
    if (front) {
        memmove(h->relayedBy + 1, h->relayedBy, sizeof(h->relayedBy) - 1);
        h->relayedBy[0] = b;
        return;
    }
    for (auto& x : h->relayedBy)
        if (!x) { x = b; return; }
}

static bool knownNode(MtMesh* m, uint32_t num) {
    const MtNodeRec* r = nodeFind(m, num);
    return r && r->hasUser;
}

// May a frame heard go out again? `readable`: a channel here reads it (Meshtastic's LOCAL_ONLY); otherwise only a private
// message from or to a node known here (NextHopRouter::relayOpaquePacket in that mode).
static bool relayable(MtMesh* m, const MtAir* a, bool readable) {
    if (!m->relayOn || a->from == m->myNum || a->to == m->myNum || a->from == 0 || a->id == 0 || a->hopLimit == 0 ||
        a->to == MT_NO_LORA)
        return false;
    if (a->nextHop != 0 && a->nextHop != lastByte(m->myNum)) return false;   // another node was asked to pass it on
    if (readable) return true;
    return a->chHash == 0 && a->to != MT_BROADCAST && (knownNode(m, a->from) || knownNode(m, a->to));
}

// NextHopRouter::getNextHop: the route kept to `to`, when it does not lead back where the packet came from and its byte
// names exactly one node heard directly; otherwise none (the packet floods).
static uint8_t routeFor(MtMesh* m, uint32_t to, uint8_t cameFrom) {
    if (!m->relayOn || to == MT_BROADCAST) return 0;
    const MtNodeRec* r = nodeFind(m, to);
    if (!r || !r->nextHop || r->nextHop == cameFrom) return 0;
    int k = 0;
    for (int i = 0; i < m->nNodes; i++)
        if (m->nodes[i].heard && m->nodes[i].hops == 0 && lastByte(m->nodes[i].num) == r->nextHop) k++;
    return k == 1 ? r->nextHop : 0;
}

// NextHopRouter::sniffReceived: an acknowledgement or answer. If the relay that brought it had passed on the packet it
// answers, and so had this device (or it came straight from its sender and this device alone had passed the packet
// on), that relay is the way to its sender: kept when its byte names a single node known here.
static void routeLearn(MtMesh* m, const MtAir* a, const MtData* d) {
    if (!m->relayOn || !d->requestId || a->from == 0 || a->from == m->myNum || !a->relay) return;
    const MtHist* h = histFind(m, a->to, d->requestId);
    if (!h) return;
    const uint8_t me = lastByte(m->myNum);
    bool already = false, we = false, other = false;
    for (uint8_t b : h->relayedBy) {
        if (!b) continue;
        if (b == a->relay) already = true;
        if (b == me) we = true;
        else other = true;
    }
    const bool direct = a->hopStart >= a->hopLimit && a->hopStart - a->hopLimit == 0;
    if (!((we && already) || (direct && we && !other))) return;
    int k = 0;
    for (int i = 0; i < m->nNodes; i++)
        if (lastByte(m->nodes[i].num) == a->relay) k++;
    MtNodeRec* r = nodeFind(m, a->from);
    if (k != 1 || !r || r->nextHop == a->relay) return;
    r->nextHop = a->relay;
    m->routesLearned++;
}

static MtRelay* rqFind(MtMesh* m, uint32_t from, uint32_t id) {
    for (auto& q : m->rq)
        if (q.used && q.from == from && q.id == id) return &q;
    return nullptr;
}

static void relayQueue(MtMesh* m, const uint8_t* f, int n, const MtAir* a, float snr, uint32_t nowMs, MtHist* h) {
    if (h->queued >= MT_RELAY_MAX || n < MT_HEADER || n > MT_FRAME_MAX) return;
    MtRelay* q = nullptr;
    for (auto& e : m->rq)
        if (!e.used) { q = &e; break; }
    if (!q) { m->relayDropped++; return; }
    q->used = true;
    q->from = a->from;
    q->id = a->id;
    q->hop = (uint8_t)(a->hopLimit - 1);
    q->nextHop = a->nextHop == lastByte(m->myNum) ? routeFor(m, a->to, a->relay) : 0;
    q->len = n;
    memcpy(q->f, f, (size_t)n);
    q->dueMs = nowMs + relayDelayMs(m, snr);
    h->queued++;
}

// A frame of another node heard (`readable`: a channel here reads it). FloodingRouter / NextHopRouter::shouldFilterReceived
// and perhapsRebroadcast, as a CLIENT does them.
static void relayHeard(MtMesh* m, const uint8_t* f, int n, const MtAir* a, float snr, uint32_t nowMs, bool readable) {
    if (!m->relayOn || a->id == 0 || a->from == m->myNum || a->from == 0) return;
    MtHist* h = histFind(m, a->from, a->id);
    if (!h) {                                                // the first copy
        h = histAdd(m, a->from, a->id, nowMs, !readable);
        h->nextHop = a->nextHop;
        h->highHop = a->hopLimit;
        if (relayable(m, a, readable)) relayQueue(m, f, n, a, snr, nowMs, h);
        return;
    }
    if (h->ourTxHop && (a->hopLimit == h->ourTxHop || a->hopLimit + 1 == h->ourTxHop)) addRelayer(h, a->relay, false);
    MtRelay* q = rqFind(m, a->from, a->id);
    if (a->hopLimit > h->highHop) {                          // more hops left than any copy so far
        h->highHop = a->hopLimit;
        if (q && relayable(m, a, readable)) {                // it replaces the copy waiting (a new wait, its hop count)
            q->used = false;
            h->queued--;
            relayQueue(m, f, n, a, snr, nowMs, h);
            return;
        }
    }
    if (q) {                                                 // another node sent it first: a CLIENT gives its copy up,
        if (h->nextHop != lastByte(m->myNum)) {              // unless this device was named the next hop
            q->used = false;
            m->relayCancelled++;
        }
        return;
    }
    // its sender sending it again itself (heard straight from it) after this device's copy went or was given up
    if (a->hopStart > 0 && a->hopStart == a->hopLimit && relayable(m, a, readable) && h->queued < MT_RELAY_MAX) {
        relayQueue(m, f, n, a, snr, nowMs, h);
        m->relayAgain++;
    }
}

// This device's own frame as it goes out: remembered, so the nodes passing it on (and the routes) can be learned.
static void noteSent(MtMesh* m, const uint8_t* f, int n, uint32_t nowMs) {
    if (!m->relayOn || n < MT_HEADER || rd32(f + 4) != m->myNum) return;
    const uint32_t id = rd32(f + 8);
    MtHist* h = histFind(m, m->myNum, id);
    if (!h) h = histAdd(m, m->myNum, id, nowMs);
    h->ourTxHop = (uint8_t)(f[12] & 7u);
    if (h->ourTxHop > h->highHop) h->highHop = h->ourTxHop;
    h->nextHop = f[14];
    addRelayer(h, lastByte(m->myNum), true);
}

static void relaySweep(MtMesh* m, uint32_t nowMs) {
    for (auto& q : m->rq)
        if (q.used && (!m->relayOn || (int32_t)(nowMs - q.dueMs) > (int32_t)MT_RELAY_HOLD_MS)) {
            q.used = false;
            m->relayDropped++;
        }
}

static MtRelay* relayDue(const MtMesh* m, uint32_t nowMs) {
    if (!m->relayOn) return nullptr;
    for (const auto& q : m->rq)
        if (q.used && (int32_t)(nowMs - q.dueMs) >= 0) return const_cast<MtRelay*>(&q);
    return nullptr;
}

uint32_t mtmRelayBudgetMs() { return 3600u * MT_RELAY_BUDGET_PERMILLE; }   // ms in an hour
uint32_t mtmRelayAirMs(MtMesh* m, uint32_t nowMs) { return mtDutyUsedMs(&m->relayAir, nowMs); }

static int relaySend(MtMesh* m, MtRelay* q, uint8_t* frame, int cap, uint32_t nowMs) {
    float bw;
    int sf, cr;
    mtPresetParams(m->preset, false, &bw, &sf, &cr);
    const uint32_t air = mtFrameAirMs(q->len, sf, bw, cr);
    q->used = false;
    if (m->quiet || q->len > cap || mtDutyUsedMs(&m->relayAir, nowMs) + air > mtmRelayBudgetMs()) {
        m->relayOverBudget++;
        return 0;
    }
    memcpy(frame, q->f, (size_t)q->len);
    frame[12] = (uint8_t)((frame[12] & ~7u) | (q->hop & 7u));   // one hop fewer (hop_start, want_ack, via_mqtt kept)
    frame[14] = q->nextHop;
    frame[15] = lastByte(m->myNum);                          // the relay: this device
    mtDutyAdd(&m->relayAir, nowMs, air);
    MtHist* h = histFind(m, q->from, q->id);
    if (!h) h = histAdd(m, q->from, q->id, nowMs);
    h->relays++;
    h->ourTxHop = q->hop;
    addRelayer(h, lastByte(m->myNum), true);
    m->relayed++;
    m->lastRelayFrom = q->from;
    return q->len;
}

void mtmSetRelay(MtMesh* m, bool on) {
    m->relayOn = on;
    m->me.role = on ? MT_ROLE_CLIENT : MT_ROLE_CLIENT_MUTE;
    if (on) return;
    memset(m->rq, 0, sizeof(m->rq));
    memset(m->hist, 0, sizeof(m->hist));
    m->histAt = m->histOpaqueAt = 0;
    for (int i = 0; i < m->nNodes; i++) m->nodes[i].nextHop = 0;
}

static void channelGone(MtMesh* m, int ch) {
    for (auto& t : m->tx) {
        if (!t.used || t.ch != ch) continue;
        if (t.pki) { t.ch = 0; continue; }                   // locked for its addressee: no channel key involved
        t.used = false;
        if (t.d.portnum == MT_PORT_ROUTING) continue;
        if (MtChat* c = chatById(m, t.id)) { c->state = MTC_FAILED; c->why = MTW_NONE; }
        if (t.fromPhone) { owe(m, t.id, appIdOf(&t), MTC_FAILED, MT_ROUTING_ERR_NO_CHANNEL); mtmPhoneRouting(m, appIdOf(&t), MT_ROUTING_ERR_NO_CHANNEL, 0); }
        m->storeGen++;
    }
}
// A text's (or another packet's) tries are over without an acknowledgement.
static void giveUp(MtMesh* m, MtTx* t, uint32_t nowMs, uint32_t unixNow) {
    MtChat* c = chatById(m, t->id);
    if (t->heard && t->to != MT_BROADCAST) {             // (1.45.3) heard passed on, no ack: stays "relayed"
        if (c) c->state = MTC_HEARD;
        doneAdd(m, t, MTC_HEARD);                        // its real ack still marks it delivered (MT_DONE_KEEP_MS)
        MtEvent* e = evAdd(m, MTE_RELAYED_END, nowMs, t->to, t->id);
        e->port = (uint8_t)t->d.portnum;
        e->tryNo = (uint8_t)t->tries;
        e->fromPhone = t->fromPhone;
        m->relayedEnded++;
        t->used = false;                                 // (the app was told "relayed" when it was first heard)
        return;
    }
    if (c) { c->state = MTC_FAILED; c->why = MTW_NO_ACK; }    // tried MT_TRIES times, nothing heard
    doneAdd(m, t, MTC_FAILED);                           // (1.45.2) a real ack may still come
    if (t->to != MT_BROADCAST) {
        MtEvent* e = evAdd(m, MTE_FAILED, nowMs, t->to, t->id);
        e->port = (uint8_t)t->d.portnum;
        e->tryNo = (uint8_t)t->tries;
        e->fromPhone = t->fromPhone;
    }
    if (t->fromPhone) {
        owe(m, t->id, appIdOf(t), MTC_FAILED, MT_ROUTING_ERR_MAX_RETRANSMIT);   // (1.47.1)
        mtmPhoneRouting(m, appIdOf(t), MT_ROUTING_ERR_MAX_RETRANSMIT, unixNow);
    }
    t->used = false;
}
static void expire(MtMesh* m, uint32_t nowMs, uint32_t unixNow) {
    if (unixNow) mtmWaypointsExpire(m, unixNow);
    relaySweep(m, nowMs);
    for (int i = 0; i < MT_TXQ; i++) {
        MtTx* t = &m->tx[i];
        if (t->used && t->keyWait && (int32_t)(nowMs - t->nextMs) >= 0) {   // (1.45.2) no key came: unlocked
            t->keyWait = t->keyAskDue = false;
            if (MtChat* c = chatById(m, t->id)) c->unlocked = true;
            m->sentUnlocked++;
            evAdd(m, MTE_UNLOCKED, nowMs, t->to, t->id);
        }
        if (!t->used || !t->wantAck || t->tries < mtmTriesOf(t) || (int32_t)(nowMs - t->nextMs) < 0) continue;
        if (t->d.portnum == MT_PORT_ROUTING) { t->used = false; continue; }   // (1.46) an ack never answered: nobody to tell
        giveUp(m, t, nowMs, unixNow);
    }
}

// (1.45.2) The oldest packet due. One node's messages go in order: a direct message waits while an older one to the same
// node is still being tried (or waits for its key), so their tries never pile up. `acksOnly`: acknowledgements only.
static bool orderedTx(const MtTx* t) { return t->to != MT_BROADCAST && t->wantAck && t->d.portnum != MT_PORT_ROUTING; }
static MtTx* txDueEntry(const MtMesh* m, uint32_t nowMs, bool acksOnly = false) {
    const MtTx* best = nullptr;
    for (int i = 0; i < MT_TXQ; i++) {
        const MtTx* t = &m->tx[i];
        if (!t->used || t->tries >= (t->wantAck ? mtmTriesOf(t) : 1) || (int32_t)(nowMs - t->nextMs) < 0) continue;
        if (acksOnly && t->d.portnum != MT_PORT_ROUTING) continue;
        bool behind = false;
        if (orderedTx(t) && t->tries == 0)
            for (int k = 0; k < MT_TXQ && !behind; k++) {
                const MtTx* o = &m->tx[k];
                behind = o != t && o->used && orderedTx(o) && !mtmTxLate(o) && o->to == t->to &&   // (1.46.1: not behind late tries)
                         (int32_t)(o->seq - t->seq) < 0;
            }
        if (behind) continue;
        if (!best || (int32_t)(t->seq - best->seq) < 0) best = t;
    }
    return const_cast<MtTx*>(best);
}
// (1.45.2) A held text whose addressee's card is still to be asked for
static MtTx* keyAskEntry(const MtMesh* m) {
    for (int i = 0; i < MT_TXQ; i++)
        if (m->tx[i].used && m->tx[i].keyAskDue) return const_cast<MtTx*>(&m->tx[i]);
    return nullptr;
}
int mtmAckWaitMs(const MtMesh* m, uint32_t nowMs) {
    int best = -1;
    for (const auto& t : m->tx) {
        if (!t.used || (t.tries != 0 && !t.hurry) || t.d.portnum != MT_PORT_ROUTING) continue;
        const int32_t w = (int32_t)(t.nextMs - nowMs);
        if (best < 0 || w < best) best = w > 0 ? (int)w : 0;
    }
    return best;
}
bool mtmAckDue(const MtMesh* m, uint32_t nowMs) { return txDueEntry(m, nowMs, true) != nullptr; }

// (1.43) This device's telemetry due: which kind (MT_TELE_DEVICE, MT_TELE_ENV) or MT_TELE_NONE. As Meshtastic's
// DeviceTelemetry: only while the channel is less than MT_TELE_POLITE_UTIL busy and (its air-utilisation gate) not
// quiet, which the caller sets at half the hour's duty share.
// (1.46) Neighbour info: the nodes heard directly in the last two intervals, with how well. 0: nobody.
static int neighEncode(const MtMesh* m, uint32_t nowMs, uint8_t* out, int cap) {
    const uint32_t every = m->app.neighS ? m->app.neighS : MT_NEIGH_S;
    PbW w;
    pbInit(&w, out, cap);
    pbU32(&w, 1, m->myNum);
    pbU32(&w, 2, m->myNum);
    pbU32(&w, 3, every);
    int told = 0;
    uint64_t done = 0;                                       // (MT_NODES bits)
    static_assert(MT_NODES <= 64, "a bit a node");
    while (told < MT_NEIGHBOURS) {                           // the last heard first
        int best = -1;
        for (int i = 0; i < m->nNodes; i++) {
            const MtNodeRec& x = m->nodes[i];
            if ((done >> i & 1u) || !x.heard || x.hops != 0 || x.viaMqtt || (nowMs - x.heardMs) / 1000u > every * 2) continue;
            if (best < 0 || nowMs - x.heardMs < nowMs - m->nodes[best].heardMs) best = i;
        }
        if (best < 0) break;
        done |= 1ull << best;
        const MtNodeRec& r = m->nodes[best];
        const int s = pbBegin(&w, 4);
        pbU32(&w, 1, r.num);
        pbFloat(&w, 2, r.snr);
        pbEnd(&w, s);
        told++;
    }
    return told && w.ok ? w.n : 0;
}
static bool onPublicChannel(const MtMesh* m) {               // the primary with its usual name and key, on its usual slot
    const MtChannel& c = m->chans.ch[0];
    return c.pskLen == 1 && c.psk[0] == 1 && !m->channelNum && (!c.name[0] || !strcmp(c.name, m->presetName));
}
static bool neighDue(const MtMesh* m, uint32_t nowMs) {
    return m->app.neigh && m->app.neighAir && !m->quiet && (int32_t)(nowMs - m->neighDueMs) >= 0 && !onPublicChannel(m) &&
           mtmChannelUtil(const_cast<MtMesh*>(m), nowMs) <= (float)MT_POLITE_POS_UTIL;
}
bool mtmPhoneNeighbours(MtMesh* m, uint32_t nowMs, uint32_t unixNow, uint32_t reqId) {
    if (!m->app.neigh) return false;
    MT_WORK(MtPhonePacket, p);
    memset(&p, 0, sizeof(p));
    p.d.len = neighEncode(m, nowMs, p.d.payload, sizeof(p.d.payload));
    if (p.d.len <= 0) return false;
    p.from = m->myNum;
    p.to = reqId ? m->myNum : MT_BROADCAST;
    p.id = newId(m);
    p.rxTime = unixNow;
    p.d.portnum = MT_PORT_NEIGHBORINFO;
    p.d.requestId = reqId;
    mtmPhonePush(m, &p);
    return true;
}

static int teleDue(MtMesh* m, uint32_t nowMs) {
    if (m->quiet) return MT_TELE_NONE;
    const bool dev = m->teleDev && m->hasDevStats && (int32_t)(nowMs - m->teleDevDueMs) >= 0;
    const bool env = m->teleEnv && m->env.kind == MT_TELE_ENV && (int32_t)(nowMs - m->teleEnvDueMs) >= 0;
    if (!dev && !env) return MT_TELE_NONE;
    if (mtmChannelUtil(m, nowMs) >= MT_TELE_POLITE_UTIL) return MT_TELE_NONE;
    return dev ? MT_TELE_DEVICE : MT_TELE_ENV;
}

// This device's telemetry of one kind, as it goes on the air.
static int teleEncode(MtMesh* m, int kind, uint32_t nowMs, uint32_t unixNow, uint8_t* out, int cap) {
    MtTelemetry t;
    if (kind == MT_TELE_ENV) t = m->env;
    else {
        memset(&t, 0, sizeof(t));
        t.kind = MT_TELE_DEVICE;
        t.hasBattery = t.hasUptime = t.hasChUtil = t.hasAirTx = true;
        t.battery = m->devStats.battery;
        t.uptime = m->devStats.uptimeS;
        t.hasVoltage = m->devStats.voltageMv != 0;
        t.voltage = (float)m->devStats.voltageMv / 1000.0f;
        t.chUtil = mtmChannelUtil(m, nowMs);
        t.airTx = mtmAirUtilTx(m, nowMs);
    }
    t.time = unixNow;
    return mtTelemetryEncode(&t, out, cap);
}

// (1.46) An acknowledgement queued and not sent yet (it waits 0-7 slots): nothing else goes first. Seen on tools/mt_bench:
// this device's card went ahead of it, and the ack left 0.9 s later.
static bool ackFirst(const MtMesh* m) {
    for (const auto& t : m->tx)
        if (t.used && (t.tries == 0 || t.hurry) && t.d.portnum == MT_PORT_ROUTING) return true;
    return false;
}
static bool neighDue(const MtMesh* m, uint32_t nowMs);
bool mtmTextWaits(const MtMesh* m, bool quickOnly) {         // (1.46)
    for (const auto& t : m->tx) if (t.used && t.d.portnum == MT_PORT_TEXT && !(quickOnly && mtmTxLate(&t))) return true;
    return false;
}
bool mtmTxSoon(const MtMesh* m, uint32_t nowMs, uint32_t withinMs) { return txDueEntry(m, nowMs + withinMs) != nullptr; }   // (1.47.1)
bool mtmTxDue(const MtMesh* m, uint32_t nowMs) {
    if (ackFirst(m)) return txDueEntry(m, nowMs, true) != nullptr;
    if (m->everSent && nowMs - m->lastTxMs < MT_GAP_MS) return mtmAckDue(m, nowMs);   // (1.45.2) an ack goes at once
    if (txDueEntry(m, nowMs) || keyAskEntry(m)) return true;
    if (relayDue(m, nowMs)) return true;                     // (1.44)
    if (m->nodeinfoReplyDue || m->askDue || m->keySendDue || (!m->quiet && m->nodeinfoCh2Due)) return true;   // (1.46: quiet as in mtmNextTx)
    if (m->posReplyDue && m->shareFix && m->hasFix && mtmPosBits(m, m->posReplyCh)) return true;
    if (cardDue(m, nowMs)) return true;
    if (m->teleReplyDue || teleDue(const_cast<MtMesh*>(m), nowMs)) return true;
    return posDue(m, nowMs) || neighDue(m, nowMs);
}

void mtmTick(MtMesh* m, uint32_t nowMs) {
    m->tickMs = nowMs;
    pathTick(m, nowMs);                                      // (1.49)
    // (1.43) the same for telemetry: a deadline passed is held at now (still due), never left to wrap
    if ((int32_t)(nowMs - m->teleDevDueMs) > 0) m->teleDevDueMs = nowMs;
    if ((int32_t)(nowMs - m->teleEnvDueMs) > 0) m->teleEnvDueMs = nowMs;
    // nothing can be sent: the position's deadline is held at now, so it goes as soon as it can (as before) and never
    // sits 24.8 days or more in the past, where the signed test would read it as far in the future
    if (!sharesNow(m) && (int32_t)(nowMs - m->posDueMs) > 0) m->posDueMs = nowMs;
}

// ------------------------------------------------------------------ (1.45.1) asking a node for its name
int mtmAsksLastHour(const MtMesh* m, uint32_t nowMs) {
    int n = 0;
    for (int i = 0; i < MT_ASK_PER_HOUR; i++)
        if (m->askHourMs[i] && nowMs - m->askHourMs[i] < 3600000u) n++;
    return n;
}
// Queues "who are you?" to num with the hop limit hops, within the limits. True when queued.
static bool askQueue(MtMesh* m, uint32_t num, uint8_t hops, uint8_t why, uint32_t nowMs) {
    if (m->askDue || num == m->myNum || num == MT_BROADCAST) return false;
    if (why == MT_ASK_DIRECT && m->quiet) return false;           // half the hour's airtime used: only what was asked for
    if (m->everAsked && nowMs - m->lastAskMs < MT_ASK_GAP_MS) return false;
    if (mtmAsksLastHour(m, nowMs) >= MT_ASK_PER_HOUR) return false;
    int slot = 0;                                                // the node's own entry, a free one, or the oldest
    for (int i = 0; i < MT_ASKED_N; i++) {
        if (m->askedNum[i] == num) {
            if (nowMs - m->askedMs[i] < MT_ASK_AGAIN_MS) return false;   // once a day
            slot = i;
            break;
        }
        if (m->askedNum[slot] != 0 && (m->askedNum[i] == 0 || nowMs - m->askedMs[i] > nowMs - m->askedMs[slot])) slot = i;
    }
    m->askedNum[slot] = num;
    m->askedMs[slot] = nowMs;
    int h = 0;                                                   // the oldest of the hour's times makes room
    for (int i = 1; i < MT_ASK_PER_HOUR; i++)
        if (m->askHourMs[i] == 0 || (m->askHourMs[h] != 0 && nowMs - m->askHourMs[i] > nowMs - m->askHourMs[h])) h = i;
    m->askHourMs[h] = nowMs ? nowMs : 1;
    m->askDue = true;
    m->askTo = num;
    m->askHops = hops;
    m->askWhy = why;
    m->everAsked = true;
    m->lastAskMs = nowMs;
    m->asksSent++;
    return true;
}
bool mtmAskName(MtMesh* m, uint32_t num, uint32_t nowMs, uint8_t why) {
    const MtNodeRec* r = nodeFind(m, num);
    if (!r || r->hasUser || r->hops < 0) return false;          // a name already, or its distance not known: not asked
    return askQueue(m, num, (uint8_t)r->hops, why, nowMs);
}

int mtmNextTx(MtMesh* m, uint32_t nowMs, uint32_t unixNow, uint8_t* frame, int cap) {
    expire(m, nowMs, unixNow);
    const bool gap = ackFirst(m) || (m->everSent && nowMs - m->lastTxMs < MT_GAP_MS);   // (1.45.2) only an acknowledgement
    int n = 0;
    bool firstSend = false;                                  // (1.45.2) a packet of this device started (not a retry, not a relay)
    const MtTx* sent = nullptr;
    MtTx* kq = gap ? nullptr : keyAskEntry(m);
    if (MtTx* t = gap ? txDueEntry(m, nowMs, true) : kq ? nullptr : txDueEntry(m, nowMs)) {
        firstSend = t->tries == 0;
        sent = t;
        // (1.44) a direct message with a route: through it, but for the last try, which floods and forgets the route;
        // (1.45.3) kept when a copy was heard passed on (the way out works; the tries now go on after that)
        if (m->relayOn && t->to != MT_BROADCAST && t->wantAck && t->d.portnum != MT_PORT_ROUTING) {
            if (t->tries + 1 < MT_TRIES) m->sealNextHop = routeFor(m, t->to, 0);
            else if (MtNodeRec* r = t->heard ? nullptr : nodeFind(m, t->to))
                if (r->nextHop) { r->nextHop = 0; m->routesDropped++; }
        }
        const uint8_t way = m->sealNextHop;
        // (1.47.1) a new packet id for this try, or the text's own (see MT_DM_AGAIN_FROM); the mark only where it fits
        uint32_t air = t->id;
        const bool room = t->pki && t->d.portnum == MT_PORT_TEXT && dataSize(&t->d) + MT_AGAIN_BYTES + MT_PKI_OVERHEAD <= MT_FRAME_MAX - MT_HEADER;
        const MtNodeRec* peer = room ? nodeFind(m, t->to) : nullptr;
        if (t->d.portnum == MT_PORT_ROUTING ? t->tries > 0 : t->wantAck && t->tries + 1 >= MT_AGAIN_FROM && t->tries > 0 && peer && peer->again) {
            air = newId(m);
            t->airId2 = t->airId;
            t->airId = air;
        }
        t->marked = m->sealMark = room;
        m->sealAgain = room && air != t->id ? t->id : 0;
        n = seal(m, t->to, air, t->wantAck, t->hopLimit, &t->d, frame, cap, t->ch, t->pki, nowMs);
        t->tries++;
        t->hurry = false;
        t->lastTryMs = nowMs;
        if (t->id == m->path.id && t->d.portnum == MT_PORT_TRACEROUTE) { m->path.sent = true; m->path.ms = nowMs; }   // (1.49)
        if (n > 0 && t->to != MT_BROADCAST) {
            MtEvent* e = evAdd(m, MTE_TX, nowMs, t->to, t->id);
            e->via = way;                                    // (1.46.1) the relay named, 0: none
            e->port = (uint8_t)t->d.portnum;
            e->tryNo = (uint8_t)t->tries;
            e->ch = t->ch;
            e->pki = t->pki;
            e->fromPhone = t->fromPhone;
            // (1.47.1) a text sent again: ref the id this packet went under; an acknowledgement is only its packet
            if (t->d.portnum == MT_PORT_ROUTING) e->id = air;
            e->ref = t->d.portnum == MT_PORT_ROUTING ? t->d.requestId : air != t->id ? air : 0;
        }
        MtChat* c = chatById(m, t->id);
        if (!t->wantAck) {
            if (c) c->state = MTC_SENT;
            t->used = false;
        } else {
            if (c && c->state == MTC_SENDING) c->state = MTC_SENT;
            const int b = n > 0 ? n : MT_FRAME_MAX;            // (1.45.3) direct: longer, with a random part; else Meshtastic's
            t->jitter = (uint16_t)(MT_TRY_JITTER_MS ? rand32(m) % (MT_TRY_JITTER_MS + 1) : 0);
            t->nextMs = nowMs + mtmRetryMs(m, b, nowMs) +
                        (t->to == MT_BROADCAST ? 0 : t->d.portnum == MT_PORT_ROUTING ? t->jitter : MT_TRY_EXTRA_MS + t->jitter);
            if (mtmTxLate(t) && t->tries < mtmTriesOf(t)) t->nextMs = nowMs + MT_LATE_MS[t->tries - MT_TRIES] + t->jitter;   // (1.46.1)
        }
    } else if (gap) {
        return 0;
    } else if (kq) {                                         // (1.45.2) the key a held text waits for: this device's card
        kq->keyAskDue = false;                               // (with its key) to the node, asking for the node's
        MtData d;
        memset(&d, 0, sizeof(d));
        d.portnum = MT_PORT_NODEINFO;
        d.len = mtUserEncode(&m->me, d.payload, sizeof(d.payload));
        d.wantResponse = true;
        const uint8_t ch = mtmChannelOn(m, kq->ch) ? kq->ch : 0;
        const uint32_t id = newId(m);
        n = seal(m, kq->to, id, false, m->hops, &d, frame, cap, ch);
        firstSend = true;
        if (n > 0) {
            MtEvent* e = evAdd(m, MTE_TX, nowMs, kq->to, id);
            e->port = MT_PORT_NODEINFO;
            e->tryNo = 1;
            e->ch = ch;
            e->err = 1;                                      // (for the log: asking for its key)
        }
    } else if (MtRelay* q = relayDue(m, nowMs)) {            // (1.44) after this device's texts and acknowledgements
        n = relaySend(m, q, frame, cap, nowMs);
    } else if (m->nodeinfoReplyDue || m->askDue || m->keySendDue || (!m->quiet && m->nodeinfoCh2Due) ||
               cardDue(m, nowMs)) {
        firstSend = true;
        bool askNow = false;                                 // (1.45.1) this card is an ask
        MtData d;
        memset(&d, 0, sizeof(d));
        d.portnum = MT_PORT_NODEINFO;
        d.len = mtUserEncode(&m->me, d.payload, sizeof(d.payload));
        uint32_t to = MT_BROADCAST;
        uint8_t ch = 0;
        if (m->keySendDue) { to = m->keySendTo; ch = m->keySendCh; m->keySendDue = false; }   // (1.39) it lacked this key
        else if (m->nodeinfoReplyDue) {
            to = m->nodeinfoReplyTo;
            ch = m->nodeinfoReplyCh;
            m->nodeinfoReplyDue = false;
            m->lastNodeinfoReplyMs = nowMs;
            d.requestId = m->nodeinfoReplyId;                // (1.46) as Meshtastic: the asking app can match it
        } else if (m->askDue) {                              // (1.36.1) "who are you?"
            to = m->askTo;
            ch = dmChannel(m, to, 0);
            m->askDue = false;
            d.wantResponse = true;
            askNow = true;
            // (1.45.1) the limits count from when it leaves, not when queued; and it goes no further than the node
            // is now (a node forgotten meanwhile, or whose distance is no longer known, is not asked after all)
            for (int i = 0; i < MT_ASK_PER_HOUR; i++)
                if (m->askHourMs[i] == m->lastAskMs) { m->askHourMs[i] = nowMs ? nowMs : 1; break; }
            for (int i = 0; i < MT_ASKED_N; i++)
                if (m->askedNum[i] == to) m->askedMs[i] = nowMs;
            m->lastAskMs = nowMs;
            const MtNodeRec* ar = nodeFind(m, to);
            if (!ar || ar->hops < 0 || ar->hasUser) return mtmNextTx(m, nowMs, unixNow, frame, cap);   // dropped
            if (ar->hops < m->askHops) m->askHops = (uint8_t)ar->hops;
        } else if (m->nodeinfoCh2Due) {                      // (1.39) the same card on the second channel: its nodes learn
            m->nodeinfoCh2Due = false;                       // this device's name and key too
            ch = 1;
        } else {
            m->nodeinfoDueMs = nowMs + m->nodeinfoEveryMs;
            m->nodeinfoCh2Due = mtmChannelOn(m, 1);
        }
        if (!mtmChannelOn(m, ch)) ch = 0;
        const uint32_t id = newId(m);
        // (1.45.1) an ask goes no further than the node is (0 hops: heard directly)
        n = seal(m, to, id, false, askNow ? (m->askHops < m->hops ? m->askHops : m->hops) : m->hops, &d, frame, cap, ch);
        if (n > 0 && to != MT_BROADCAST) {
            MtEvent* e = evAdd(m, MTE_TX, nowMs, to, id);
            e->port = MT_PORT_NODEINFO;
            e->tryNo = 1;
            e->ch = ch;
            if (askNow) {                                    // for the log: why, the hop limit, the asks this hour
                e->ref = (uint32_t)m->askWhy | ((uint32_t)(m->askHops < m->hops ? m->askHops : m->hops) << 8);
                e->err = (uint32_t)mtmAsksLastHour(m, nowMs);
            }
        }
    } else if (m->posReplyDue && m->shareFix && m->hasFix && mtmPosBits(m, m->posReplyCh)) {    // (1.41) the answer to "where are you"
        firstSend = true;
        m->posReplyDue = false;
        m->lastPosReplyMs = nowMs;
        m->everPosReplied = true;
        MtPosition p;
        memset(&p, 0, sizeof(p));
        p.hasLat = p.hasLon = true;
        const uint32_t bits = mtmPosBits(m, m->posReplyCh);
        p.latI = roundPos(m->fixLatI, bits);
        p.lonI = roundPos(m->fixLonI, bits);
        p.time = unixNow;
        p.precisionBits = bits;
        MtData d;
        memset(&d, 0, sizeof(d));
        d.portnum = MT_PORT_POSITION;
        d.requestId = m->posReplyId;
        d.len = mtPositionEncode(&p, d.payload, sizeof(d.payload));
        const uint8_t ch = mtmChannelOn(m, m->posReplyCh) ? m->posReplyCh : 0;
        n = seal(m, m->posReplyTo, newId(m), false, m->posReplyHops, &d, frame, cap, ch);
    } else if (posDue(m, nowMs)) {
        firstSend = true;
        m->posSentLatI = m->fixLatI;                         // (1.46)
        m->posSentLonI = m->fixLonI;
        m->posSentMs = nowMs ? nowMs : 1;
        MtPosition p;
        memset(&p, 0, sizeof(p));
        p.hasLat = p.hasLon = true;
        const uint32_t bits = mtmPosBits(m, 0);
        p.latI = roundPos(m->fixLatI, bits);
        p.lonI = roundPos(m->fixLonI, bits);
        p.time = unixNow;
        p.precisionBits = bits;
        MtData d;
        memset(&d, 0, sizeof(d));
        d.portnum = MT_PORT_POSITION;
        d.len = mtPositionEncode(&p, d.payload, sizeof(d.payload));
        m->posDueMs = nowMs + m->posEveryMs;
        n = seal(m, MT_BROADCAST, newId(m), false, m->hops, &d, frame, cap);
    } else if (m->teleReplyDue) {                            // (1.43) the answer to "send me your telemetry"
        firstSend = true;
        m->teleReplyDue = false;
        m->lastTeleReplyMs = nowMs;
        m->everTeleReplied = true;
        MtData d;
        memset(&d, 0, sizeof(d));
        d.portnum = MT_PORT_TELEMETRY;
        d.requestId = m->teleReplyId;
        d.len = teleEncode(m, m->teleReplyKind, nowMs, unixNow, d.payload, sizeof(d.payload));
        const uint8_t ch = mtmChannelOn(m, m->teleReplyCh) ? m->teleReplyCh : 0;
        if (d.len > 0) n = seal(m, m->teleReplyTo, newId(m), false, m->teleReplyHops, &d, frame, cap, ch);
        if (n > 0) m->teleSent++;
    } else if (const int kind = teleDue(m, nowMs)) {         // (1.43) this device's telemetry, on the primary channel
        firstSend = true;
        if (kind == MT_TELE_DEVICE) m->teleDevDueMs = nowMs + m->teleEveryMs;
        else m->teleEnvDueMs = nowMs + m->teleEveryMs;
        MtData d;
        memset(&d, 0, sizeof(d));
        d.portnum = MT_PORT_TELEMETRY;
        d.len = teleEncode(m, kind, nowMs, unixNow, d.payload, sizeof(d.payload));
        if (d.len > 0) n = seal(m, MT_BROADCAST, newId(m), false, m->hops, &d, frame, cap);
        if (n > 0) m->teleSent++;
    }
    else if (neighDue(m, nowMs)) {                           // (1.46)
        firstSend = true;
        m->neighDueMs = nowMs + (m->app.neighS ? m->app.neighS : MT_NEIGH_S) * 1000u;
        MtData d;
        memset(&d, 0, sizeof(d));
        d.portnum = MT_PORT_NEIGHBORINFO;
        d.len = neighEncode(m, nowMs, d.payload, sizeof(d.payload));
        if (d.len > 0) n = seal(m, MT_BROADCAST, newId(m), false, m->hops, &d, frame, cap);
    }
    // (1.46) what this device starts goes to the server too, if the app switched that on (a later try is the same packet)
    if (n > 0 && firstSend && rd32(frame + 4) == m->myNum) mtmMqttUp(m, frame, n, m->sealCh, m->sealPki, 0, 0, unixNow);
    if (n > 0 && firstSend) pushBack(m, frameAirMs(m, n), sent);   // (1.45.2) as ReliableRouter::send
    if (n > 0) noteSent(m, frame, n, nowMs);                 // (1.44) its own: remembered while role CLIENT is on
    if (n > 0) {
        m->lastTxMs = nowMs;
        m->everSent = true;
        m->sentFrames++;
    }
    return n;
}

// ------------------------------------------------------------------ receiving
// (1.41) The hop limit of an answer, as Meshtastic gives one: the hops the request used and 2 more for a way back that
// may differ, at most this device's hop limit; a request that used more than that gets as many as it used.
// Hops a packet took, as Meshtastic's getHopsAway (NodeDB.cpp, 2.8.3): a hop_start of 0 is known only when the packet
// carries the flags field (firmware 2.5 on always sends it); -1 = not known.
static int hopsAway(const MtAir* a, bool hasBitfield) {
    if (a->hopStart == 0 && !hasBitfield) return -1;
    if (a->hopStart < a->hopLimit) return -1;
    return a->hopStart - a->hopLimit;
}
static uint8_t replyHops(const MtMesh* m, const MtAir* a, bool hasBitfield) {
    const int used = hopsAway(a, hasBitfield);
    if (used >= 0) {
        if (used > m->hops) return (uint8_t)used;
        if (a->hopStart == 0) return 0;                      // it asked for no hops: the answer goes direct too
        if (used + 2 < m->hops) return (uint8_t)(used + 2);
    }
    return m->hops;
}
static void toPhone(MtMesh* m, const MtAir* a, const MtData* d, int rssi, float snr, uint32_t unixNow, uint8_t ch, bool pki,
                    bool sigOk = false) {
    if (a->to != MT_BROADCAST && a->to != m->myNum) return;
    MtPhonePacket p;
    memset(&p, 0, sizeof(p));
    p.ch = ch;
    p.pki = pki;
    p.from = a->from;
    p.to = a->to;
    p.id = a->id;
    p.rxTime = unixNow;
    p.snr = snr;
    p.rssi = rssi;
    p.hopLimit = a->hopLimit;
    p.hopStart = a->hopStart;
    p.wantAck = a->wantAck;
    p.viaMqtt = a->viaMqtt;                                  // (1.46)
    p.nextHop = a->nextHop;
    p.relay = a->relay;
    p.sigOk = sigOk;
    p.d = *d;
    if (p.d.replyId)                                         // (1.46) an answer to a text whose id changed: the app's own id
        for (const auto& k : m->done) if (k.used && k.id == p.d.replyId) p.d.replyId = k.appId;
    mtmPhonePush(m, &p);
}

// An acknowledgement for a direct message to this device that asked for one (or, with `err`, a refusal), on the
// channel the node was last heard on (1.39).
// (1.46) `hops`: how far it may travel (answerHops); `again`: it wants an acknowledgement itself (a direct text's).
static uint8_t answerHops(const MtMesh* m, const MtAir* a, bool modern) {   // Meshtastic's rule: the hops it took to get here and two more
    if (a->hopStart < a->hopLimit) return m->hops;
    if (a->hopStart == 0) return modern ? 0 : m->hops;       // sent for direct neighbours only (firmware before 2.3: not known)
    const int used = a->hopStart - a->hopLimit;
    return (uint8_t)(used > m->hops ? used : used + 2 < m->hops ? used + 2 : m->hops);
}
static void ackTo(MtMesh* m, uint32_t to, uint32_t requestId, uint32_t nowMs, uint8_t ch, uint32_t err, uint8_t hops, bool again) {
    if (m->mqttIn) {                                         // (1.46) it came from the MQTT server: acknowledged the way it
        if (err) return;                                     // came (if uplink is on), never over the air
        MT_WORK(MtData, d);
        MT_WORK(uint8_t[MT_FRAME_MAX], frame);
        memset(&d, 0, sizeof(d));
        d.portnum = MT_PORT_ROUTING;
        d.requestId = requestId;
        PbW w;
        pbInit(&w, d.payload, sizeof(d.payload));
        pbU32(&w, 3, 0, true);
        d.len = w.n;
        const int n = seal(m, to, newId(m), false, hops, &d, frame, sizeof(frame), mtmChannelOn(m, ch) ? ch : 0);
        if (n > 0) mtmMqttUp(m, frame, n, m->sealCh, false, 0, 0, 0);
        return;
    }
    for (int i = 0; i < MT_TXQ; i++) {
        MtTx* t = &m->tx[i];
        if (!t->used || t->to != to || t->d.portnum != MT_PORT_ROUTING || t->d.requestId != requestId) continue;
        if (t->tries == 0) return;                           // (1.39) already waiting to go: once is enough
        // (1.46) gone out and not answered, and the message came again: the same packet goes again now (unless it just did)
        if (nowMs - t->lastTryMs < MT_REACK_GAP_MS) { evAdd(m, MTE_ACK_SKIPPED, nowMs, to, requestId); return; }
        t->nextMs = nowMs + mtmAckDelayMs(m, nowMs);
        t->hurry = true;
        if (t->tries >= mtmTriesOf(t)) t->tries = mtmTriesOf(t) - 1;
        for (auto& k : m->acked) if (k.from == to && k.id == requestId) k.ms = nowMs;
        MtEvent* e = evAdd(m, MTE_ACK_DUE, t->nextMs, to, t->id);
        e->rssi = (int16_t)(t->nextMs - nowMs);                  // (1.46.1) the wait drawn
        e->ref = requestId;
        e->err = err;
        e->ch = t->ch;
        return;
    }
    MtTx* t = txAdd(m);
    if (!t) return;
    m->acked[m->ackedAt].from = to;                          // (1.39) remembered against copies (MT_REACK_GAP_MS)
    m->acked[m->ackedAt].id = requestId;
    m->acked[m->ackedAt].ms = nowMs;
    m->ackedAt = (m->ackedAt + 1) % 4;
    t->to = to;
    t->id = newId(m);
    t->hopLimit = hops;
    t->wantAck = again;
    t->nextMs = nowMs + mtmAckDelayMs(m, nowMs);              // (1.45.2) as Meshtastic: at once, 0-7 slots
    t->ch = mtmChannelOn(m, ch) ? ch : 0;
    t->d.portnum = MT_PORT_ROUTING;
    PbW w;
    pbInit(&w, t->d.payload, sizeof(t->d.payload));
    pbU32(&w, 3, err, true);
    if (again && m->rxMark) pbU32(&w, MT_AGAIN_FIELD, 1);     // (1.47.1) answered in kind: only a node that knows the mark is given it
    t->d.len = w.n;
    t->d.requestId = requestId;
    MtEvent* e = evAdd(m, MTE_ACK_DUE, t->nextMs, to, t->id);
    e->rssi = (int16_t)(t->nextMs - nowMs);                  // (1.46.1) the wait drawn
    e->ref = requestId;
    e->err = err;
    e->ch = t->ch;
}

// (1.45.2) What a refusal of a direct message means. Error 6 (NO_CHANNEL) from Meshtastic 2.7 / 2.8 to a private message:
// its radio holds a key for this node and could not open it with it (an old key: it keeps the first key it heard and
// drops a name card with another, so it must remove this node and add it again); or this device holds an old key of
// that node's (keyClash: a card with another key was heard). To an unlocked one: it refuses unlocked direct texts.
static uint8_t refusedWhy(const MtMesh* m, uint32_t to, bool pki, uint32_t err) {
    (void)m;
    (void)to;
    if (err == MT_ROUTING_ERR_NO_CHANNEL) return pki ? MTW_OLD_KEY : MTW_WANTS_PRIVATE;
    return MTW_REFUSED;
}
static void refusedNotice(MtMesh* m, uint32_t to, uint32_t appId, bool pki, uint32_t err, uint32_t unixNow) {
    if (err != MT_ROUTING_ERR_NO_CHANNEL) return;
    char name[48], msg[224];
    mtmNodeName(m, to, name, sizeof(name));
    const MtNodeRec* r = mtmNode(m, to);
    if (pki && r && r->keyClash)
        snprintf(msg, sizeof(msg), "%s refused a private message: it has a new key, and this radio still holds its old one. "
                 "Remove it from the node list and let it be heard again.", name);
    else if (pki)
        snprintf(msg, sizeof(msg), "%s refused a private message: its radio holds an old key for this node. Remove "
                 "this node there and add it again (its new name card then brings the right key).", name);
    else
        snprintf(msg, sizeof(msg), "%s refused an unlocked direct message: it takes private messages only, and its key "
                 "is not known here yet. Wait for its name card, then send again.", name);
    mtmPhoneNotice(m, appId, msg, unixNow);
}

// One of this device's packets, heard passed on by a node.
static MtRx ownHeard(MtMesh* m, const MtAir* a, uint32_t unixNow, uint32_t nowMs, int rssi, float snr) {
    if (m->relayOn) {                                        // (1.44) a node that heard this device's copy, passing it on
        MtHist* h = histFind(m, m->myNum, a->id);
        if (h && h->ourTxHop && (a->hopLimit == h->ourTxHop || a->hopLimit + 1 == h->ourTxHop)) addRelayer(h, a->relay, false);
    }
    MtTx* t = txById(m, a->id);
    if (t && t->tries > 0 && t->to != MT_BROADCAST) {        // (1.39.1) for the log: a relay's copy can land in the ack's window
        MtEvent* e = evAdd(m, MTE_OWN_HEARD, nowMs, a->relay, t->d.portnum == MT_PORT_ROUTING ? a->id : t->id);   // (1.47.1: a text's own id)
        e->tryNo = (uint8_t)t->tries;
        e->ref = a->hopStart >= a->hopLimit ? (uint32_t)(a->hopStart - a->hopLimit) : 0;
        e->rssi = (int16_t)rssi;
        e->snr = (int8_t)lroundf(snr);
    }
    if (t && t->tries > 0 && t->to == MT_BROADCAST) txDone(m, t, true, unixNow);
    else if (t && t->tries > 0 && t->wantAck && t->d.portnum != MT_PORT_ROUTING) {
        // A direct message passed on by a relay. Shown "relayed"; the app hears it as Meshtastic tells it (a routing
        // packet from this device to itself: "relayed, not confirmed by recipient"), once. (1.45.3) Unlike Meshtastic
        // 2.7.26 (an implicit acknowledgement: no more tries), the tries go on until the real acknowledgement comes,
        // the next one at least MT_RELAYED_WAIT_MS after the last (see MT_TRIES).
        if (!t->heard) {
            t->heard = true;
            MtChat* c = chatById(m, t->id);
            if (c && (c->state == MTC_SENT || c->state == MTC_SENDING)) c->state = MTC_HEARD;
            MtEvent* e = evAdd(m, MTE_RELAYED, nowMs, t->to, t->id);
            e->ref = a->relay;
            e->port = (uint8_t)t->d.portnum;
            e->tryNo = (uint8_t)t->tries;
            e->fromPhone = t->fromPhone;
            m->relayedDone++;
            if (t->fromPhone) { owe(m, t->id, appIdOf(t), MTC_HEARD, 0); mtmPhoneRouting(m, appIdOf(t), MT_ROUTING_PORT_ERR_NONE, unixNow); }
        }
        const uint32_t notBefore = t->lastTryMs + MT_RELAYED_WAIT_MS + t->jitter;   // (its random part too: not in step)
        if ((int32_t)(t->nextMs - notBefore) < 0) t->nextMs = notBefore;
    } else if (t && t->tries >= MT_ACK_RELAYED_TRIES && t->wantAck) t->used = false;   // (1.46) an acknowledgement on its way: a relay has it
    return MTR_OWN;
}

// (1.45) A packet's signature judged as Meshtastic 2.8 judges it (Router.cpp, checkXeddsaReceivePolicy), before the
// packet is remembered, passed on or answered, so a forged copy cannot stand in for the real one. False: drop it.
static bool sigToken(MtMesh* m, uint32_t nowMs) {
    if (m->sigTokens >= MT_SIG_BURST) m->sigTokMs = nowMs;
    else {
        const uint32_t add = (nowMs - m->sigTokMs) / MT_SIG_TOKEN_MS;
        if (add) {
            m->sigTokens = (uint8_t)(m->sigTokens + add >= MT_SIG_BURST ? MT_SIG_BURST : m->sigTokens + add);
            m->sigTokMs += add * MT_SIG_TOKEN_MS;
        }
    }
    if (!m->sigTokens) return false;
    m->sigTokens--;
    return true;
}
static bool sigCheck(MtMesh* m, const MtAir* a, const MtData* d, uint32_t nowMs, bool* ok) {
    *ok = false;
    if (!m->signOn) return true;                             // off: the field is not looked at (as 1.44)
    if (d->portnum == MT_PORT_TRACEROUTE) return true;       // every hop changes a traceroute: never judged
    if (d->sigLen == 0) return true;                         // not signed: taken (2.8's Balanced)
    if (d->sigLen != MT_SIG_SIZE) { m->sigBad++; return false; }   // damaged
    const MtNodeRec* r = nodeFind(m, a->from);
    MT_WORK(MtUser, u);
    const bool card = d->portnum == MT_PORT_NODEINFO;
    const bool cardKey = card && mtUserDecode(d->payload, d->len, &u) && u.publicKeyLen == 32;
    const uint8_t* key = r && r->hasKey ? r->key : nullptr;
    if (!key) {
        if (!card) { m->sigNoKey++; return true; }           // no key to check it with: taken unmarked
        // a first name card: taken only if its key is the one its node number comes from, and it signed the card
        if (!cardKey || mtCrc32(u.publicKey, 32) != a->from) { m->sigBad++; return false; }
        key = u.publicKey;
    }
    // copies passed on by others: checked once. The digest covers exactly what the signature covers (to included: the
    // encryption does not, so a copy sent again to another address still reads), the signature and the key.
    const int n = mtSignedBytes(a->from, a->id, a->to, d, sigBytes, sizeof(sigBytes));
    if (n <= 0) { m->sigBad++; return false; }
    uint8_t dig[32];
    Sha256 s;
    sha256Init(&s);
    sha256Update(&s, key, 32);
    sha256Update(&s, d->sig, MT_SIG_SIZE);
    sha256Update(&s, sigBytes, (size_t)n);
    sha256Final(&s, dig);
    for (const auto& g : m->sigGood)
        if (g.from == a->from && g.id == a->id && !memcmp(g.dig, dig, 16)) { *ok = true; return true; }
    // no time to check it, or no memory to: dropped, not remembered (a copy passed on by another node may come later)
    if (!sigToken(m, nowMs) || !ed25519Ready()) { m->sigSkipped++; return false; }
    uint8_t ed[32];
    if (m->heavy) m->heavy(true);
    const bool good = edFromX25519(key, ed) && ed25519Verify(d->sig, ed, sigBytes, (size_t)n);
    if (m->heavy) m->heavy(false);
    if (!good) { m->sigBad++; return false; }
    // a signed name card must carry the key that signed it, one its node number comes from (2.8's rule)
    if (cardKey && (memcmp(u.publicKey, key, 32) != 0 || mtCrc32(u.publicKey, 32) != a->from)) { m->sigBad++; return false; }
    auto& g = m->sigGood[m->sigGoodAt];
    m->sigGoodAt = (m->sigGoodAt + 1) % MT_SIG_CACHE;
    g.from = a->from;
    g.id = a->id;
    memcpy(g.dig, dig, 16);
    m->sigVerified++;
    *ok = true;
    return true;
}

// (1.46) An acknowledgement to this device that wants one itself: answered when it came directly, or by a route (its relay
// tries again until it hears one). Through a relay that floods, the relay's copy has already told its sender.
static bool ackWanted(const MtMesh* m, const MtAir* a, const MtData* d) {
    return a->wantAck && a->to == m->myNum && d->portnum == MT_PORT_ROUTING && d->requestId && a->hopStart >= a->hopLimit &&
           (a->hopStart == a->hopLimit || a->nextHop != 0);
}

// (1.46) A traceroute between other nodes, as this device passes it on: with its number and the SNR it heard it at, as
// Meshtastic's relays add theirs (towards the target, or on the way back when it answers one). The new frame's length, 0:
// passed on as it is.
static int traceHop(MtMesh* m, const MtAir* a, const MtData* d, uint8_t ch, float snr, uint8_t* out, int cap) {
    MT_WORK(MtAir, a2);
    MT_WORK(MtData, d2);
    MtRoute rt;
    if (!mtRouteDecode(d->payload, d->len, &rt)) return 0;
    mtRouteStep(&rt, d->requestId == 0, hopsAway(a, d->hasBitfield), snr, m->myNum);
    d2 = *d;
    d2.len = mtRouteEncode(&rt, d2.payload, sizeof(d2.payload));
    a2 = *a;
    if (d2.len <= 0 || !mtSeal(&m->chKey[ch], &a2, &d2)) return 0;
    return mtAirEncode(&a2, out, cap);
}

static uint32_t dmKey(uint32_t from, uint32_t id) { const uint32_t k = from * 2654435761u ^ id; return k ? k : 1; }
static MtRx onFrame(MtMesh* m, const uint8_t* f, int n, int rssi, float snr, uint32_t nowMs, uint32_t unixNow) {
    MT_WORK(MtAir, a);                                        // (kept off the stack: about 260 bytes)
    MT_WORK(uint8_t[MT_FRAME_MAX], plain);
    MtData d;
    bool sigOk = false;                                      // (1.45) its signature verified
    uint32_t airId = 0;                                      // (1.47.1) the packet's own id, when it is a text sent again
    m->rxMark = false;
    const uint8_t* const air = f;                            // (1.46) as heard
    const int airN = n;
    if (!mtAirDecode(f, n, &a)) { m->rxBad++; return MTR_NOT_OURS; }
    m->rxVia = !m->mqttIn && a.hopLimit < a.hopStart ? a.relay : 0;   // (1.46.1)
    if (a.from == 0 || a.from == MT_BROADCAST) { m->rxBad++; return MTR_NOT_OURS; }   // (1.46) nobody's number
    if (const MtNodeRec* x = nodeFind(m, a.from))            // (1.46) ignored in the phone app: as if never heard
        if (x->flags & MT_NF_IGNORED) { m->ignoredFrames++; return MTR_DUP; }
    if (a.viaMqtt && m->app.ignoreMqtt && a.from != m->myNum) { m->ignoredFrames++; return MTR_DUP; }   // (1.46)
    // (1.42) every channel whose hash matches is tried (two may share a hash): the first that reads it is the one
    uint8_t ch = MT_CHANNELS;
    for (int i = 0; i < MT_CHANNELS && ch == MT_CHANNELS; i++)
        if (m->chOn[i] && m->chHash[i] == a.chHash && mtOpen(&m->chKey[i], a.chHash, &a, &d) && d.portnum != 0 && d.portnum <= 511)
            ch = (uint8_t)i;
    if (ch < MT_CHANNELS) m->rxPort = d.portnum;             // (1.49)
    bool pki = false;
    // (1.44) a private message between two other nodes: nothing here reads it; passed on (role CLIENT) as the rules allow
    if (ch == MT_CHANNELS && a.chHash == 0 && a.to != MT_BROADCAST && a.to != m->myNum && a.from != m->myNum) {
        if (!m->mqttIn) relayHeard(m, f, n, &a, snr, nowMs, false);
        return MTR_NOT_OURS;
    }
    if (ch == MT_CHANNELS && a.chHash == 0 && m->pkiOn && a.to != MT_BROADCAST && a.bodyLen > MT_PKI_OVERHEAD) {
        // (1.39) a private message (channel hash 0): only its addressee can read it
        if (a.from == m->myNum) return ownHeard(m, &a, unixNow, nowMs, rssi, snr);
        if (a.to != m->myNum) return MTR_NOT_OURS;
        if (!(nodeFind(m, a.from) && nodeFind(m, a.from)->hasKey)) keyFor(m, a.from, nowMs, true);   // (1.45.2) the card's keys
        MtNodeRec* s = nodeFind(m, a.from);
        uint8_t key[32];
        int len = -1;
        if (s && sharedFor(m, s, key, nowMs)) len = mtPkiOpen(key, a.from, a.id, a.body, a.bodyLen, plain);
        memset(key, 0, sizeof(key));
        if (len < 0 || !mtDataDecode(plain, len, &d) || d.portnum == 0 || d.portnum > 511) {
            // (1.46) not filed as seen: the same packet may be readable at its next try, once its sender's key is here
            // (it was then taken for a copy, and acknowledged without ever being shown). Refused again, at most every
            // MT_REACK_GAP_MS.
            if (seenHas(m, a.from, a.id)) return MTR_DUP;
            for (const auto& k : m->acked) if (k.from == a.from && k.id == a.id && nowMs - k.ms < MT_REACK_GAP_MS) return MTR_NOT_OURS;
            m->pkiRefused++;
            // As a Meshtastic node does: "I don't have your key", so it sends its name card (with the key) and can retry.
            if (a.wantAck && !(s && s->hasKey))
                ackTo(m, a.from, a.id, nowMs, s && (s->heard || s->restored) ? s->ch : 0, MT_ROUTING_ERR_PKI_UNKNOWN_PUBKEY, answerHops(m, &a, false), false);
            return MTR_NOT_OURS;
        }
        if (!sigCheck(m, &a, &d, nowMs, &sigOk)) return MTR_REFUSED;   // (1.45)
        pki = true;
        m->rxPort = d.portnum;                               // (1.49)
        if (d.mark && d.portnum == MT_PORT_TEXT) {           // (1.47.1) a private text from a node that knows texts sent again
            s->again = m->rxMark = true;
            if (d.again && d.again != a.id) {                // another try of one: from here on it is that text
                airId = a.id;
                a.id = d.again;
            }
        } else if (d.portnum == MT_PORT_TEXT && dataSize(&d) + MT_AGAIN_BYTES + MT_PKI_OVERHEAD <= MT_FRAME_MAX - MT_HEADER)
            s->again = false;                                // it would have fitted: an older version was put back there
        d.mark = false;                                      // (not for the app)
        d.again = 0;
        ch = s->heard || s->restored ? s->ch : 0;
        m->pkiReceived++;
    } else {
        if (ch == MT_CHANNELS) {                              // no channel here reads it (or not a port anyone uses)
            // (1.46) sent to this device, with an answer wanted: its sender is told that it cannot be read here, as
            // Meshtastic tells it, instead of trying on in silence. At most every MT_UNREAD_NAK_GAP_MS.
            if (a.to == m->myNum && a.wantAck && a.from != m->myNum && (!m->unreadNakMs || nowMs - m->unreadNakMs >= MT_UNREAD_NAK_GAP_MS)) {
                m->unreadNakMs = nowMs ? nowMs : 1;
                ackTo(m, a.from, a.id, nowMs, 0, MT_ROUTING_ERR_NO_CHANNEL, answerHops(m, &a, false), false);
            }
            return MTR_NOT_OURS;
        }
        if (a.from == m->myNum) {
            if (d.portnum == MT_PORT_TRACEROUTE) pathCopy(m, &a, &d, nowMs);   // (1.49)
            return ownHeard(m, &a, unixNow, nowMs, rssi, snr);
        }
        if (!sigCheck(m, &a, &d, nowMs, &sigOk)) return MTR_REFUSED;   // (1.45) before it is passed on or remembered
        MT_WORK(uint8_t[MT_FRAME_MAX], traced);                 // (1.46) a traceroute passed on carries this device as a hop
        const int tl = m->relayOn && !m->mqttIn && d.portnum == MT_PORT_TRACEROUTE && a.to != m->myNum ? traceHop(m, &a, &d, ch, snr, traced, sizeof(traced)) : 0;
        if (tl > 0) { f = traced; n = tl; }
        if (!m->mqttIn) relayHeard(m, f, n, &a, snr, nowMs, true);   // (1.44) role CLIENT: passed on? (every copy is looked at)
    }
    // (1.41) As Meshtastic's router: "wants a response" may come in the flags field (bit 1) instead of want_response
    if (d.hasBitfield && (d.bitfield & 2u)) d.wantResponse = true;
    if (m->mqttIn) d.wantResponse = false;                   // (1.46) nobody on the internet makes this radio send
    bool again = seenBefore(m, a.from, a.id);
    if (!again && a.id && d.portnum == MT_PORT_TEXT)         // (1.46) on the page already: heard long ago, or before a restart
        for (int i = 0; i < m->nChat; i++) again |= m->chat[i].from == a.from && m->chat[i].id == a.id;
    if (a.to == m->myNum && d.portnum == MT_PORT_TEXT) {     // (1.47.1) and as long as its writer may try it
        bool had = false;
        const uint32_t key = dmKey(a.from, a.id);
        for (const uint32_t k : m->dmKept) had |= k == key;
        again |= had;
        if (!had) {
            m->dmKept[m->dmKeptAt] = key;
            m->dmKeptAt = (uint8_t)((m->dmKeptAt + 1) % MT_DM_KEPT);
        }
    }
    if (again) {
        // (1.39) a copy of a direct message to this device: the sender did not hear the acknowledgement, so it goes again
        // (as a Meshtastic node does). Without this, one missed ack made a delivered message show as failed.
        if (a.wantAck && a.to == m->myNum && d.portnum != MT_PORT_ROUTING) {
            bool recent = false;
            for (const auto& k : m->acked) recent |= k.from == a.from && k.id == a.id && nowMs - k.ms < MT_REACK_GAP_MS;
            const MtNodeRec* s = nodeFind(m, a.from);
            MtEvent* e = evAdd(m, MTE_DM_IN, nowMs, a.from, a.id);
            e->port = (uint8_t)d.portnum;
            e->copy = true;
            e->ref = airId;                                  // (1.47.1)
            evWay(m, e, &a);
            e->pki = pki;
            e->ch = ch;
            e->rssi = (int16_t)rssi;
            e->snr = (int8_t)lroundf(snr);
            if (!recent) ackTo(m, a.from, a.id, nowMs, s ? s->ch : (pki ? 0 : ch), 0, answerHops(m, &a, d.hasBitfield), d.portnum == MT_PORT_TEXT);
            else evAdd(m, MTE_ACK_SKIPPED, nowMs, a.from, a.id);
        } else if (ackWanted(m, &a, &d)) ackTo(m, a.from, a.id, nowMs, ch, 0, 0, false);   // (1.46) our answer was lost
        m->rxDupes++;
        return MTR_DUP;
    }
    // (1.46) handed to the server, if the app switched that on: with its sender's "OK to MQTT", and not back to where it came from
    if (!a.viaMqtt && d.hasBitfield && (d.bitfield & 1u)) mtmMqttUp(m, air, airN, ch, pki, snr, rssi, unixNow);
    m->heardFrames++;
    m->lastFrom = a.from;
    if (m->relayOn && !m->mqttIn) {                                        // (1.44) an acknowledgement or answer: a route; and
        routeLearn(m, &a, &d);                               // a copy of the message it answers need not go on
        if ((d.requestId || d.replyId) && a.to != m->myNum && a.to != MT_BROADCAST)
            if (MtRelay* q = rqFind(m, a.to, d.requestId)) { q->used = false; m->relayCancelled++; }
    }
    MtNodeRec* r = nodeTouch(m, a.from, nowMs);
    if (sigOk) r->signer = true;                             // (1.45)
    r->heard = true;
    r->restored = false;
    m->storeGen++;
    if (!pki) r->ch = ch;                                    // (1.39) where to reach it
    r->heardMs = nowMs;
    if (unixNow) r->heardUnix = unixNow;                     // (1.41.1) the clock unknown: the time from before kept
    r->snr = snr;
    r->rssi = rssi;
    r->viaMqtt = a.viaMqtt;                                  // (1.46)
    r->hops = m->mqttIn ? (int8_t)-1 : (int8_t)hopsAway(&a, d.hasBitfield);           // (1.46) as Meshtastic: no hops allowed and none used is 0, not unknown
    const bool forUs = a.to == MT_BROADCAST || a.to == m->myNum;
    if (a.to == m->myNum && d.portnum == MT_PORT_TEXT) dmPeerAdd(m, a.from);   // (1.45.3) kept in the node list
    if (a.to == m->myNum && d.portnum != MT_PORT_ROUTING) {  // (1.39.1) for the log (acknowledgements: MTE_ACKED)
        MtEvent* e = evAdd(m, MTE_DM_IN, nowMs, a.from, a.id);
        e->ref = airId;                                      // (1.47.1)
        evWay(m, e, &a);
        e->port = (uint8_t)d.portnum;
        e->pki = pki;
        e->ch = pki ? 0 : ch;
        e->rssi = (int16_t)rssi;
        e->snr = (int8_t)lroundf(snr);
    }
    MtRx res = MTR_OTHER;
    bool replied = false;                                    // (1.41) an answer is queued: it is the acknowledgement
    bool toApp = true;
    if ((d.portnum == MT_PORT_TEXT || d.portnum == MT_PORT_ALERT) && forUs) {   // (1.46) an alert: a text that rings
        MtChat* c = chatAdd(m);
        c->bell = d.portnum == MT_PORT_ALERT || (!d.emoji && memchr(d.payload, 7, (size_t)d.len) != nullptr);
        c->ch = pki ? 0 : ch;
        c->pki = pki;
        c->from = a.from;
        c->to = a.to;
        c->id = a.id;
        c->unixT = unixNow;
        c->ms = nowMs;
        c->state = MTC_RECEIVED;
        c->replyId = d.replyId;                              // (1.41) what it answers or reacts to
        c->sigOk = sigOk;                                    // (1.45)
        c->reaction = d.emoji != 0;
        if (d.emoji) {                                       // (1.35.3) a reaction (tapback) to a message, not a text
            char e[MT_TEXT_MAX + 1 - 8];                         // room for "reacted "
            keepEmoji(c, d.payload, d.len);
            mtmCleanText(d.payload, d.len, e, sizeof(e));
            snprintf(c->text, sizeof(c->text), "reacted %s", e);
        } else {
            mtmCleanText(d.payload, d.len, c->text, sizeof(c->text));
            mtmChatRaw(m, c, d.payload, d.len);
        }
        m->unread++;
        res = MTR_TEXT;
    } else if (d.portnum == MT_PORT_NODEINFO) {
        MtUser u;
        const bool ok = mtUserDecode(d.payload, d.len, &u);
        // (1.39) its public key: the first one heard is kept; a card with another key is not taken (Meshtastic's rule)
        const bool otherKey = ok && u.publicKeyLen == 32 && r->hasKey && memcmp(r->key, u.publicKey, 32) != 0;
        // (1.45) a node whose signature was verified: an unsigned card does not change its name or role (2.8's Balanced)
        bool kept = false;
        if (ok && !otherKey && m->signOn && r->signer && !sigOk && r->hasUser) {
            char ln[sizeof(r->longName)], sn[sizeof(r->shortName)];
            mtmCleanText((const uint8_t*)u.longName, (int)strlen(u.longName), ln, sizeof(ln));
            mtmCleanText((const uint8_t*)u.shortName, (int)strlen(u.shortName), sn, sizeof(sn));
            kept = strcmp(ln, r->longName) != 0 || strcmp(sn, r->shortName) != 0 || r->role != (uint8_t)u.role;
            if (kept) m->identityKept++;
        }
        if (ok && u.publicKeyLen == 32 && m->pkiOn && !m->keyCopySaid && !memcmp(u.publicKey, m->me.publicKey, 32)) {   // (1.46)
            m->keyCopySaid = true;
            mtmPhoneNotice(m, 0, "Another node uses the same key as this one: it can read your private messages. Make a new key in Security.", unixNow);
        }
        if (otherKey) r->keyClash = true;                    // (1.45.2) for the reading of an error 6
        if (ok && (otherKey || kept)) toApp = false;
        else if (ok) {
            if (u.publicKeyLen == 32 && !r->hasKey && keyOk(m, u.publicKey)) {
                memcpy(r->key, u.publicKey, 32);
                r->hasKey = true;
                m->keysLearned++;
                keyArrived(m, a.from, nowMs);
            }
            r->hasUser = true;
            r->again = u.again;                              // (1.47.1) also: no longer (an older version put back)
            if (m->askDue && m->askTo == a.from) m->askDue = false;   // (1.37) its name came first: no need to ask
            mtmCleanText((const uint8_t*)u.longName, (int)strlen(u.longName), r->longName, sizeof(r->longName));
            mtmCleanText((const uint8_t*)u.shortName, (int)strlen(u.shortName), r->shortName, sizeof(r->shortName));
            // (1.46) and as they came, when that is not the same
            snprintf(r->rawLong, sizeof(r->rawLong), "%s", strcmp(u.longName, r->longName) ? u.longName : "");
            snprintf(r->rawShort, sizeof(r->rawShort), "%s", strcmp(u.shortName, r->shortName) ? u.shortName : "");
            r->hw = u.hwModel;
            r->unmsg = u.unmsg;
            r->role = (uint8_t)u.role;
            if (d.wantResponse && forUs && nowMs - m->lastNodeinfoReplyMs >= MT_NODEINFO_REPLY_GAP_MS) {
                m->nodeinfoReplyDue = true;
                replied = true;
                m->nodeinfoReplyTo = a.from;
                m->nodeinfoReplyId = a.id;
                m->nodeinfoReplyCh = ch;                     // (1.39) answered on the channel it asked on
            }
            res = MTR_NODEINFO;
        }
    } else if (d.portnum == MT_PORT_POSITION) {
        MtPosition p;
        if (mtPositionDecode(d.payload, d.len, &p) && p.hasLat && p.hasLon) {
            r->hasPos = true;
            r->latI = p.latI;
            r->lonI = p.lonI;
            r->alt = p.hasAlt ? p.alt : 0;
            r->posTime = p.time;
            res = MTR_POSITION;
        }
        // (1.41) "where are you": answered only while this device shares its position, at most every 3 minutes
        if (d.wantResponse && forUs && !d.requestId && m->shareFix && m->hasFix && mtmPosBits(m, pki ? r->ch : ch) &&
            (!m->everPosReplied || nowMs - m->lastPosReplyMs >= MT_POS_REPLY_GAP_MS)) {
            m->posReplyDue = true;
            replied = true;
            m->posReplyTo = a.from;
            m->posReplyCh = pki ? r->ch : ch;
            m->posReplyId = a.id;
            m->posReplyHops = replyHops(m, &a, d.hasBitfield);
        }
    } else if (d.portnum == MT_PORT_TELEMETRY) {
        // (1.43) a node's telemetry: kept with it (a request, which carries an empty reading, is not). Answered only
        // while this device sends that kind itself, at most every 3 minutes.
        MtTelemetry t;
        const bool read = mtTelemetryDecode(d.payload, d.len, &t) && (t.kind == MT_TELE_DEVICE || t.kind == MT_TELE_ENV);
        if (read && !d.wantResponse) {
            MtNodeTele* x = &r->tele;
            const uint32_t at = nowMs ? nowMs : 1;
            if (t.kind == MT_TELE_DEVICE) {
                x->devMs = at;
                x->has &= (uint8_t)~(MT_TH_BAT | MT_TH_V | MT_TH_CU | MT_TH_AT | MT_TH_UP);
                if (t.hasBattery && t.battery <= 101) { x->has |= MT_TH_BAT; x->battery = (uint8_t)t.battery; }
                if (t.hasVoltage && t.voltage >= 0 && t.voltage < 60) { x->has |= MT_TH_V; x->mV = (uint16_t)lroundf(t.voltage * 1000); }
                if (t.hasChUtil && t.chUtil >= 0 && t.chUtil <= 100) { x->has |= MT_TH_CU; x->chUtil10 = (uint16_t)lroundf(t.chUtil * 10); }
                if (t.hasAirTx && t.airTx >= 0 && t.airTx <= 100) { x->has |= MT_TH_AT; x->airTx10 = (uint16_t)lroundf(t.airTx * 10); }
                if (t.hasUptime) { x->has |= MT_TH_UP; x->uptime = t.uptime; }
            } else {
                x->envMs = at;
                x->has &= (uint8_t)~(MT_TH_T | MT_TH_H | MT_TH_P);
                if (t.hasTemp && t.tempC > -100 && t.tempC < 150) { x->has |= MT_TH_T; x->temp10 = (int16_t)lroundf(t.tempC * 10); }
                if (t.hasHumidity && t.humidity >= 0 && t.humidity <= 100) { x->has |= MT_TH_H; x->hum10 = (uint16_t)lroundf(t.humidity * 10); }
                if (t.hasPressure && t.pressure > 0 && t.pressure < 2000) { x->has |= MT_TH_P; x->press10 = (uint16_t)lroundf(t.pressure * 10); }
            }
            m->teleHeard++;
            res = MTR_TELEMETRY;
        }
        if (read && d.wantResponse && a.to == m->myNum && !d.requestId &&
            ((t.kind == MT_TELE_DEVICE && m->teleDev && m->hasDevStats) || (t.kind == MT_TELE_ENV && m->teleEnv && m->env.kind == MT_TELE_ENV)) &&
            (!m->everTeleReplied || nowMs - m->lastTeleReplyMs >= MT_TELE_REPLY_GAP_MS)) {
            m->teleReplyDue = true;
            replied = true;
            m->teleReplyTo = a.from;
            m->teleReplyKind = t.kind;
            m->teleReplyCh = pki ? r->ch : ch;
            m->teleReplyId = a.id;
            m->teleReplyHops = replyHops(m, &a, d.hasBitfield);
        }
    } else if (d.portnum == MT_PORT_NEIGHBORINFO && a.to == m->myNum && d.wantResponse && !d.requestId && m->app.neigh) {   // (1.46)
        replied = true;                                      // (nobody heard, or asked again soon: silence, as Meshtastic)
        if (!m->neighReplyMs || nowMs - m->neighReplyMs >= MT_NEIGH_REPLY_GAP_MS) {
            MtTx* t = txAdd(m);
            if (t) t->d.len = neighEncode(m, nowMs, t->d.payload, sizeof(t->d.payload));
            if (t && t->d.len <= 0) t->used = false;
            else if (t) {
                m->neighReplyMs = nowMs ? nowMs : 1;
                t->to = a.from;
                t->id = newId(m);
                t->hopLimit = replyHops(m, &a, d.hasBitfield);
                t->nextMs = nowMs + mtmAckDelayMs(m, nowMs);
                t->ch = pki ? r->ch : ch;
                t->d.portnum = MT_PORT_NEIGHBORINFO;
                t->d.requestId = a.id;
            }
        }
    } else if (d.portnum == MT_PORT_WAYPOINT && forUs) {   // (1.43)
        MtWaypoint w;
        if (mtWaypointDecode(d.payload, d.len, &w)) {
            const MtWpIn k = mtmWaypointIn(m, &w, a.from, pki ? 0 : ch, nowMs, unixNow);
            m->wpLast = (uint8_t)k;
            m->wpLastId = w.id;
            m->wpToMe = a.to == m->myNum;
            if (k == MTW_ADDED || k == MTW_UPDATED || k == MTW_DELETED) res = MTR_WAYPOINT;
        }
    } else if (d.portnum == MT_PORT_TRACEROUTE && (a.to == m->myNum || (a.to == MT_BROADCAST && a.hopLimit == a.hopStart))) {
        // (1.41) a traceroute: to this device, answered with the route (and this device's SNR) as Meshtastic does; an
        // answer to one the phone app sent: this device's SNR added on the way back before the app gets it
        MtRoute rt;
        const int used = hopsAway(&a, d.hasBitfield);
        if (mtRouteDecode(d.payload, d.len, &rt)) {
            if (!d.requestId && d.wantResponse) {
                mtRouteStep(&rt, true, used, snr, 0);
                MtTx* t = txAdd(m);
                if (t) {
                    t->to = a.from;
                    t->id = newId(m);
                    t->hopLimit = replyHops(m, &a, d.hasBitfield);
                    t->nextMs = nowMs + mtmAckDelayMs(m, nowMs);   // (1.45.2) as Meshtastic: at once, 0-7 slots
                    t->ch = pki ? r->ch : ch;
                    t->d.portnum = MT_PORT_TRACEROUTE;
                    t->d.requestId = a.id;
                    t->d.len = mtRouteEncode(&rt, t->d.payload, sizeof(t->d.payload));
                    if (t->d.len <= 0) t->used = false;
                    else { m->traceAnswered++; replied = true; }
                }
            } else if (d.requestId && a.to == m->myNum) {
                mtRouteStep(&rt, false, used, snr, 0);
                const int n2 = mtRouteEncode(&rt, d.payload, sizeof(d.payload));
                if (n2 > 0) d.len = n2;
                if (m->path.id == d.requestId && m->path.to == a.from && m->path.state != MTPA_ANSWERED) {   // (1.49)
                    m->path.r = rt;
                    pathState(m, MTPA_ANSWERED, nowMs);
                }
            }
        }
        res = MTR_OTHER;
    } else if (d.portnum == MT_PORT_ROUTING && a.to == m->myNum && d.requestId && d.requestId == m->path.id && a.from == m->path.to) {
        // (1.49) the path test's question answered with an error or a bare acknowledgement: it is on the air, no route told
        if (m->path.state != MTPA_ANSWERED && m->path.state != MTPA_REFUSED) {
            PbR pr;
            PbField fl;
            pbReader(&pr, d.payload, d.len);
            while (pbNext(&pr, &fl)) if (fl.field == 3 && fl.wireType == PB_VARINT) m->path.err = (uint32_t)fl.v;
            pathState(m, MTPA_REFUSED, nowMs);
        }
        res = MTR_ACK;
    } else if (d.portnum == MT_PORT_ROUTING && a.to == m->myNum) {
        MtTx* t = d.requestId ? txById(m, d.requestId) : nullptr;
        if (t && t->to != MT_BROADCAST && t->to != a.from) t = nullptr;   // (1.46) only its addressee answers for it
        if (t && t->tries > 0 && t->d.portnum == MT_PORT_ROUTING) {   // (1.46) an acknowledgement answered or refused: no news
            evAdd(m, MTE_ACKED, nowMs, a.from, t->id)->port = MT_PORT_ROUTING;
            t->used = false;
            res = MTR_ACK;
        } else if (t && t->tries > 0) {
            d.requestId = appIdOf(t);  // (1.39) the app knows it by its own id
            uint32_t err = 0;
            bool mark = false;                               // (1.47.1)
            PbR pr;
            PbField fl;
            pbReader(&pr, d.payload, d.len);
            while (pbNext(&pr, &fl))
                if (fl.field == 3 && fl.wireType == PB_VARINT) err = (uint32_t)fl.v;
                else if (fl.field == MT_AGAIN_FIELD) mark = true;
            if (t->marked && !err) r->again = mark;
            {
                MtEvent* e = evAdd(m, err ? MTE_REFUSED : MTE_ACKED, nowMs, a.from, t->id);
                e->err = err;
                e->pki = t->pki;
                e->port = (uint8_t)t->d.portnum;
                e->tryNo = (uint8_t)t->tries;
                e->ref = nowMs - t->lastTryMs;                    // since the last try went
                e->rssi = (int16_t)rssi;
                e->snr = (int8_t)lroundf(snr);
                e->fromPhone = t->fromPhone;
                evWay(m, e, &a);
            }
            if (err == 0) txDone(m, t, false, unixNow);
            else if (err == MT_ROUTING_ERR_PKI_UNKNOWN_PUBKEY && t->pki && !t->keyRetried) {
                // (1.39) it does not have this device's key yet: send the name card (with the key), then try again once
                // A new packet id: the addressee has filed this one as seen, and would drop the same one again.
                const uint32_t nid = newId(m);
                evAdd(m, MTE_KEY_RETRY, nowMs, t->to, t->id)->ref = nid;
                if (MtChat* c = chatById(m, t->id)) { c->id = nid; c->state = MTC_SENDING; }
                t->heard = false;                            // (1.46) nobody has passed the new packet on yet
                {   // (1.47.1) a text written here too: the app has it under the first id, or gets it under the new one
                    const MtChat* c = chatById(m, nid);
                    if (!t->appId && (t->fromPhone || (c && c->phoneHas))) t->appId = t->id;
                    for (int i = 0; i < m->phoneN; i++) {
                        MtPhonePacket* q = &m->phoneQ[(m->phoneHead + i) % MT_PHONEQ];
                        if (!q->notice && q->d.portnum == MT_PORT_TEXT && q->from == m->myNum && q->id == t->id) q->id = nid;
                    }
                }
                t->id = nid;
                t->airId = t->airId2 = 0;
                t->keyRetried = true;
                t->tries = 0;
                t->nextMs = nowMs + MT_KEY_RETRY_MS;
                m->keySendDue = true;
                m->keySendTo = t->to;
                m->keySendCh = ch;
                toApp = false;                               // not a failure yet
            } else {
                MtChat* c = chatById(m, t->id);
                if (c) { c->state = MTC_FAILED; c->why = refusedWhy(m, t->to, t->pki, err); }
                refusedNotice(m, t->to, appIdOf(t), t->pki, err, unixNow);
                owe(m, t->id, appIdOf(t), MTC_FAILED, err);
                doneAdd(m, t, MTC_FAILED);
                t->used = false;
            }
            res = MTR_ACK;
        } else if (MtDone* k = d.requestId ? doneFind(m, d.requestId, a.from, nowMs) : nullptr) {
            // (1.45.2) the answer to a message already reported relayed or failed: a real acknowledgement after all (or a
            // refusal). Marked here, and given to the app under the id it knows (its own message turns "delivered").
            uint32_t err = 0;
            PbR pr;
            PbField fl;
            pbReader(&pr, d.payload, d.len);
            while (pbNext(&pr, &fl))
                if (fl.field == 3 && fl.wireType == PB_VARINT) err = (uint32_t)fl.v;
            MtEvent* e = evAdd(m, MTE_LATE_ACK, nowMs, a.from, k->id);
            e->err = err;
            e->pki = k->pki;
            e->ref = nowMs - k->ms;
            e->tryNo = k->state;
            e->rssi = (int16_t)rssi;
            e->snr = (int8_t)lroundf(snr);
            e->fromPhone = k->fromPhone;
            if (k->state == MTC_DELIVERED) toApp = false;    // (1.47.1) told before (a second acknowledgement is a packet of its own now)
            else {
                MtChat* c = chatById(m, k->id);
                if (err == 0) {
                    k->state = MTC_DELIVERED;
                    m->lateAcks++;
                    if (c) { c->state = MTC_DELIVERED; c->why = MTW_NONE; }
                    owe(m, k->id, k->appId, MTC_DELIVERED, 0);
                } else if (err != MT_ROUTING_ERR_MAX_RETRANSMIT) {
                    k->state = MTC_FAILED;
                    if (c) { c->state = MTC_FAILED; c->why = refusedWhy(m, k->to, k->pki, err); }
                    refusedNotice(m, k->to, k->appId, k->pki, err, unixNow);
                    owe(m, k->id, k->appId, MTC_FAILED, err);
                }
            }
            d.requestId = k->appId;
            res = MTR_ACK;
        } else {                                             // (1.39.1) for the log: nothing waits for it
            MtEvent* e = evAdd(m, MTE_ACK_STRAY, nowMs, a.from, a.id);
            e->ref = d.requestId;
            e->rssi = (int16_t)rssi;
            e->snr = (int8_t)lroundf(snr);
        }
    }
    // (1.46) asked for something this device does not answer (its position while sharing is off, a module it does not
    // have): the other app is told, instead of waiting in silence. One frame, the acknowledgement with it. Not when an
    // answer went a moment ago: that one stands.
    if (a.to == m->myNum && d.wantResponse && !d.requestId && !replied && d.portnum != MT_PORT_NODEINFO && d.portnum != MT_PORT_TEXT &&
        d.portnum != MT_PORT_ALERT && d.portnum != MT_PORT_ROUTING &&
        !(d.portnum == MT_PORT_POSITION && m->everPosReplied && nowMs - m->lastPosReplyMs < MT_POS_REPLY_GAP_MS) &&
        !(d.portnum == MT_PORT_TELEMETRY && m->everTeleReplied && nowMs - m->lastTeleReplyMs < MT_TELE_REPLY_GAP_MS)) {
        ackTo(m, a.from, a.id, nowMs, r->ch, MT_ROUTING_ERR_NO_RESPONSE, answerHops(m, &a, d.hasBitfield), false);
        replied = true;
    }
    // (1.41) as Meshtastic's ReliableRouter: no separate acknowledgement when an answer goes back (one frame, not two)
    if (a.wantAck && a.to == m->myNum && d.portnum != MT_PORT_ROUTING && !replied)
        ackTo(m, a.from, a.id, nowMs, r->ch, 0, answerHops(m, &a, d.hasBitfield), d.portnum == MT_PORT_TEXT);
    else if (ackWanted(m, &a, &d)) ackTo(m, a.from, a.id, nowMs, ch, 0, 0, false);   // (1.46)
    // (1.46) no answer wanted, but it came by a route that ends here: its relay sends again until it hears one (as stock)
    else if (!a.wantAck && a.to == m->myNum && a.nextHop == (uint8_t)(m->myNum & 0xff) && a.hopLimit > 0 && !replied)
        ackTo(m, a.from, a.id, nowMs, r->ch, 0, 0, false);
    // (1.36.1) heard, but no name yet: asked (1.45.1: only when heard directly, within the limits: see MT_ASK_GAP_MS)
    if (!r->hasUser && r->hops == 0) askQueue(m, a.from, 0, MT_ASK_DIRECT, nowMs);
    if (toApp) toPhone(m, &a, &d, rssi, snr, unixNow, pki ? 0 : ch, pki, sigOk);
    return res;
}

// (1.49) Around the reading of a frame: when its sender was on the air, whatever became of the packet, and one event for the
// log if it is a node this device has a private conversation with and nothing else told of the packet.
MtRx mtmOnFrame(MtMesh* m, const uint8_t* f, int n, int rssi, float snr, uint32_t nowMs, uint32_t unixNow) {
    m->rxPort = 0;
    const uint32_t made = m->evN + m->evLost;
    const MtRx res = onFrame(m, f, n, rssi, snr, nowMs, unixNow);
    MT_WORK(MtAir, a);
    if (res == MTR_REFUSED || !mtAirDecode(f, n, &a) || !a.from || a.from == MT_BROADCAST || a.from == m->myNum) return res;
    if (!talksWith(m, a.from) || (a.viaMqtt && m->app.ignoreMqtt)) return res;
    if (const MtNodeRec* r = nodeFind(m, a.from)) if (r->flags & MT_NF_IGNORED) return res;
    MtAirSeen* s = airSeenOf(m, a.from, nowMs);
    const bool copy = s->ms && s->id == a.id;                // another copy of the packet told of last: not told again
    s->ms = nowMs ? nowMs : 1;
    s->id = a.id;
    s->mqtt = m->mqttIn || a.viaMqtt;
    const MtEvent* last = m->evN ? &m->ev[(m->evHead + m->evN - 1) % MT_EVENTS] : nullptr;
    if (copy || (m->evN + m->evLost != made && last && last->peer == a.from)) return res;
    MtEvent* e = evAdd(m, MTE_HEARD, nowMs, a.from, a.id);
    e->ref = m->rxPort;
    e->err = a.to == MT_BROADCAST ? 0 : a.to == m->myNum ? 1 : 2;
    e->pki = a.chHash == 0;
    e->copy = s->mqtt;
    e->rssi = (int16_t)rssi;
    e->snr = (int8_t)lroundf(snr);
    evWay(m, e, &a);
    return res;
}

// ------------------------------------------------------------------ (1.41) airtime and telemetry for the phone app
uint32_t mtLongFastAirtimeMs(int bytes) {
    // Semtech's formula: SF 11, 250 kHz, coding rate 4/5, explicit header, CRC on, no low-data-rate optimisation
    // (a symbol is 8.192 ms), Meshtastic's 16-symbol preamble.
    const int sf = 11, cr = 1;
    const double tsym = 2048.0 / 250.0;                                   // ms
    int num = 8 * bytes - 4 * sf + 28 + 16;
    int symb = num > 0 ? (num + 4 * sf - 1) / (4 * sf) * (cr + 4) : 0;
    return (uint32_t)lround((16 + 4.25) * tsym + (8 + symb) * tsym);
}

// Slots of 10 s (the last minute) and 1 min (the last hour), moved on by the time gone since the current one began
// (so the millisecond clock wrapping after 49.7 days changes nothing).
static void airSlots(uint32_t* list, int n, uint32_t len, uint32_t* start, uint32_t* idx, uint32_t nowMs) {
    if ((int32_t)(nowMs - *start) < 0) return;               // (1.46) a time read a moment earlier: nothing to move on
    int k = 0;
    while (nowMs - *start >= len && k < n) { *start += len; *idx = (*idx + 1) % (uint32_t)n; list[*idx] = 0; k++; }
    if (nowMs - *start >= len) *start = nowMs;              // gone longer than the whole window: all cleared already
}
static void airAdvance(MtMesh* m, uint32_t nowMs) {
    if (!m->airStarted) { m->airStarted = true; m->airRxSlot = m->airTxSlot = nowMs; m->airRxIdx = m->airTxIdx = 0; }
    airSlots(m->airRx, MT_AIR_RX_SLOTS, 10000u, &m->airRxSlot, &m->airRxIdx, nowMs);
    airSlots(m->airTx, MT_AIR_TX_SLOTS, 60000u, &m->airTxSlot, &m->airTxIdx, nowMs);
}

void mtmAirtime(MtMesh* m, uint32_t nowMs, uint32_t ms, bool tx) {
    if (!tx) pushBack(m, ms, nullptr);                       // (1.45.2) as ReliableRouter::sniffReceived (every frame heard)
    airAdvance(m, nowMs);
    m->airRx[m->airRxIdx] += ms;                           // the channel's use: heard and sent
    if (tx) m->airTx[m->airTxIdx] += ms;
}

float mtmChannelUtil(MtMesh* m, uint32_t nowMs) {
    airAdvance(m, nowMs);
    uint32_t t = 0;
    for (int i = 0; i < MT_AIR_RX_SLOTS; i++) t += m->airRx[i];
    return 100.0f * (float)t / (float)(MT_AIR_RX_SLOTS * 10000u);
}

float mtmAirUtilTx(MtMesh* m, uint32_t nowMs) {
    airAdvance(m, nowMs);
    uint32_t t = 0;
    for (int i = 0; i < MT_AIR_TX_SLOTS; i++) t += m->airTx[i];
    return 100.0f * (float)t / (float)(MT_AIR_TX_SLOTS * 60000u);
}

int mtmOnlineNodes(const MtMesh* m, uint32_t nowMs) {
    int n = 0;
    for (int i = 0; i < m->nNodes; i++) n += m->nodes[i].heard && nowMs - m->nodes[i].heardMs < MT_ONLINE_MS;
    return n;
}

// ------------------------------------------------------------------ (1.43) telemetry and waypoints
void mtmTeleSend(MtMesh* m, bool dev, bool env, uint32_t everyS, uint32_t nowMs) {
    if (dev && !m->teleDev) m->teleDevDueMs = nowMs + MT_TELE_FIRST_MS;
    if (env && !m->teleEnv) m->teleEnvDueMs = nowMs + MT_TELE_FIRST_MS;
    m->teleDev = dev;
    m->teleEnv = env;
    if (everyS < MT_TELE_MIN_S) everyS = MT_TELE_MIN_S;
    if (everyS > 86400u * 7) everyS = 86400u * 7;
    m->teleEveryMs = everyS * 1000u;
    // a shorter interval: the next one no later than one new interval from now (not up to 8 hours away)
    if ((int32_t)(m->teleDevDueMs - (nowMs + m->teleEveryMs)) > 0) m->teleDevDueMs = nowMs + m->teleEveryMs;
    if ((int32_t)(m->teleEnvDueMs - (nowMs + m->teleEveryMs)) > 0) m->teleEnvDueMs = nowMs + m->teleEveryMs;
    if (!dev && !env) m->teleReplyDue = false;
}

void mtmTeleReadings(MtMesh* m, const MtDeviceStats* st, const MtTelemetry* env) {
    m->hasDevStats = st != nullptr;
    if (st) m->devStats = *st;
    if (env && env->kind == MT_TELE_ENV && (env->hasTemp || env->hasHumidity || env->hasPressure)) {
        m->env = *env;
        if (!isfinite(m->env.tempC)) m->env.hasTemp = false;
        if (!isfinite(m->env.humidity)) m->env.hasHumidity = false;
        if (!isfinite(m->env.pressure)) m->env.hasPressure = false;
    } else memset(&m->env, 0, sizeof(m->env));
}

static bool wpPast(uint32_t expire, uint32_t unixNow) {
    if (expire == 0) return false;                           // never
    if (expire < MT_WP_CLOCK_FLOOR) return true;             // the app's delete (expire = 1), or long past
    return unixNow && expire <= unixNow;
}

static int wpFind(const MtMesh* m, uint32_t id) {
    for (int i = 0; i < m->nWp; i++)
        if (m->wp[i].w.id == id) return i;
    return -1;
}

static void wpDrop(MtMesh* m, int i) {
    memmove(&m->wp[i], &m->wp[i + 1], sizeof(m->wp[0]) * (size_t)(m->nWp - 1 - i));
    m->nWp--;
    memset(&m->wp[m->nWp], 0, sizeof(m->wp[0]));
    m->wpGen++;
}

MtWpIn mtmWaypointIn(MtMesh* m, const MtWaypoint* w, uint32_t from, uint8_t ch, uint32_t nowMs, uint32_t unixNow) {
    if (!w->id || from == 0 || from == MT_BROADCAST) return MTW_BAD;
    const int i = wpFind(m, w->id);
    if (i >= 0 && m->wp[i].w.lockedTo && m->wp[i].w.lockedTo != from) { m->wpLocked++; return MTW_LOCKED; }
    if (wpPast(w->expire, unixNow)) {
        if (i < 0) return MTW_EXPIRED;
        wpDrop(m, i);
        return MTW_DELETED;
    }
    if (!w->hasLat || !w->hasLon || (w->latI == 0 && w->lonI == 0) || w->latI < -900000000 || w->latI > 900000000 ||
        w->lonI < -1800000000 || w->lonI > 1800000000)
        return MTW_NOPOS;
    MtWpRec* r;
    MtWpIn res = MTW_UPDATED;
    if (i >= 0) {                                            // changed: it moves to the newest end
        const MtWpRec keep = m->wp[i];
        memmove(&m->wp[i], &m->wp[i + 1], sizeof(m->wp[0]) * (size_t)(m->nWp - 1 - i));
        m->wp[m->nWp - 1] = keep;
        r = &m->wp[m->nWp - 1];
    } else {
        if (m->nWp == MT_WAYPOINTS) wpDrop(m, 0);            // full: the oldest makes room
        r = &m->wp[m->nWp++];
        res = MTW_ADDED;
    }
    memset(r, 0, sizeof(*r));
    r->w = *w;
    r->w.name[sizeof(r->w.name) - 1] = 0;
    r->w.desc[sizeof(r->w.desc) - 1] = 0;
    r->from = from;
    r->ch = ch < MT_CHANNELS ? ch : 0;
    r->heardMs = nowMs;
    r->heardUnix = unixNow;
    m->wpGen++;
    return res;
}

bool mtmWaypointRemove(MtMesh* m, uint32_t id) {
    const int i = wpFind(m, id);
    if (i < 0) return false;
    wpDrop(m, i);
    return true;
}

bool mtmWaypointRestore(MtMesh* m, const MtWpRec* in, uint32_t unixNow) {
    const MtWaypoint& w = in->w;
    if (m->nWp >= MT_WAYPOINTS || !w.id || wpFind(m, w.id) >= 0 || wpPast(w.expire, unixNow) || !w.hasLat || !w.hasLon ||
        (w.latI == 0 && w.lonI == 0))
        return false;
    MtWpRec* r = &m->wp[m->nWp++];
    *r = *in;
    r->w.name[sizeof(r->w.name) - 1] = 0;
    r->w.desc[sizeof(r->w.desc) - 1] = 0;
    r->heardMs = 0;
    if (r->ch >= MT_CHANNELS) r->ch = 0;
    return true;
}

void mtmWaypointsExpire(MtMesh* m, uint32_t unixNow) {
    for (int i = m->nWp - 1; i >= 0; i--)
        if (wpPast(m->wp[i].w.expire, unixNow)) wpDrop(m, i);
}

void mtmPhoneEnv(MtMesh* m, uint32_t unixNow) {
    if (m->env.kind != MT_TELE_ENV) return;
    MT_WORK(MtPhonePacket, p);
    memset(&p, 0, sizeof(p));
    p.from = m->myNum;
    p.to = MT_BROADCAST;
    p.id = newId(m);
    p.rxTime = unixNow;
    p.d.portnum = MT_PORT_TELEMETRY;
    p.d.len = teleEncode(m, MT_TELE_ENV, 0, unixNow, p.d.payload, sizeof(p.d.payload));
    if (p.d.len > 0) mtmPhonePush(m, &p);
}

void mtmPhoneTelemetry(MtMesh* m, const MtDeviceStats* st, bool local, uint32_t nowMs, uint32_t unixNow, uint32_t reqId) {
    MtPhonePacket p;
    memset(&p, 0, sizeof(p));
    p.from = m->myNum;
    p.to = MT_BROADCAST;
    p.id = newId(m);
    p.rxTime = unixNow;
    p.d.portnum = MT_PORT_TELEMETRY;
    p.d.requestId = reqId;                                   // (1.46) asked for by the app
    PbW w;
    pbInit(&w, p.d.payload, sizeof(p.d.payload));
    if (unixNow) pbFixed32(&w, 1, unixNow);                  // Telemetry.time
    const float cu = mtmChannelUtil(m, nowMs), tx = mtmAirUtilTx(m, nowMs);
    if (!local) {                                            // device_metrics (2)
        const int s = pbBegin(&w, 2);
        pbU32(&w, 1, st->battery, true);
        if (st->voltageMv) pbFloat(&w, 2, (float)st->voltageMv / 1000.0f);
        pbFloat(&w, 3, cu);
        pbFloat(&w, 4, tx);
        pbU32(&w, 5, st->uptimeS, true);
        pbEnd(&w, s);
    } else {                                                 // local_stats (6)
        const int s = pbBegin(&w, 6);
        pbU32(&w, 1, st->uptimeS, true);
        pbFloat(&w, 2, cu);
        pbFloat(&w, 3, tx);
        pbU32(&w, 4, m->sentFrames, true);
        pbU32(&w, 5, m->heardFrames + m->rxDupes + m->rxBad, true);
        pbU32(&w, 6, m->rxBad, true);
        pbU32(&w, 7, (uint32_t)mtmOnlineNodes(m, nowMs), true);
        pbU32(&w, 8, (uint32_t)m->nNodes, true);
        pbU32(&w, 9, m->rxDupes, true);
        pbU32(&w, 10, m->relayed, true);                     // num_tx_relay (0 as CLIENT_MUTE)
        pbU32(&w, 11, m->relayCancelled, true);              // (1.46)
        pbU32(&w, 12, st->heapTotal, true);
        pbU32(&w, 13, st->heapFree, true);
        pbU32(&w, 14, m->relayDropped + m->relayOverBudget, true);
        pbEnd(&w, s);
    }
    if (!w.ok) return;
    p.d.len = w.n;
    mtmPhonePush(m, &p);
}
