#include "pb.h"

#include <string.h>

void pbInit(PbW* w, uint8_t* buf, int cap) {
    w->buf = buf;
    w->cap = cap;
    w->n = 0;
    w->ok = buf != nullptr && cap >= 0;
}

static void put(PbW* w, uint8_t b) {
    if (!w->ok) return;
    if (w->n >= w->cap) { w->ok = false; return; }
    w->buf[w->n++] = b;
}

void pbVarint(PbW* w, uint64_t v) {
    do {
        uint8_t b = (uint8_t)(v & 0x7F);
        v >>= 7;
        if (v) b |= 0x80;
        put(w, b);
    } while (v && w->ok);
}

void pbTag(PbW* w, int field, int wireType) { pbVarint(w, ((uint64_t)(uint32_t)field << 3) | (uint32_t)wireType); }

void pbU32(PbW* w, int field, uint32_t v, bool keepZero) {
    if (!v && !keepZero) return;
    pbTag(w, field, PB_VARINT);
    pbVarint(w, v);
}
void pbI32(PbW* w, int field, int32_t v, bool keepZero) {
    if (!v && !keepZero) return;
    pbTag(w, field, PB_VARINT);
    pbVarint(w, (uint64_t)(int64_t)v);                 // negative int32 is sign-extended to 64 bits
}
void pbS32(PbW* w, int field, int32_t v, bool keepZero) {
    if (!v && !keepZero) return;
    pbTag(w, field, PB_VARINT);
    pbVarint(w, (uint32_t)((uint32_t)v << 1) ^ (uint32_t)(v >> 31));
}
void pbBool(PbW* w, int field, bool v) { pbU32(w, field, v ? 1u : 0u); }

static void put32(PbW* w, uint32_t v) {
    for (int i = 0; i < 4; i++) put(w, (uint8_t)(v >> (8 * i)));
}
void pbFixed32(PbW* w, int field, uint32_t v, bool keepZero) {
    if (!v && !keepZero) return;
    pbTag(w, field, PB_I32);
    put32(w, v);
}
void pbSFixed32(PbW* w, int field, int32_t v, bool keepZero) { pbFixed32(w, field, (uint32_t)v, keepZero); }
void pbFloat(PbW* w, int field, float v) {
    uint32_t u;
    memcpy(&u, &v, 4);
    if (!u) return;                                    // +0.0 is the default; -0.0 is written, as protobuf does
    pbTag(w, field, PB_I32);
    put32(w, u);
}
void pbBytes(PbW* w, int field, const void* data, int len, bool keepEmpty) {
    if (len <= 0 && !keepEmpty) return;
    if (len < 0) len = 0;
    pbTag(w, field, PB_LEN);
    pbVarint(w, (uint32_t)len);
    const uint8_t* d = (const uint8_t*)data;
    for (int i = 0; i < len && w->ok; i++) put(w, d[i]);
}
void pbStr(PbW* w, int field, const char* s) { pbBytes(w, field, s, s ? (int)strlen(s) : 0); }

int pbBegin(PbW* w, int field) {
    pbTag(w, field, PB_LEN);
    const int mark = w->n;
    put(w, 0);                                         // one byte for the length to begin with
    return mark;
}
void pbEnd(PbW* w, int mark) {
    if (!w->ok) return;
    const uint32_t len = (uint32_t)(w->n - mark - 1);
    int extra = 0;
    for (uint32_t v = len >> 7; v; v >>= 7) extra++;
    if (extra) {
        if (w->n + extra > w->cap) { w->ok = false; return; }
        memmove(w->buf + mark + 1 + extra, w->buf + mark + 1, len);
        w->n += extra;
    }
    uint32_t v = len;
    for (int i = 0; i <= extra; i++) {
        uint8_t b = (uint8_t)(v & 0x7F);
        v >>= 7;
        if (i < extra) b |= 0x80;
        w->buf[mark + i] = b;
    }
}

void pbReader(PbR* r, const uint8_t* p, int n) {
    r->p = p;
    r->n = n < 0 ? 0 : n;
    r->at = 0;
    r->bad = p == nullptr && n > 0;
}

static bool getVarint(PbR* r, uint64_t* out) {
    uint64_t v = 0;
    for (int shift = 0; shift < 64; shift += 7) {
        if (r->at >= r->n) { r->bad = true; return false; }
        const uint8_t b = r->p[r->at++];
        v |= (uint64_t)(b & 0x7F) << shift;
        if (!(b & 0x80)) { *out = v; return true; }
    }
    r->bad = true;                                     // more than 10 bytes
    return false;
}

bool pbNext(PbR* r, PbField* f) {
    if (r->bad || r->at >= r->n) return false;
    uint64_t key;
    if (!getVarint(r, &key)) return false;
    f->field = (int)(key >> 3);
    f->wireType = (int)(key & 7);
    f->v = 0;
    f->data = nullptr;
    f->len = 0;
    if (f->field <= 0 || key >> 32) { r->bad = true; return false; }
    switch (f->wireType) {
        case PB_VARINT:
            return getVarint(r, &f->v);
        case PB_I32:
            if (r->n - r->at < 4) { r->bad = true; return false; }
            for (int i = 0; i < 4; i++) f->v |= (uint64_t)r->p[r->at + i] << (8 * i);
            r->at += 4;
            return true;
        case PB_I64:
            if (r->n - r->at < 8) { r->bad = true; return false; }
            for (int i = 0; i < 8; i++) f->v |= (uint64_t)r->p[r->at + i] << (8 * i);
            r->at += 8;
            return true;
        case PB_LEN: {
            uint64_t len;
            if (!getVarint(r, &len)) return false;
            if (len > (uint64_t)(r->n - r->at)) { r->bad = true; return false; }
            f->data = r->p + r->at;
            f->len = (int)len;
            r->at += (int)len;
            return true;
        }
        default:                                       // groups (3, 4) are not used by Meshtastic
            r->bad = true;
            return false;
    }
}
