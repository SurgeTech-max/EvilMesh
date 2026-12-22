#include "meshlink.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "aes.h"
#include "sha256.h"

static const uint32_t BROADCAST = 0xffffffffu;
static const uint8_t FLAG_VIA_MQTT = 0x10;
static const int MAC_LEN = 8;
// The most a frame can carry: 255 - the 16-byte header - Data's 3 bytes of port and 3 of payload tag and length.
static const int PAYLOAD_MAX = ML_FRAME_MAX - ML_HEADER - 6;                              // 233 (what is read)
// (1.33) What is sent: at most 249 bytes on the air, Meshtastic's own largest packet (16-byte header + 233). A Meshtastic
// relay takes a reception that runs longer than that for a false alarm (RadioLibInterface::receiveDetected) and may
// start sending over the end of it.
static const int TX_PAYLOAD_MAX = ML_TX_FRAME_MAX - ML_HEADER - 6;                        // 227

static void put16(uint8_t* p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void put32(uint8_t* p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }
static uint16_t get16(const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static uint32_t get32(const uint8_t* p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }

static bool nameOk(const char* s) {
    const size_t n = strlen(s);
    if (n < 1 || n > (size_t)ML_NAME_MAX) return false;
    for (size_t i = 0; i < n; i++) {
        const char c = s[i];
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'))) return false;
    }
    return true;
}

bool mlWordOk(const char* w) {
    if (!w) return false;
    const size_t n = strlen(w);
    if (n < 4 || n > 16) return false;
    for (size_t i = 0; i < n; i++) if (w[i] <= 32 || w[i] > 126) return false;
    return true;
}

bool mlTextOk(const char* t) {
    if (!t) return false;
    const size_t n = strlen(t);
    if (n < 1 || n > (size_t)ML_TEXT_MAX) return false;
    for (size_t i = 0; i < n; i++) if (t[i] < 32 || t[i] > 126) return false;
    return true;
}

uint8_t mlChannelHash(const char* name, const uint8_t* key, size_t keyLen) {
    uint8_t h = 0;
    for (const char* p = name; *p; p++) h ^= (uint8_t)*p;
    for (size_t i = 0; i < keyLen; i++) h ^= key[i];
    return h;
}

float mlFrequencyMhz(const char* primaryChannelName) {
    uint32_t h = 5381;                                    // djb2, as in Meshtastic's RadioInterface
    for (const char* p = primaryChannelName; *p; p++) h = ((h << 5) + h) + (uint8_t)*p;
    const uint32_t slots = (uint32_t)lroundf((928.0f - 902.0f) / (ML_BW_KHZ / 1000.0f));     // 104 in the US band
    return 902.0f + ML_BW_KHZ / 2000.0f + (float)(h % slots) * (ML_BW_KHZ / 1000.0f);
}

void mlDeriveKeys(const char* word, MlKeys* out) {
    uint8_t base[32];
    pbkdf2Sha256((const uint8_t*)word, strlen(word), (const uint8_t*)ML_SALT, strlen(ML_SALT), 4096, base, sizeof(base));
    hmacSha256(base, sizeof(base), (const uint8_t*)"aes", 3, out->aes);
    hmacSha256(base, sizeof(base), (const uint8_t*)"mac", 3, out->mac);
    out->hash = mlChannelHash(ML_CHANNEL_NAME, out->aes, sizeof(out->aes));
    memset(base, 0, sizeof(base));
}

static void nonceFor(uint32_t from, uint32_t id, uint8_t nonce[16]) {
    memset(nonce, 0, 16);
    put32(nonce, id);
    put32(nonce + 8, from);
}

static void macOf(const MlKeys* k, uint32_t from, uint32_t id, const uint8_t* payload, int n, uint8_t out[MAC_LEN]) {
    uint8_t buf[8 + PAYLOAD_MAX], full[32];
    put32(buf, from);
    put32(buf + 4, id);
    memcpy(buf + 8, payload, (size_t)n);
    hmacSha256(k->mac, sizeof(k->mac), buf, (size_t)(8 + n), full);
    memcpy(out, full, MAC_LEN);
}

int mlEncode(const MlKeys* keys, const MlPacket* p, uint8_t* out, int cap) {
    if (!keys || !p || !out || !nameOk(p->name) || p->from == 0 || p->from == BROADCAST || p->id == 0 || p->hopLimit > 7 || p->hopStart > 7) return -1;
    uint8_t pl[PAYLOAD_MAX];
    int n = 0;
    const int nameLen = (int)strlen(p->name);
    pl[n++] = 'C';
    pl[n++] = 'T';
    pl[n++] = p->type;
    pl[n++] = (uint8_t)nameLen;
    memcpy(pl + n, p->name, (size_t)nameLen);
    n += nameLen;
    if (p->type == ML_TEXT) {
        if (!mlTextOk(p->text)) return -1;
        put16(pl + n, p->msgId);
        n += 2;
        const int tl = (int)strlen(p->text);
        if (n + tl + MAC_LEN > TX_PAYLOAD_MAX) return -1;
        memcpy(pl + n, p->text, (size_t)tl);
        n += tl;
    } else if (p->type == ML_NOTE) {
        const MlStamp& s = p->stamp;
        if (!mlTextOk(p->text) || (s.flags & ~ML_F_KNOWN) || ((s.flags & (ML_F_LOC | ML_F_UPDATE)) && !(s.flags & ML_F_POS))) return -1;
        if ((s.flags & ML_F_POS) && (s.latE7 < -900000000 || s.latE7 > 900000000 || s.lonE7 < -1800000000 || s.lonE7 > 1800000000)) return -1;
        put16(pl + n, p->msgId);
        pl[n + 2] = s.flags;
        n += 3;
        if (s.flags & ML_F_TIME) { put32(pl + n, s.sec); n += 4; }
        if (s.flags & ML_F_POS) { put32(pl + n, (uint32_t)s.latE7); put32(pl + n + 4, (uint32_t)s.lonE7); n += 8; }
        if (s.flags & ML_F_SEEN) {
            if (p->nMore < 1 || p->nMore > ML_SEEN_MAX || p->ackFrom == 0) return -1;
            put32(pl + n, p->ackFrom);
            pl[n + 4] = p->nMore;
            n += 5;
            for (int i = 0; i < p->nMore; i++) { put16(pl + n, p->more[i]); n += 2; }
        }
        const int tl = (int)strlen(p->text);
        if (n + tl + MAC_LEN > TX_PAYLOAD_MAX) return -1;          // checked before writing: a long note with a place does not fit
        memcpy(pl + n, p->text, (size_t)tl);
        n += tl;
    } else if (p->type == ML_ACK) {
        if (p->nMore > ML_ACK_MORE) return -1;
        put32(pl + n, p->ackFrom);
        put16(pl + n + 4, p->msgId);
        n += 6;
        for (int i = 0; i < p->nMore; i++) { put16(pl + n, p->more[i]); n += 2; }
    } else {
        return -1;
    }
    macOf(keys, p->from, p->id, pl, n, pl + n);
    n += MAC_LEN;
    // protobuf Data { portnum = 256 (PRIVATE_APP); payload = pl }
    uint8_t data[5 + 2 + PAYLOAD_MAX];
    int d = 0;
    data[d++] = 0x08;
    data[d++] = 0x80;
    data[d++] = 0x02;
    data[d++] = 0x12;
    if (n < 128) data[d++] = (uint8_t)n;
    else { data[d++] = (uint8_t)(0x80 | (n & 0x7f)); data[d++] = (uint8_t)(n >> 7); }
    memcpy(data + d, pl, (size_t)n);
    d += n;
    if (cap < ML_HEADER + d || ML_HEADER + d > ML_TX_FRAME_MAX) return -1;
    put32(out, BROADCAST);
    put32(out + 4, p->from);
    put32(out + 8, p->id);
    out[12] = (uint8_t)((p->hopLimit & 7) | ((p->hopStart & 7) << 5));
    out[13] = keys->hash;
    out[14] = 0;                                          // no next-hop preference
    out[15] = (uint8_t)p->from;                           // relay node: the last byte of the sender's number
    uint8_t nonce[16];
    nonceFor(p->from, p->id, nonce);
    aesCtr(keys->aes, sizeof(keys->aes), nonce, data, (size_t)d);
    memcpy(out + ML_HEADER, data, (size_t)d);
    return ML_HEADER + d;
}

bool mlDecode(const MlKeys* keys, const uint8_t* in, int len, MlPacket* out) {
    if (!keys || !in || !out || len < ML_HEADER + 5 + 4 + 1 + MAC_LEN || len > ML_FRAME_MAX) return false;
    if (get32(in) != BROADCAST || in[13] != keys->hash || (in[12] & FLAG_VIA_MQTT)) return false;
    MlPacket p;
    memset(&p, 0, sizeof(p));
    p.from = get32(in + 4);
    p.id = get32(in + 8);
    p.hopLimit = in[12] & 7;
    p.hopStart = (in[12] >> 5) & 7;
    if (p.from == 0 || p.from == BROADCAST || p.id == 0) return false;
    uint8_t data[ML_FRAME_MAX];
    const int d = len - ML_HEADER;
    memcpy(data, in + ML_HEADER, (size_t)d);
    uint8_t nonce[16];
    nonceFor(p.from, p.id, nonce);
    aesCtr(keys->aes, sizeof(keys->aes), nonce, data, (size_t)d);
    // protobuf Data, exactly as mlEncode writes it: portnum 256, then the payload, and nothing else. Being exact
    // means every byte after the header is either fixed or covered by the checksum, so no changed packet passes.
    if (d < 5 || data[0] != 0x08 || data[1] != 0x80 || data[2] != 0x02 || data[3] != 0x12) return false;
    int at = 5, n = data[4];
    if (n & 0x80) {
        if (d < 6 || (data[5] & 0x80)) return false;
        n = (n & 0x7f) | (data[5] << 7);
        if (n < 128) return false;                       // (a short length written the long way)
        at = 6;
    }
    if (at + n != d || n < 4 + 1 + MAC_LEN || n > PAYLOAD_MAX) return false;
    const uint8_t* pl = data + at;
    uint8_t mac[MAC_LEN];
    macOf(keys, p.from, p.id, pl, n - MAC_LEN, mac);
    uint8_t diff = 0;
    for (int i = 0; i < MAC_LEN; i++) diff |= (uint8_t)(mac[i] ^ pl[n - MAC_LEN + i]);
    if (diff) return false;
    n -= MAC_LEN;
    if (pl[0] != 'C' || pl[1] != 'T') return false;
    p.type = pl[2];
    const int nameLen = pl[3];
    if (nameLen < 1 || nameLen > ML_NAME_MAX || 4 + nameLen > n) return false;
    memcpy(p.name, pl + 4, (size_t)nameLen);
    if ((int)strlen(p.name) != nameLen || !nameOk(p.name)) return false;
    const uint8_t* r = pl + 4 + nameLen;
    const int rest = n - 4 - nameLen;
    if (p.type == ML_TEXT) {
        const int tl = rest - 2;
        if (tl < 1 || tl > ML_TEXT_MAX) return false;
        p.msgId = get16(r);
        memcpy(p.text, r + 2, (size_t)tl);
        if ((int)strlen(p.text) != tl || !mlTextOk(p.text)) return false;
    } else if (p.type == ML_NOTE) {
        if (rest < 3 + 1) return false;
        p.msgId = get16(r);
        const uint8_t fl = r[2];
        if ((fl & ~ML_F_KNOWN) || ((fl & (ML_F_LOC | ML_F_UPDATE)) && !(fl & ML_F_POS))) return false;
        int off = 3;
        p.stamp.flags = fl;
        if (fl & ML_F_TIME) {
            if (rest < off + 4) return false;
            p.stamp.sec = get32(r + off);
            off += 4;
        }
        if (fl & ML_F_POS) {
            if (rest < off + 8) return false;
            p.stamp.latE7 = (int32_t)get32(r + off);
            p.stamp.lonE7 = (int32_t)get32(r + off + 4);
            off += 8;
            if (p.stamp.latE7 < -900000000 || p.stamp.latE7 > 900000000 || p.stamp.lonE7 < -1800000000 || p.stamp.lonE7 > 1800000000) return false;
        }
        if (fl & ML_F_SEEN) {
            if (rest < off + 5) return false;
            p.ackFrom = get32(r + off);
            p.nMore = r[off + 4];
            off += 5;
            if (p.ackFrom == 0 || p.nMore < 1 || p.nMore > ML_SEEN_MAX || rest < off + 2 * p.nMore) return false;
            for (int i = 0; i < p.nMore; i++) p.more[i] = get16(r + off + 2 * i);
            off += 2 * p.nMore;
        }
        const int tl = rest - off;
        if (tl < 1 || tl > ML_TEXT_MAX) return false;
        memcpy(p.text, r + off, (size_t)tl);
        if ((int)strlen(p.text) != tl || !mlTextOk(p.text)) return false;
    } else if (p.type == ML_ACK) {
        if (rest < 6 || rest > 6 + 2 * ML_ACK_MORE || (rest & 1)) return false;
        p.ackFrom = get32(r);
        p.msgId = get16(r + 4);
        p.nMore = (uint8_t)((rest - 6) / 2);
        for (int i = 0; i < p.nMore; i++) p.more[i] = get16(r + 6 + 2 * i);
    } else {
        return false;
    }
    *out = p;
    return true;
}

// ------------------------------------------------------------------ the send / confirm engine
static uint32_t rnd(MlNode* n, uint32_t range) {
    n->rng ^= n->rng << 13;
    n->rng ^= n->rng >> 17;
    n->rng ^= n->rng << 5;
    return range ? n->rng % range : n->rng;
}
static bool due(uint32_t now, uint32_t when) { return (int32_t)(now - when) >= 0; }

void mlInit(MlNode* n, const MlKeys* keys, uint32_t num, const char* name, uint32_t seed, uint32_t nowMs) {
    memset(n, 0, sizeof(*n));
    n->keys = *keys;
    n->num = (num == 0 || num == BROADCAST) ? 0x43540001u : num;
    strncpy(n->name, name, ML_NAME_MAX);
    n->rng = seed ? seed : 0x9e3779b9u;
    n->nextMsgId = (uint16_t)(1 + rnd(n, 60000));
    n->lastTxMs = nowMs;
    n->hopLimit = ML_HOPS;
    n->heldWaitMs = ML_HELD_FIRST_MS;
    n->heldNextMs = nowMs + ML_HELD_FIRST_MS;
}

bool mlSetHops(MlNode* n, int hops) {
    if (hops < 1 || hops > ML_HOPS_MAX) return false;
    n->hopLimit = (uint8_t)hops;
    return true;
}

// still to be delivered: being tried, or waiting to be tried again by itself
static bool stillGoing(const MlMsg* m) {
    return m->mine && (m->state == ML_PENDING || (m->state == ML_FAILED && !m->noHold && m->holds < ML_HOLDS));
}

static MlMsg* addMsg(MlNode* n) {
    if (n->nMsg == ML_MSGS) {                             // full: the oldest goes, but not one still to be delivered (1.29.2)
        int out = 0;
        while (out < ML_MSGS && stillGoing(&n->msgs[out])) out++;
        if (out == ML_MSGS) { out = 0; if (n->msgs[0].mine) n->waitingLost++; }   // (1.46: counted, so that it is said)
        memmove(&n->msgs[out], &n->msgs[out + 1], sizeof(MlMsg) * (size_t)(ML_MSGS - 1 - out));
        n->nMsg--;
    }
    MlMsg* m = &n->msgs[n->nMsg++];
    memset(m, 0, sizeof(*m));
    return m;
}

double mlStampJd(uint32_t sec) { return 2460310.5 + sec / 86400.0; }
uint32_t mlJdToStampSec(double jd) {
    const double s = (jd - 2460310.5) * 86400.0;
    return (s < 0 || s > 4294967295.0) ? 0u : (uint32_t)(s + 0.5);
}

int mlSendText(MlNode* n, const char* text, uint32_t nowMs) { return mlSendNote(n, text, nullptr, nowMs); }

int mlNoteRoom(const char* name, uint8_t flags) {
    const int fixed = 4 + (int)strlen(name ? name : "") + 3 + ((flags & ML_F_TIME) ? 4 : 0) + ((flags & ML_F_POS) ? 8 : 0) + MAC_LEN;
    const int room = TX_PAYLOAD_MAX - fixed;
    return room < ML_TEXT_MAX ? room : ML_TEXT_MAX;
}

int mlSendNote(MlNode* n, const char* text, const MlStamp* stamp, uint32_t nowMs) {
    if (!mlTextOk(text) || (int)strlen(text) > mlNoteRoom(n->name, stamp ? stamp->flags : 0)) return -1;
    if (n->nMsg == ML_MSGS && !(stamp && (stamp->flags & ML_F_SOS))) {   // (1.46) thirty waiting: refused, not one of them lost
        int k = 0;
        while (k < ML_MSGS && stillGoing(&n->msgs[k])) k++;
        if (k == ML_MSGS) return -2;
    }
    MlMsg* m = addMsg(n);
    if (stamp) m->stamp = *stamp;
    m->state = ML_PENDING;
    m->mine = true;
    snprintf(m->name, sizeof(m->name), "%s", n->name);
    snprintf(m->text, sizeof(m->text), "%s", text);
    m->fromNum = n->num;
    m->msgId = n->nextMsgId++;
    m->atMs = nowMs;
    m->nextMs = nowMs;
    m->sendsMax = ML_SENDS;
    return n->nMsg - 1;
}

bool mlSendUpdate(MlNode* n, const MlStamp* stamp, uint32_t nowMs) {
    (void)nowMs;
    if (!stamp || !(stamp->flags & ML_F_POS)) return false;
    n->update.due = true;
    n->update.msgId = n->nextMsgId++;
    n->update.stamp = *stamp;
    n->update.stamp.flags = (uint8_t)((stamp->flags & (ML_F_TIME | ML_F_POS)) | ML_F_UPDATE);
    return true;
}

bool mlResend(MlNode* n, int index, uint32_t nowMs) {
    if (index < 0 || index >= n->nMsg) return false;
    MlMsg* m = &n->msgs[index];
    if (!m->mine || m->state != ML_FAILED) return false;
    m->state = ML_PENDING;
    m->sends = 0;
    m->sendsMax = ML_SENDS;                                 // r: a full round of tries
    m->nextMs = nowMs;
    return true;
}

static int seenAt(const MlNode* n, uint32_t from, uint16_t msgId) {
    for (int i = 0; i < n->nSeen; i++) if (n->seen[i].from == from && n->seen[i].msgId == msgId) return i;
    return -1;
}
static int noteSeen(MlNode* n, uint32_t from, uint16_t msgId) {
    const int cap = (int)(sizeof(n->seen) / sizeof(n->seen[0]));
    const int i = n->nSeen < cap ? n->nSeen++ : n->seenAt;
    n->seenAt = (i + 1) % cap;
    n->seen[i].from = from;
    n->seen[i].msgId = msgId;
    n->seen[i].acked = false;
    n->seen[i].ackedMs = 0;
    n->seen[i].pktId = 0;
    return i;
}

void mlRestore(MlNode* n, const MlMsg* src) {
    MlMsg* m = addMsg(n);
    *m = *src;
    m->name[ML_NAME_MAX] = 0;
    m->text[ML_TEXT_MAX] = 0;
    m->sends = 0;
    m->sendsMax = ML_SENDS;
    if (m->mine) {
        m->fromNum = n->num;
        // (1.46) numbers go on from the last one on the card, well clear of what position updates may have used since. A random
        // place (1.29.2) came back into the 128 the other side remembers once in some 350 restarts: that text was lost.
        n->nextMsgId = (uint16_t)(m->msgId + ML_ID_GAP);
        m->noHold = true;                                   // from before the restart: its age is not known here, never sent again by itself
        if (m->state == ML_PENDING || m->state == ML_RECEIVED) m->state = ML_FAILED;
    } else {
        m->state = ML_RECEIVED;
        if (seenAt(n, m->fromNum, m->msgId) < 0) noteSeen(n, m->fromNum, m->msgId);
    }
}

void mlClear(MlNode* n) { n->nMsg = 0; }           // (what was shown stays remembered: a late copy does not come back)

// A confirmation for this message, unless one is already waiting or went out in the last five seconds
// (the same packet often arrives twice: directly and passed on).
static bool isNewPeer(const MlNode* n, uint32_t num) {
    for (int i = 0; i < n->nNewPeers; i++) if (n->newPeers[i] == num) return true;
    return false;
}
// (1.33) A packet id whose low 16 bits are a checksum of the sender's number and its high 16 bits: a sign, invisible to
// older firmware and to Meshtastic nodes (to them an id is just a number), that the sender is on 1.33 or later and reads
// names riding on notes. A random id passes by chance once in 65,536.
static uint16_t idSig(uint32_t from, uint16_t hi) {
    uint32_t h = from ^ ((uint32_t)hi * 0x9E3779B1u) ^ 0x4E473133u;
    h ^= h >> 16; h *= 0x7FEB352Du; h ^= h >> 15; h *= 0x846CA68Bu; h ^= h >> 16;
    return (uint16_t)h;
}
uint32_t mlSignedId(uint32_t from, uint32_t r) {
    const uint16_t hi = (uint16_t)(r >> 16);
    return ((uint32_t)hi << 16) | idSig(from, hi);
}
bool mlIdSigned(uint32_t from, uint32_t id) { return (uint16_t)id == idSig(from, (uint16_t)(id >> 16)); }
bool mlPeerSeesAlong(const MlNode* n, uint32_t peer) {
    for (int i = 0; i < n->nAlongPeers; i++) if (n->alongPeers[i] == peer) return true;
    return false;
}
static void noteAlongPeer(MlNode* n, uint32_t peer) {
    if (mlPeerSeesAlong(n, peer)) return;
    const int cap = (int)(sizeof(n->alongPeers) / sizeof(n->alongPeers[0]));
    const int i = n->nAlongPeers < cap ? n->nAlongPeers++ : n->alongPeerAt;
    n->alongPeerAt = (i + 1) % cap;
    n->alongPeers[i] = peer;
}
// The messages named are this device's: they are delivered (a confirmation, or names riding on a note).
static void markDelivered(MlNode* n, const uint16_t* ids, int nIds, uint32_t now) {
    for (int q = 0; q < nIds; q++) {
        for (int i = n->nMsg - 1; i >= 0; i--) {
            MlMsg* m = &n->msgs[i];
            if (!m->mine || m->msgId != ids[q]) continue;
            if (m->state != ML_DELIVERED && n->nAckedNow < (int)(sizeof(n->ackedNow) / sizeof(n->ackedNow[0]))) n->ackedNow[n->nAckedNow++] = ids[q];
            m->state = ML_DELIVERED;
            n->heldWaitMs = ML_HELD_FIRST_MS;             // the link works: the next waiting message follows in a few seconds
            n->heldNextMs = now + 4000u + rnd(n, 4000);
            n->drainUntilMs = now + 120000u;
            n->drainOn = true;
            break;
        }
    }
}
static void queueAck(MlNode* n, int seenIdx, uint32_t to, uint16_t msgId, uint32_t now, bool viaNodes) {
    const int cap = (int)(sizeof(n->acks) / sizeof(n->acks[0]));
    for (int i = 0; i < cap; i++) if (n->acks[i].used && n->acks[i].to == to && n->acks[i].msgId == msgId) return;
    if (n->seen[seenIdx].acked && (uint32_t)(now - n->seen[seenIdx].ackedMs) < 5000u) return;
    int slot = -1;
    for (int i = 0; i < cap && slot < 0; i++) if (!n->acks[i].used) slot = i;
    for (int i = 0; i < cap && slot < 0; i++) if (n->acks[i].sent) slot = i;       // full: one whose first copy has gone
    if (slot < 0) slot = 0;
    n->acks[slot].sent = 0;
    n->acks[slot].used = true;
    n->acks[slot].to = to;
    n->acks[slot].msgId = msgId;
    n->acks[slot].dueMs = now + ML_ACK_WAIT_MS + rnd(n, ML_ACK_SPREAD_MS);       // after the nodes around have passed the text on
    n->acks[slot].again = viaNodes ? ML_T_ACK_COPIES - 1 : 0;     // (1.29.4) came through other nodes: a second copy follows
    n->seen[seenIdx].acked = true;
    n->seen[seenIdx].ackedMs = now;
}

static bool heldOk(const MlMsg* m, uint32_t now) {
    return m->mine && m->state == ML_FAILED && !m->noHold && m->holds < ML_HOLDS && (uint32_t)(now - m->atMs) < ML_HOLD_MS;
}
// how long a waiting message waits after its last try: 2, 4, 8, then 15 minutes
static uint32_t heldBackoff(const MlNode* n, const MlMsg* m, uint32_t now) {
    const uint32_t w = ML_HELD_FIRST_MS << (m->holds < 3 ? m->holds : 3);
    // while the other side is heard: every 2 minutes for the first ten tries, then every 5 (1.29.4)
    const uint32_t cap = n->heard && (uint32_t)(now - n->heardMs) < ML_HEARD_RECENT_MS ? (m->holds < 10 ? ML_HELD_HEARD_MAX_MS : 300000u) : ML_HELD_MAX_MS;
    return w < cap ? w : cap;
}
// the waiting message to try next: of those due (or all, when `anyDue`), the one tried longest ago (of equals, the oldest)
static MlMsg* pickHeld(MlNode* n, uint32_t now, bool anyDue = true) {
    MlMsg* pick = nullptr;
    for (int i = 0; i < n->nMsg; i++) {
        MlMsg* m = &n->msgs[i];
        if (!heldOk(m, now) || (!anyDue && !due(now, m->triedMs + heldBackoff(n, m, now)))) continue;
        if (!pick || (uint32_t)(now - m->triedMs) > (uint32_t)(now - pick->triedMs)) pick = m;
    }
    return pick;
}
static bool anyPending(const MlNode* n) {
    for (int i = 0; i < n->nMsg; i++) if (n->msgs[i].mine && n->msgs[i].state == ML_PENDING && !n->msgs[i].noHold) return true;   // (1.46: a ping is no reason to wait)
    return false;
}
static void resumeOne(MlNode* n, MlMsg* m, uint32_t at) {
    m->state = ML_PENDING;
    m->sends = 0;
    m->sendsMax = 1;
    m->holds++;
    m->nextMs = at;
    n->resumed++;
    n->lastResumeMs = at;
    n->resumedAny = true;
}
// a message already in the conversation (the list of what was seen may have rolled over since: a held try can come hours later)
static bool inConversation(const MlNode* n, uint32_t from, uint16_t msgId) {
    for (int i = 0; i < n->nMsg; i++) if (!n->msgs[i].mine && n->msgs[i].fromNum == from && n->msgs[i].msgId == msgId) return true;
    return false;
}

MlRx mlOnReceive(MlNode* n, const uint8_t* buf, int len, int rssi, float snr, uint32_t now) {
    MlPacket p;
    n->nAckedNow = 0;
    if (!mlDecode(&n->keys, buf, len, &p)) { n->rxBad++; return MLX_BAD; }
    const bool upd = p.type == ML_NOTE && (p.stamp.flags & ML_F_UPDATE);
    n->lastRx.type = upd ? ML_UPDATE_TX : p.type == ML_NOTE ? (uint8_t)ML_TEXT : (uint8_t)p.type;     // a note is a text with a time and a place
    n->lastRx.from = p.from;
    n->lastRx.msgId = p.msgId;
    n->lastRx.hops = (uint8_t)(p.hopStart >= p.hopLimit ? p.hopStart - p.hopLimit : 0);
    n->lastRx.relay = buf[15];
    n->lastRx.rssi = (int16_t)rssi;
    n->lastRx.snr = snr;
    n->lastRx.forMe = p.type == ML_ACK && p.ackFrom == n->num;
    n->lastRx.stamp = p.stamp;
    if (p.from == n->num) return MLX_OWN;                 // our own packet, passed on by a node
    n->lastPeer = p.from;                                 // (1.33) the other device heard last (not our own echo)
    n->rxOk++;
    if (mlIdSigned(p.from, p.id)) noteAlongPeer(n, p.from);
    if (p.type == ML_NOTE && (p.stamp.flags & ML_F_SEEN)) {   // (1.33) confirmations riding on a text or an update
        noteAlongPeer(n, p.from);
        if (p.ackFrom == n->num) markDelivered(n, p.more, p.nMore, now);
    }
    p.stamp.flags &= (uint8_t)~ML_F_SEEN;                  // (a detail of delivery: not part of the message kept)
    n->lastRx.stamp.flags &= (uint8_t)~ML_F_SEEN;
    // the other side is there again: one waiting message goes out again soon (one try; 3 to 15 s at random, so that two
    // Cardputers that hear each other at the same moment do not answer at the same moment). Not while one of this
    // device's texts is still being tried, and at most once a minute this way (1.29.1, the field test of 16 December).
    if (!anyPending(n) && !(n->resumedAny && (uint32_t)(now - n->lastResumeMs) < ML_RESUME_GAP_MS)) {
        MlMsg* pick = pickHeld(n, now);
        if (pick) {
            const uint32_t at = now + 3000u + rnd(n, 12000);
            resumeOne(n, pick, at);
            const uint32_t next = at + ML_PACE_MS + rnd(n, ML_PACE_SPREAD_MS);          // and the timer not within a minute of it
            if ((int32_t)(n->heldNextMs - next) < 0) n->heldNextMs = next;
        }
    }
    n->heard = true;
    n->heardMs = now;
    n->rssi = (int16_t)rssi;
    n->heardHops = (uint8_t)(p.hopStart >= p.hopLimit ? p.hopStart - p.hopLimit : 0);
    memcpy(n->heardName, p.name, sizeof(n->heardName));
    if (upd) {                                            // where the other one is: no confirmation, not in the conversation
        const int cap = (int)(sizeof(n->upd) / sizeof(n->upd[0]));
        for (int i = 0; i < n->nUpd; i++) if (n->upd[i].from == p.from && n->upd[i].msgId == p.msgId) return MLX_POS_AGAIN;
        const int i = n->nUpd < cap ? n->nUpd++ : n->updAt;      // (kept apart from the texts: 1.29.2)
        n->updAt = (i + 1) % cap;
        n->upd[i].from = p.from;
        n->upd[i].msgId = p.msgId;
        n->peerOld = false;
        return MLX_POS;
    }
    if (p.type == ML_TEXT || p.type == ML_NOTE) {
        n->peerOld = p.type == ML_TEXT;
        int s = seenAt(n, p.from, p.msgId);
        const bool again = s >= 0 || inConversation(n, p.from, p.msgId);
        if (s < 0) s = noteSeen(n, p.from, p.msgId);
        // a relay's copy of a try already confirmed carries the same packet id: no second confirmation (1.29.1). A new
        // try has a new id: the sender did not get the confirmation, so it goes again.
        if (again && n->seen[s].acked && n->seen[s].pktId == p.id) return MLX_DUP;
        queueAck(n, s, p.from, p.msgId, now, p.hopStart > p.hopLimit);
        n->seen[s].pktId = p.id;
        if (again) return MLX_DUP;
        MlMsg* m = addMsg(n);
        m->state = ML_RECEIVED;
        memcpy(m->name, p.name, sizeof(m->name));
        memcpy(m->text, p.text, sizeof(m->text));
        m->fromNum = p.from;
        m->msgId = p.msgId;
        m->atMs = now;
        m->hops = n->heardHops;
        m->stamp = p.stamp;
        return MLX_TEXT;
    }
    if (p.nMore && !isNewPeer(n, p.from)) {                   // it sends names: it reads them too (1.29.4)
        const int cap = (int)(sizeof(n->newPeers) / sizeof(n->newPeers[0]));
        const int i = n->nNewPeers < cap ? n->nNewPeers++ : n->newPeerAt;
        n->newPeerAt = (i + 1) % cap;
        n->newPeers[i] = p.from;
    }
    if (p.ackFrom == n->num) {
        uint16_t ids[1 + ML_ACK_MORE];                      // the one it is for, and the others it names (1.29.4)
        ids[0] = p.msgId;
        for (int q = 0; q < p.nMore; q++) ids[1 + q] = p.more[q];
        markDelivered(n, ids, 1 + p.nMore, now);
    }
    return MLX_ACK;
}

// (1.33) Names riding on a note: the latest messages received from the device heard last, if it reads them. Tried
// with the names first; a note too long for them goes without (so the room for text does not shrink).
static bool addSeen(MlNode* n, MlPacket* p) {
    const int nSeenCap = (int)(sizeof(n->seen) / sizeof(n->seen[0]));
    if (n->nSeen == 0) return false;
    const int last = ((n->nSeen < nSeenCap ? n->nSeen : n->seenAt) - 1 + nSeenCap) % nSeenCap;
    const uint32_t peer = n->seen[last].from;
    if (!mlPeerSeesAlong(n, peer)) return false;
    p->ackFrom = peer;
    p->nMore = 0;
    for (int k = 1; k <= n->nSeen && k <= nSeenCap && p->nMore < ML_SEEN_MAX; k++) {
        const int j = ((n->nSeen < nSeenCap ? n->nSeen : n->seenAt) - k + nSeenCap) % nSeenCap;
        if (n->seen[j].from == peer) p->more[p->nMore++] = n->seen[j].msgId;
    }
    if (p->nMore == 0) return false;
    p->stamp.flags |= ML_F_SEEN;
    return true;
}
static int emit(MlNode* n, MlPacket* p, uint32_t now, uint8_t* out, int cap);
static int emitNote(MlNode* n, MlPacket* p, uint32_t now, uint8_t* out, int cap) {
    // (1.33) the SOS flag only to a device known to read it (the one heard last); otherwise the text alone goes
    if ((p->stamp.flags & ML_F_SOS) && !(n->lastPeer && mlPeerSeesAlong(n, n->lastPeer))) p->stamp.flags &= (uint8_t)~ML_F_SOS;
    MlPacket q = *p;
    if (addSeen(n, &q)) {
        const int len = emit(n, &q, now, out, cap);
        if (len > 0) { *p = q; return len; }
    }
    p->stamp.flags &= (uint8_t)~ML_F_SEEN;
    p->nMore = 0;
    p->ackFrom = 0;
    return emit(n, p, now, out, cap);
}
static int emit(MlNode* n, MlPacket* p, uint32_t now, uint8_t* out, int cap) {
    p->from = n->num;
    do { p->id = mlSignedId(p->from, rnd(n, 0)); } while (p->id == 0);    // a new packet id every time: nodes pass an id on only once
    p->hopLimit = n->hopLimit;
    p->hopStart = n->hopLimit;
    memcpy(p->name, n->name, sizeof(p->name));
    const int len = mlEncode(&n->keys, p, out, cap);
    if (len <= 0) return 0;
    n->lastTxMs = now;
    n->txGapMs = ML_TX_GAP_MS + (p->type == ML_ACK ? 0 : ML_TEXT_GAP_MS) + rnd(n, 1500);    // (a random part: two devices do not keep colliding)
    n->sentAny = true;
    n->txCount++;
    return len;
}

// mlNextTx()'s decisions in the same order, on what the states would be after its first step, changing nothing.
// (test_tx_due_matches_next_tx checks the two agree.)
bool mlTxDue(const MlNode* n, uint32_t now) {
    auto failsNow = [&](const MlMsg* m) { return m->mine && m->state == ML_PENDING && m->sends >= m->sendsMax && due(now, m->nextMs); };
    bool pending = false, anyHeld = false;
    for (int i = 0; i < n->nMsg; i++) {
        const MlMsg* m = &n->msgs[i];
        if (m->mine && m->state == ML_PENDING && !m->noHold && !failsNow(m)) pending = true;
    }
    const bool draining = n->drainOn && (int32_t)(n->drainUntilMs - now) > 0;
    bool resume = false;
    for (int i = 0; i < n->nMsg; i++) {
        const MlMsg* m = &n->msgs[i];
        MlMsg v = *m;
        if (failsNow(m)) v.state = ML_FAILED;
        if (!heldOk(&v, now)) continue;
        anyHeld = true;
        if (draining || due(now, v.triedMs + heldBackoff(n, &v, now))) resume = true;
    }
    resume = resume && anyHeld && !pending && due(now, n->heldNextMs);
    if (n->sentAny && (uint32_t)(now - n->lastTxMs) < n->txGapMs) return false;
    if (resume) return true;
    const int nAck = (int)(sizeof(n->acks) / sizeof(n->acks[0]));
    for (int i = 0; i < nAck; i++) if (n->acks[i].used && due(now, n->acks[i].dueMs)) return true;
    if (n->update.due) return true;
    for (int i = 0; i < n->nMsg; i++) {
        const MlMsg* m = &n->msgs[i];
        if (m->mine && m->state == ML_PENDING && m->sends < m->sendsMax && due(now, m->nextMs)) return true;
    }
    return false;
}

bool mlLbtHold(MlLbt* l, bool due, bool arriving, uint32_t now) {
    if (!due) { l->holding = l->backing = false; return false; }
    if (!arriving && !l->holding) return false;
    if (!l->holding) { l->holding = true; l->sinceMs = now; }
    const bool inTime = (uint32_t)(now - l->sinceMs) < (l->maxMs ? l->maxMs : ML_LBT_MAX_MS);
    if (arriving) {
        l->backing = false;
        if (!inTime) l->capped = true;
        return inTime;
    }
    if (l->backoffMs && !l->backing) { l->backing = true; l->freeAtMs = now + l->backoffMs; }
    if (inTime && mlLbtBacking(l, now)) return true;
    l->holding = l->backing = false;
    return false;
}
void mlLbtSent(MlLbt* l) { l->holding = l->backing = false; }
bool mlLbtBacking(const MlLbt* l, uint32_t now) { return l->backing && (int32_t)(l->freeAtMs - now) > 0; }

bool mlSenseBusy(MlSense* s, bool header, bool preamble, uint32_t headerMs, uint32_t now) {
    if (header) { s->seen = false; return true; }
    if (!preamble) { s->seen = false; return false; }
    if (!s->seen) { s->seen = true; s->sinceMs = now; }
    return (uint32_t)(now - s->sinceMs) < headerMs;
}

int mlNextTx(MlNode* n, uint32_t now, uint8_t* out, int cap) {
    for (int i = 0; i < n->nMsg; i++) {                   // the last wait is over: not delivered
        MlMsg* m = &n->msgs[i];
        if (m->mine && m->state == ML_PENDING && m->sends >= m->sendsMax && due(now, m->nextMs)) m->state = ML_FAILED;
    }
    {   // waiting messages are tried again by themselves, one at a time, each backing off on its own (1.29.2)
        const bool draining = n->drainOn && (int32_t)(n->drainUntilMs - now) > 0;
        if (!draining) n->drainOn = false;
        if (!pickHeld(n, now)) { n->heldWaitMs = ML_HELD_FIRST_MS; n->heldNextMs = now + ML_HELD_FIRST_MS; }
        else if (!anyPending(n) && due(now, n->heldNextMs)) {
            MlMsg* h = pickHeld(n, now, draining);     // (none due yet: wait for one)
            if (h) {
                resumeOne(n, h, now);
                n->resumedByTimer++;
                if (n->heard && (uint32_t)(now - n->heardMs) < ML_HEARD_RECENT_MS) {   // the other side is about: take turns
                    n->heldWaitMs = ML_HELD_FIRST_MS;
                    n->heldNextMs = now + ML_PACE_MS + rnd(n, ML_PACE_SPREAD_MS);
                } else {                                                      // not heard lately: back off
                    n->heldNextMs = now + n->heldWaitMs + rnd(n, n->heldWaitMs / 4);
                    n->heldWaitMs = n->heldWaitMs * 2 > ML_HELD_MAX_MS ? ML_HELD_MAX_MS : n->heldWaitMs * 2;
                }
            }
        }
    }
    if (n->sentAny && (uint32_t)(now - n->lastTxMs) < n->txGapMs) return 0;
    MlPacket p;
    memset(&p, 0, sizeof(p));
    const int nAck = (int)(sizeof(n->acks) / sizeof(n->acks[0]));
    for (int i = 0; i < nAck; i++) {
        if (!n->acks[i].used || !due(now, n->acks[i].dueMs)) continue;
        const bool later = n->acks[i].sent > 0;
        if (n->acks[i].again) { n->acks[i].again--; n->acks[i].sent++; n->acks[i].dueMs = now + 8000u + rnd(n, 8000); }    // a second copy later
        else n->acks[i].used = false;
        p.type = ML_ACK;
        p.ackFrom = n->acks[i].to;
        p.msgId = n->acks[i].msgId;
        // and the other texts received lately from the same sender, newest first (1.29.4): one confirmation that gets
        // through settles them all. Firmware before 1.29.4 reads only a plain confirmation, so the first copy carries
        // names only for a device known to be on 1.29.4; a later copy always does (at least its own again, which shows
        // the other side that this device is on 1.29.4).
        if (later || isNewPeer(n, p.ackFrom)) {
            const int nSeenCap = (int)(sizeof(n->seen) / sizeof(n->seen[0]));
            for (int k = 1; k <= n->nSeen && p.nMore < ML_ACK_MORE; k++) {
                const int j = ((n->nSeen < nSeenCap ? n->nSeen : n->seenAt) - k + nSeenCap) % nSeenCap;
                if (n->seen[j].from != p.ackFrom || n->seen[j].msgId == p.msgId) continue;
                p.more[p.nMore++] = n->seen[j].msgId;
                n->seen[j].acked = true;
                n->seen[j].ackedMs = now;
                for (int q = 0; q < nAck; q++) if (n->acks[q].used && n->acks[q].to == p.ackFrom && n->acks[q].msgId == n->seen[j].msgId) n->acks[q].used = false;
            }
            if (later && p.nMore == 0) p.more[p.nMore++] = p.msgId;
        }
        n->lastTx.type = ML_ACK;
        n->lastTx.msgId = p.msgId;
        n->lastTx.tryNo = 0;
        n->lastTx.ackTo = p.ackFrom;
        n->lastTx.holds = 0;
        return emit(n, &p, now, out, cap);
    }
    if (n->update.due) {                                  // a position update: once, whatever happens
        n->update.due = false;
        p.type = ML_NOTE;
        p.msgId = n->update.msgId;
        p.stamp = n->update.stamp;
        strcpy(p.text, ML_LOCATION_TEXT);
        n->lastTx.type = ML_UPDATE_TX;
        n->lastTx.msgId = p.msgId;
        n->lastTx.tryNo = 1;
        n->lastTx.ackTo = 0;
        n->lastTx.holds = 0;
        return emitNote(n, &p, now, out, cap);
    }
    for (int i = 0; i < n->nMsg; i++) {
        MlMsg* m = &n->msgs[i];
        if (!m->mine || m->state != ML_PENDING || m->sends >= m->sendsMax || !due(now, m->nextMs)) continue;
        p.type = ML_NOTE;                                  // from 1.26 every text says when and where it was written
        p.msgId = m->msgId;
        p.stamp = m->stamp;
        memcpy(p.text, m->text, sizeof(p.text));
        const int len = emitNote(n, &p, now, out, cap);
        if (len <= 0) { m->state = ML_FAILED; return 0; }
        m->sends++;
        m->triedMs = now;
        n->lastTx.type = ML_TEXT;
        n->lastTx.msgId = m->msgId;
        n->lastTx.tryNo = m->sends;
        n->lastTx.ackTo = 0;
        n->lastTx.holds = m->holds;
        m->nextMs = now + (m->sends == 1 ? ML_RETRY1_MS : ML_RETRY2_MS) + rnd(n, 3000);     // gentle: this is other people's network
        return len;
    }
    return 0;
}

// ------------------------------------------------------------------ the conversation on the card
static char stateChar(uint8_t st) { return st == ML_RECEIVED ? 'R' : st == ML_PENDING ? 'P' : st == ML_DELIVERED ? 'D' : 'F'; }

int mlLogMsg(char* out, size_t cap, const MlMsg* m) {
    int n = snprintf(out, cap, "M\t%.6f\t%c\t%08lx\t%u\t%c\t%u\t%s\t%s\n", m->whenJd, m->mine ? 'O' : 'I', (unsigned long)m->fromNum,
                     (unsigned)m->msgId, stateChar(m->state), (unsigned)m->hops, m->name, m->text);
    if (n <= 0 || (size_t)n >= cap) return 0;
    if (m->stamp.flags) {
        char dist[40] = "";
        if (m->hasDist) snprintf(dist, sizeof(dist), "\t%.0f\t%d\t%d", (double)m->distFt, (int)m->brgDeg, m->distApprox ? 1 : 0);
        const int x = snprintf(out + n, cap - (size_t)n, "X\t%u\t%08lx\t%u\t%lu\t%ld\t%ld%s\n", (unsigned)m->msgId, (unsigned long)m->fromNum,
                               (unsigned)m->stamp.flags, (unsigned long)m->stamp.sec, (long)m->stamp.latE7, (long)m->stamp.lonE7, dist);
        if (x <= 0 || (size_t)(n + x) >= cap) return 0;
        n += x;
    }
    return n;
}

int mlLogState(char* out, size_t cap, const MlMsg* m) {
    const int n = snprintf(out, cap, "S\t%u\t%c\n", (unsigned)m->msgId, stateChar(m->state));
    return (n > 0 && (size_t)n < cap) ? n : 0;
}

void mlLogReset(MlLog* l) { memset(l, 0, sizeof(*l)); }

void mlLogFeed(MlLog* l, const char* line) {
    if (!line || !*line) return;
    l->lines++;
    char buf[340];
    if (strlen(line) >= sizeof(buf)) { l->bad++; return; }
    strcpy(buf, line);
    char* f[10];
    int nf = 0;
    f[nf++] = buf;
    for (char* p = buf; *p && nf < 10; p++)
        if (*p == '\t') { *p = 0; f[nf++] = p + 1; }
    char* end = nullptr;
    if (strcmp(f[0], "S") == 0) {
        const unsigned long id = nf == 3 ? strtoul(f[1], &end, 10) : 0;
        if (nf != 3 || !*f[1] || *end || id > 65535 || f[2][1] != 0 || (f[2][0] != 'D' && f[2][0] != 'F')) { l->bad++; return; }
        for (int i = l->n - 1; i >= 0; i--) {
            if (!l->m[i].mine || l->m[i].msgId != (uint16_t)id) continue;
            l->m[i].state = f[2][0] == 'D' ? ML_DELIVERED : ML_FAILED;
            break;
        }
        return;
    }
    if (strcmp(f[0], "X") == 0) {                         // when and where, for the message just before it
        if (nf != 7 && nf != 10) { l->bad++; return; }
        const unsigned long id = strtoul(f[1], &end, 10);
        bool ok = *f[1] && !*end && id <= 65535;
        const unsigned long num = strtoul(f[2], &end, 16);
        ok = ok && *f[2] && !*end;
        const unsigned long fl = strtoul(f[3], &end, 10);
        ok = ok && *f[3] && !*end && (fl & ~(unsigned long)(ML_F_TIME | ML_F_POS | ML_F_LOC | ML_F_SOS)) == 0 && (!(fl & ML_F_LOC) || (fl & ML_F_POS));
        const unsigned long sec = strtoul(f[4], &end, 10);
        ok = ok && *f[4] && !*end;
        const long lat = strtol(f[5], &end, 10);
        ok = ok && *f[5] && !*end && lat >= -900000000L && lat <= 900000000L;
        const long lon = strtol(f[6], &end, 10);
        ok = ok && *f[6] && !*end && lon >= -1800000000L && lon <= 1800000000L;
        double ft = 0;
        long brg = 0, approx = 0;
        if (nf == 10) {
            ft = strtod(f[7], &end);
            ok = ok && *f[7] && !*end && ft >= 0 && ft < 1e9;
            brg = strtol(f[8], &end, 10);
            ok = ok && *f[8] && !*end && brg >= 0 && brg <= 360;
            approx = strtol(f[9], &end, 10);
            ok = ok && *f[9] && !*end && (approx == 0 || approx == 1);
        }
        if (!ok) { l->bad++; return; }
        for (int i = l->n - 1; i >= 0; i--) {
            if (l->m[i].fromNum != (uint32_t)num || l->m[i].msgId != (uint16_t)id) continue;
            if (nf == 10) {
                l->m[i].hasDist = true;
                l->m[i].distFt = (float)ft;
                l->m[i].brgDeg = (int16_t)brg;
                l->m[i].distApprox = approx == 1;
            }
            l->m[i].stamp.flags = (uint8_t)fl;
            l->m[i].stamp.sec = (uint32_t)sec;
            l->m[i].stamp.latE7 = (int32_t)lat;
            l->m[i].stamp.lonE7 = (int32_t)lon;
            break;
        }
        return;
    }
    if (strcmp(f[0], "M") != 0 || nf != 9) { l->bad++; return; }
    MlMsg m;
    memset(&m, 0, sizeof(m));
    m.whenJd = strtod(f[1], &end);
    bool ok = *f[1] && !*end && (strcmp(f[2], "I") == 0 || strcmp(f[2], "O") == 0);
    const unsigned long num = strtoul(f[3], &end, 16);
    ok = ok && *f[3] && !*end;
    const unsigned long id = strtoul(f[4], &end, 10);
    ok = ok && *f[4] && !*end && id <= 65535;
    const char sc = f[5][0];
    ok = ok && f[5][1] == 0 && (sc == 'R' || sc == 'P' || sc == 'D' || sc == 'F');
    const unsigned long hops = strtoul(f[6], &end, 10);
    ok = ok && *f[6] && !*end && hops <= 7 && nameOk(f[7]) && mlTextOk(f[8]);
    if (!ok) { l->bad++; return; }
    m.mine = f[2][0] == 'O';
    m.state = sc == 'R' ? ML_RECEIVED : sc == 'P' ? ML_PENDING : sc == 'D' ? ML_DELIVERED : ML_FAILED;
    m.fromNum = (uint32_t)num;
    m.msgId = (uint16_t)id;
    m.hops = (uint8_t)hops;
    strcpy(m.name, f[7]);
    strcpy(m.text, f[8]);
    if (l->n == ML_MSGS) {
        memmove(&l->m[0], &l->m[1], sizeof(MlMsg) * (ML_MSGS - 1));
        l->n--;
    }
    l->m[l->n++] = m;
    if (m.mine) { l->anyOwn = true; l->lastOwnId = m.msgId; }
    else {
        const int cap = (int)(sizeof(l->got) / sizeof(l->got[0]));
        const int i = l->nGot < cap ? l->nGot++ : l->gotAt;
        l->gotAt = (i + 1) % cap;
        l->got[i].from = m.fromNum;
        l->got[i].msgId = m.msgId;
    }
}

void mlRestoreLog(MlNode* n, const MlLog* l) {
    for (int i = 0; i < l->nGot; i++) {                   // oldest first, so that the newest stay when the list is full
        const int j = l->nGot < (int)(sizeof(l->got) / sizeof(l->got[0])) ? i : (l->gotAt + i) % l->nGot;
        if (seenAt(n, l->got[j].from, l->got[j].msgId) < 0) noteSeen(n, l->got[j].from, l->got[j].msgId);
    }
    for (int i = 0; i < l->n; i++)                         // the ones in the conversation stay known too
        if (!l->m[i].mine && seenAt(n, l->m[i].fromNum, l->m[i].msgId) < 0) noteSeen(n, l->m[i].fromNum, l->m[i].msgId);
    if (l->anyOwn) n->nextMsgId = (uint16_t)(l->lastOwnId + ML_ID_GAP);
}

void mlRestoreAll(MlNode* n, const MlLog* l) {
    mlRestoreLog(n, l);
    for (int i = 0; i < l->n; i++) mlRestore(n, &l->m[i]);
    if (l->anyOwn) n->nextMsgId = (uint16_t)(l->lastOwnId + ML_ID_GAP);
}
