#include "mtnode.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "aes.h"
#include "pb.h"

// The public default key (PSK index 1): the bytes every Meshtastic node uses for the default channel.
static const uint8_t DEFAULT_KEY[16] = {0xd4, 0xf1, 0xbb, 0x3a, 0x20, 0x29, 0x07, 0x59,
                                        0xf0, 0xbc, 0xff, 0xab, 0xcf, 0x4e, 0x69, 0x01};

void mtDefaultKey(MtKey* k) {
    memset(k, 0, sizeof(*k));
    memcpy(k->k, DEFAULT_KEY, 16);
    k->len = 16;
}

bool mtKeyFromPsk(const uint8_t* psk, int len, MtKey* k) {
    memset(k, 0, sizeof(*k));
    if (len == 0 || (len == 1 && psk[0] == 0)) return true;      // no encryption
    if (len == 1) {                                              // the default family: the last byte moves up
        mtDefaultKey(k);
        k->k[15] = (uint8_t)(k->k[15] + psk[0] - 1);
        return true;
    }
    if (len == 16 || len == 32) {
        memcpy(k->k, psk, (size_t)len);
        k->len = len;
        return true;
    }
    if (len > 1 && len < 16) {                                   // too short: padded with zeros, as Meshtastic does
        memcpy(k->k, psk, (size_t)len);
        k->len = 16;
        return true;
    }
    return false;
}

uint8_t mtChannelHash(const char* name, const MtKey* k) {
    uint8_t h = 0;
    for (const char* p = name; p && *p; p++) h ^= (uint8_t)*p;
    for (int i = 0; i < k->len; i++) h ^= k->k[i];
    return h;
}

void mtCrypt(const MtKey* k, uint32_t from, uint32_t id, uint8_t* buf, int len) {
    if (k->len == 0 || len <= 0) return;
    uint8_t nonce[16] = {0};                                     // packet id, 4 zero bytes, sender, then the counter
    for (int i = 0; i < 4; i++) { nonce[i] = (uint8_t)(id >> (8 * i)); nonce[8 + i] = (uint8_t)(from >> (8 * i)); }
    aesCtr(k->k, (size_t)k->len, nonce, buf, (size_t)len);
}

// ------------------------------------------------------------------ Data
int mtDataEncode(const MtData* d, uint8_t* out, int cap) {
    PbW w;
    pbInit(&w, out, cap);
    pbU32(&w, 1, d->portnum);
    pbBytes(&w, 2, d->payload, d->len);
    pbBool(&w, 3, d->wantResponse);
    pbFixed32(&w, 4, d->dest);
    pbFixed32(&w, 5, d->source);
    pbFixed32(&w, 6, d->requestId);
    pbFixed32(&w, 7, d->replyId);
    pbFixed32(&w, 8, d->emoji);
    if (d->hasBitfield) pbU32(&w, 9, d->bitfield, true);
    if (d->sigLen == MT_SIG_SIZE) pbBytes(&w, 10, d->sig, MT_SIG_SIZE, true);   // (1.45)
    if (d->mark) pbU32(&w, MT_AGAIN_FIELD, d->again, true);                     // (1.47.1)
    return w.ok ? w.n : 0;
}

static void putLe32(uint8_t* p, uint32_t v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

int mtSignedBytes(uint32_t from, uint32_t id, uint32_t to, const MtData* d, uint8_t* out, int cap) {
    if (d->len < 0 || d->len > MT_DATA_PAYLOAD_MAX || cap < MT_SIGNED_HEADER + d->len) return 0;
    out[0] = 1;                                              // the signing version
    const uint32_t v[8] = {from, id, to, d->portnum, d->requestId, d->replyId, d->emoji, d->hasBitfield ? d->bitfield : 0};
    for (int i = 0; i < 8; i++) putLe32(out + 1 + 4 * i, v[i]);
    out[33] = (uint8_t)((d->wantResponse ? 1 : 0) | (d->hasBitfield ? 2 : 0));
    if (d->len) memcpy(out + MT_SIGNED_HEADER, d->payload, (size_t)d->len);
    return MT_SIGNED_HEADER + d->len;
}

uint32_t mtCrc32(const uint8_t* p, int n) {
    uint32_t c = 0xffffffffu;
    for (int i = 0; i < n; i++) {
        c ^= p[i];
        for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0xedb88320u & (0u - (c & 1u)));
    }
    return ~c;
}

bool mtDataDecode(const uint8_t* in, int len, MtData* d) {
    memset(d, 0, sizeof(*d));
    PbR r;
    pbReader(&r, in, len);
    PbField f;
    bool any = false;
    while (pbNext(&r, &f)) {
        any = true;
        switch (f.field) {
            case 1: if (f.wireType != PB_VARINT) return false; d->portnum = (uint32_t)f.v; break;
            case 2:
                if (f.wireType != PB_LEN || f.len > MT_DATA_PAYLOAD_MAX) return false;
                memcpy(d->payload, f.data, (size_t)f.len);
                d->len = f.len;
                break;
            case 3: if (f.wireType != PB_VARINT) return false; d->wantResponse = f.v != 0; break;
            case 4: if (f.wireType != PB_I32) return false; d->dest = (uint32_t)f.v; break;
            case 5: if (f.wireType != PB_I32) return false; d->source = (uint32_t)f.v; break;
            case 6: if (f.wireType != PB_I32) return false; d->requestId = (uint32_t)f.v; break;
            case 7: if (f.wireType != PB_I32) return false; d->replyId = (uint32_t)f.v; break;
            case 8: if (f.wireType != PB_I32) return false; d->emoji = (uint32_t)f.v; break;
            case 9: if (f.wireType != PB_VARINT) return false; d->hasBitfield = true; d->bitfield = (uint32_t)f.v; break;
            case 10:                                             // (1.45) the signature: kept as it came (judged later)
                if (f.wireType != PB_LEN) { d->sigLen = -1; break; }
                d->sigLen = f.len;
                if (f.len == MT_SIG_SIZE) memcpy(d->sig, f.data, MT_SIG_SIZE);
                break;
            case MT_AGAIN_FIELD: if (f.wireType == PB_VARINT) { d->mark = true; d->again = (uint32_t)f.v; } break;   // (1.47.1)
            default: break;                                      // newer fields: skipped
        }
    }
    return !r.bad && any && d->portnum != 0;
}

// ------------------------------------------------------------------ User
static void copyStr(char* dst, int cap, const uint8_t* src, int len) {
    if (len > cap - 1) len = cap - 1;
    memcpy(dst, src, (size_t)len);
    dst[len] = 0;
}

int mtUserEncode(const MtUser* u, uint8_t* out, int cap) {
    PbW w;
    pbInit(&w, out, cap);
    pbStr(&w, 1, u->id);
    pbStr(&w, 2, u->longName);
    pbStr(&w, 3, u->shortName);
    pbU32(&w, 5, u->hwModel);
    pbBool(&w, 6, u->licensed);
    pbU32(&w, 7, u->role);
    pbBytes(&w, 8, u->publicKey, u->publicKeyLen);
    pbBool(&w, 9, u->unmsg);                                 // (1.46) left out unless set: two bytes less on the air
    pbBool(&w, MT_AGAIN_FIELD, u->again);                    // (1.47.1)
    return w.ok ? w.n : 0;
}

bool mtUserDecode(const uint8_t* in, int len, MtUser* u) {
    memset(u, 0, sizeof(*u));
    PbR r;
    pbReader(&r, in, len);
    PbField f;
    while (pbNext(&r, &f)) {
        switch (f.field) {
            case 1: if (f.wireType != PB_LEN) return false; copyStr(u->id, sizeof(u->id), f.data, f.len); break;
            case 2: if (f.wireType != PB_LEN) return false; copyStr(u->longName, sizeof(u->longName), f.data, f.len); break;
            case 3: if (f.wireType != PB_LEN) return false; copyStr(u->shortName, sizeof(u->shortName), f.data, f.len); break;
            case 5: if (f.wireType != PB_VARINT) return false; u->hwModel = (uint32_t)f.v; break;
            case 6: if (f.wireType != PB_VARINT) return false; u->licensed = f.v != 0; break;
            case 7: if (f.wireType != PB_VARINT) return false; u->role = (uint32_t)f.v; break;
            case 9: if (f.wireType == PB_VARINT) { u->hasUnmsg = true; u->unmsg = f.v != 0; } break;   // (1.46)
            case MT_AGAIN_FIELD: u->again = f.wireType == PB_VARINT && f.v != 0; break;   // (1.47.1)
            case 8:
                if (f.wireType != PB_LEN) return false;
                if (f.len <= (int)sizeof(u->publicKey)) { memcpy(u->publicKey, f.data, (size_t)f.len); u->publicKeyLen = f.len; }
                break;
            default: break;
        }
    }
    return !r.bad;
}

// ------------------------------------------------------------------ Position
int mtPositionEncode(const MtPosition* p, uint8_t* out, int cap) {
    PbW w;
    pbInit(&w, out, cap);
    if (p->hasLat) pbSFixed32(&w, 1, p->latI, true);              // optional fields: written even when 0
    if (p->hasLon) pbSFixed32(&w, 2, p->lonI, true);
    if (p->hasAlt) pbI32(&w, 3, p->alt, true);
    pbFixed32(&w, 4, p->time);
    pbU32(&w, 23, p->precisionBits);
    return w.ok ? w.n : 0;
}

bool mtPositionDecode(const uint8_t* in, int len, MtPosition* p) {
    memset(p, 0, sizeof(*p));
    PbR r;
    pbReader(&r, in, len);
    PbField f;
    while (pbNext(&r, &f)) {
        switch (f.field) {
            case 1: if (f.wireType != PB_I32) return false; p->hasLat = true; p->latI = (int32_t)(uint32_t)f.v; break;
            case 2: if (f.wireType != PB_I32) return false; p->hasLon = true; p->lonI = (int32_t)(uint32_t)f.v; break;
            case 3: if (f.wireType != PB_VARINT) return false; p->hasAlt = true; p->alt = (int32_t)(uint32_t)f.v; break;
            case 4: if (f.wireType != PB_I32) return false; p->time = (uint32_t)f.v; break;
            case 23: if (f.wireType != PB_VARINT) return false; p->precisionBits = (uint32_t)f.v; break;
            default: break;
        }
    }
    if (p->hasLat && (p->latI < -900000000 || p->latI > 900000000)) return false;
    if (p->hasLon && (p->lonI < -1800000000 || p->lonI > 1800000000)) return false;
    return !r.bad;
}

// ------------------------------------------------------------------ the air
static void put32(uint8_t* p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i)); }
static uint32_t get32(const uint8_t* p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

int mtAirEncode(const MtAir* a, uint8_t* frame, int cap) {
    const int n = MT_HEADER + a->bodyLen;
    if (a->bodyLen < 0 || n > cap || n > MT_FRAME_MAX) return 0;
    put32(frame, a->to);
    put32(frame + 4, a->from);
    put32(frame + 8, a->id);
    frame[12] = (uint8_t)((a->hopLimit & 7) | (a->wantAck ? 8 : 0) | (a->viaMqtt ? 16 : 0) | ((a->hopStart & 7) << 5));
    frame[13] = a->chHash;
    frame[14] = a->nextHop;
    frame[15] = a->relay;
    memcpy(frame + MT_HEADER, a->body, (size_t)a->bodyLen);
    return n;
}

bool mtAirDecode(const uint8_t* frame, int len, MtAir* a) {
    if (len <= MT_HEADER || len > MT_FRAME_MAX) return false;
    a->to = get32(frame);
    a->from = get32(frame + 4);
    a->id = get32(frame + 8);
    a->hopLimit = frame[12] & 7;
    a->wantAck = (frame[12] & 8) != 0;
    a->viaMqtt = (frame[12] & 16) != 0;
    a->hopStart = frame[12] >> 5;
    a->chHash = frame[13];
    a->nextHop = frame[14];
    a->relay = frame[15];
    a->bodyLen = len - MT_HEADER;
    memcpy(a->body, frame + MT_HEADER, (size_t)a->bodyLen);
    return true;
}

bool mtSeal(const MtKey* k, MtAir* a, const MtData* d) {
    const int n = mtDataEncode(d, a->body, (int)sizeof(a->body));
    if (n <= 0) return false;
    a->bodyLen = n;
    mtCrypt(k, a->from, a->id, a->body, n);
    return true;
}

bool mtOpen(const MtKey* k, uint8_t chHash, const MtAir* a, MtData* d) {
    if (a->chHash != chHash || a->bodyLen <= 0) return false;
    uint8_t buf[MT_FRAME_MAX];
    memcpy(buf, a->body, (size_t)a->bodyLen);
    mtCrypt(k, a->from, a->id, buf, a->bodyLen);
    return mtDataDecode(buf, a->bodyLen, d);
}

uint32_t mtNodeNum(const uint8_t mac[6]) {
    return (uint32_t)mac[2] << 24 | (uint32_t)mac[3] << 16 | (uint32_t)mac[4] << 8 | (uint32_t)mac[5];
}
void mtUserId(uint32_t num, char out[12]) { snprintf(out, 12, "!%08x", (unsigned)num); }
void mtShortName(uint32_t num, char out[5]) { snprintf(out, 5, "%04x", (unsigned)(num & 0xFFFF)); }

bool mtNameOk(const char* s) {
    const size_t n = strlen(s);
    if (n < 1 || n > 39) return false;
    for (size_t i = 0; i < n; i++) if (s[i] < 32 || s[i] > 126) return false;
    return s[0] != ' ';
}

bool mtShortOk(const char* s) {
    const size_t n = strlen(s);
    if (n < 1 || n > 4) return false;
    for (size_t i = 0; i < n; i++) if (s[i] <= 32 || s[i] > 126) return false;
    return true;
}

// ------------------------------------------------------------------ (1.41) traceroute
static void packedFixed(PbW* w, int field, const uint32_t* v, int n) {
    if (n <= 0) return;
    pbTag(w, field, PB_LEN);
    pbVarint(w, (uint64_t)(4 * n));
    for (int i = 0; i < n; i++) {
        if (w->n + 4 > w->cap) { w->ok = false; return; }
        for (int b = 0; b < 4; b++) w->buf[w->n++] = (uint8_t)(v[i] >> (8 * b));
    }
}
static void packedInt(PbW* w, int field, const int8_t* v, int n) {
    if (n <= 0) return;
    uint8_t tmp[MT_ROUTE_MAX * 10];
    PbW t;
    pbInit(&t, tmp, sizeof(tmp));
    for (int i = 0; i < n; i++) pbVarint(&t, (uint64_t)(int64_t)v[i]);   // int32: a negative one takes 10 bytes
    pbBytes(w, field, tmp, t.n, true);
}

int mtRouteEncode(const MtRoute* r, uint8_t* out, int cap) {
    PbW w;
    pbInit(&w, out, cap);
    packedFixed(&w, 1, r->towards, r->nTowards);
    packedInt(&w, 2, r->snrTowards, r->nSnrTowards);
    packedFixed(&w, 3, r->back, r->nBack);
    packedInt(&w, 4, r->snrBack, r->nSnrBack);
    return w.ok ? w.n : 0;
}

// Packed or not (a reader must take both); more than MT_ROUTE_MAX in one list: not decoded (as Meshtastic's nanopb).
static bool addFixed(uint32_t* list, int* n, uint32_t v) { if (*n >= MT_ROUTE_MAX) return false; list[(*n)++] = v; return true; }
static bool addInt(int8_t* list, int* n, uint64_t v) {
    if (*n >= MT_ROUTE_MAX) return false;
    int32_t x = (int32_t)(uint32_t)v;
    list[(*n)++] = (int8_t)(x < -128 ? -128 : x > 127 ? 127 : x);
    return true;
}
bool mtRouteDecode(const uint8_t* in, int len, MtRoute* r) {
    memset(r, 0, sizeof(*r));
    PbR rd;
    PbField f;
    pbReader(&rd, in, len);
    while (pbNext(&rd, &f)) {
        uint32_t* fl = f.field == 1 ? r->towards : f.field == 3 ? r->back : nullptr;
        int* fn = f.field == 1 ? &r->nTowards : f.field == 3 ? &r->nBack : nullptr;
        int8_t* il = f.field == 2 ? r->snrTowards : f.field == 4 ? r->snrBack : nullptr;
        int* in2 = f.field == 2 ? &r->nSnrTowards : f.field == 4 ? &r->nSnrBack : nullptr;
        if (fl) {
            if (f.wireType == PB_I32) { if (!addFixed(fl, fn, (uint32_t)f.v)) return false; }
            else if (f.wireType == PB_LEN) {
                if (f.len % 4) return false;
                for (int i = 0; i < f.len; i += 4)
                    if (!addFixed(fl, fn, (uint32_t)f.data[i] | (uint32_t)f.data[i + 1] << 8 | (uint32_t)f.data[i + 2] << 16 |
                                              (uint32_t)f.data[i + 3] << 24)) return false;
            } else return false;
        } else if (il) {
            if (f.wireType == PB_VARINT) { if (!addInt(il, in2, f.v)) return false; }
            else if (f.wireType == PB_LEN) {
                PbR sub;
                sub.p = f.data; sub.n = f.len; sub.at = 0; sub.bad = false;
                while (sub.at < sub.n) {                       // a run of varints
                    uint64_t v = 0;
                    int shift = 0;
                    for (;;) {
                        if (sub.at >= sub.n || shift > 63) return false;
                        const uint8_t b = sub.p[sub.at++];
                        v |= (uint64_t)(b & 0x7f) << shift;
                        shift += 7;
                        if (!(b & 0x80)) break;
                    }
                    if (!addInt(il, in2, v)) return false;
                }
            } else return false;
        }
    }
    return !rd.bad;
}

void mtRouteStep(MtRoute* r, bool towards, int hopsTaken, float snr, uint32_t addNode) {
    uint32_t* list = towards ? r->towards : r->back;
    int* n = towards ? &r->nTowards : &r->nBack;
    int8_t* sl = towards ? r->snrTowards : r->snrBack;
    int* sn = towards ? &r->nSnrTowards : &r->nSnrBack;
    if (hopsTaken >= 0) {
        while (*n < hopsTaken && *n < MT_ROUTE_MAX) list[(*n)++] = MT_HOP_UNKNOWN;
        while (*sn < *n && *sn < MT_ROUTE_MAX) sl[(*sn)++] = MT_SNR_UNKNOWN;
    }
    if (*sn < MT_ROUTE_MAX) {
        long q = lroundf(snr * 4.0f);                          // -128 is "not known": a real reading stops at -127
        sl[(*sn)++] = (int8_t)(q < -127 ? -127 : q > 127 ? 127 : q);
    }
    if (addNode && *n < MT_ROUTE_MAX) list[(*n)++] = addNode;
}
