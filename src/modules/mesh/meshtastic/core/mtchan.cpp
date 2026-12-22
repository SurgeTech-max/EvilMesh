#include "mtchan.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "pb.h"

void mtChDefaults(MtChannels* c) {
    memset(c, 0, sizeof(*c));
    c->ch[0].role = MT_CH_PRIMARY;
    c->ch[0].psk[0] = 1;
    c->ch[0].pskLen = 1;
}

bool mtChNameOk(const char* s, bool primary) {
    const size_t n = strlen(s);
    if (n >= (size_t)MT_CH_NAME || (n == 0 && !primary)) return false;
    for (size_t i = 0; i < n; i++)
        if (s[i] < 0x20 || s[i] > 0x7e || s[i] == ',') return false;
    return true;
}

const char* mtChName(const MtChannels* c, int i, const char* presetName) {
    if (i < 0 || i >= MT_CHANNELS || c->ch[i].role == MT_CH_OFF) return "";
    return c->ch[i].name[0] ? c->ch[i].name : presetName;     // Meshtastic's getName: an empty name is the preset's
}

static bool keyOf(const MtChannel* ch, MtKey* k) {
    if (ch->pskLen > 32) return false;
    if (ch->pskLen > 16 && ch->pskLen < 32) {                 // too short for AES-256: padded (Meshtastic's getKey)
        memset(k, 0, sizeof(*k));
        memcpy(k->k, ch->psk, ch->pskLen);
        k->len = 32;
        return true;
    }
    return mtKeyFromPsk(ch->psk, ch->pskLen, k);
}

bool mtChKey(const MtChannels* c, int i, const char* presetName, MtKey* k, uint8_t* hash) {
    if (i < 0 || i >= MT_CHANNELS || c->ch[i].role == MT_CH_OFF) return false;
    const MtChannel* ch = &c->ch[i];
    if (ch->pskLen == 0 && ch->role == MT_CH_SECONDARY && c->ch[0].role == MT_CH_PRIMARY) {
        if (!keyOf(&c->ch[0], k)) return false;               // no key of its own: the primary's
    } else if (!keyOf(ch, k)) return false;
    if (hash) *hash = mtChannelHash(mtChName(c, i, presetName), k);
    return true;
}

bool mtChOpen(const MtChannels* c, int i) {
    MtKey k, d;
    if (!mtChKey(c, i, "", &k, nullptr)) return true;         // (off, or unreadable: nothing promised)
    mtDefaultKey(&d);
    return k.len == 0 || (k.len == d.len && !memcmp(k.k, d.k, 15));
}

void mtChKeyKind(const MtChannel* ch, char* out, int cap) {
    if (ch->pskLen == 0 || (ch->pskLen == 1 && ch->psk[0] == 0)) snprintf(out, (size_t)cap, ch->pskLen == 0 && ch->role == MT_CH_SECONDARY ? "primary's" : "none");
    else if (ch->pskLen == 1 && ch->psk[0] == 1) snprintf(out, (size_t)cap, "default");
    else if (ch->pskLen == 1) snprintf(out, (size_t)cap, "default+%d", ch->psk[0] - 1);
    else if (ch->pskLen <= 16) snprintf(out, (size_t)cap, "AES-128");
    else snprintf(out, (size_t)cap, "AES-256");
}

int mtChCount(const MtChannels* c) {
    int n = 0;
    for (const MtChannel& ch : c->ch) n += ch.role != MT_CH_OFF;
    return n;
}

void mtChSettingsWrite(PbW* w, const MtChannel* ch) {
    if (ch->pskLen) pbBytes(w, 2, ch->psk, ch->pskLen, true);
    if (ch->name[0]) pbStr(w, 3, ch->name);
    if (ch->uplink) pbBool(w, 5, true);
    if (ch->downlink) pbBool(w, 6, true);
    if (ch->posPrecision || ch->muted || ch->posSet) {
        const int s = pbBegin(w, 7);
        pbU32(w, 1, ch->posPrecision);
        pbBool(w, 2, ch->muted);
        pbEnd(w, s);
    }
}

int mtChSettingsEncode(const MtChannel* ch, uint8_t* out, int cap) {
    PbW w;
    pbInit(&w, out, cap);
    mtChSettingsWrite(&w, ch);
    return w.ok ? w.n : 0;
}

bool mtChSettingsDecode(const uint8_t* in, int len, MtChannel* ch) {
    const uint8_t role = ch->role;
    memset(ch, 0, sizeof(*ch));
    ch->role = role;
    PbR r;
    PbField f;
    pbReader(&r, in, len);
    while (pbNext(&r, &f)) {
        if (f.field == 2 && f.wireType == PB_LEN) {
            if (f.len > 32) return false;
            memset(ch->psk, 0, sizeof(ch->psk));             // (a field given twice: the second wholly replaces the first)
            memcpy(ch->psk, f.data, (size_t)f.len);
            ch->pskLen = (uint8_t)f.len;
        } else if (f.field == 3 && f.wireType == PB_LEN) {
            if (f.len >= MT_CH_NAME) return false;
            memset(ch->name, 0, sizeof(ch->name));
            memcpy(ch->name, f.data, (size_t)f.len);
            ch->name[f.len] = 0;
            if (strlen(ch->name) != (size_t)f.len) return false;     // a zero byte inside
        } else if (f.field == 5 && f.wireType == PB_VARINT) ch->uplink = f.v != 0;
        else if (f.field == 6 && f.wireType == PB_VARINT) ch->downlink = f.v != 0;
        else if (f.field == 7 && f.wireType == PB_LEN) {
            PbR m;
            PbField g;
            ch->posSet = true;                               // (1.46) given: a precision left out is then 0, no position
            pbReader(&m, f.data, f.len);
            while (pbNext(&m, &g)) {
                if (g.field == 1 && g.wireType == PB_VARINT) ch->posPrecision = (uint32_t)(g.v > 32 ? 32 : g.v);
                else if (g.field == 2 && g.wireType == PB_VARINT) ch->muted = g.v != 0;
            }
            if (m.bad) return false;
        }                                                    // channel_num (old), id, use_aead: not used here
    }
    return !r.bad;
}

bool mtChannelDecode(const uint8_t* in, int len, int* index, MtChannel* ch) {
    memset(ch, 0, sizeof(*ch));
    *index = 0;
    PbR r;
    PbField f;
    pbReader(&r, in, len);
    const uint8_t* set = nullptr;
    int setLen = 0;
    uint32_t role = 0;
    while (pbNext(&r, &f)) {
        if (f.field == 1 && f.wireType == PB_VARINT) {
            if (f.v >= (uint64_t)MT_CHANNELS) return false;
            *index = (int)f.v;
        } else if (f.field == 2 && f.wireType == PB_LEN) { set = f.data; setLen = f.len; }
        else if (f.field == 3 && f.wireType == PB_VARINT) {
            if (f.v > 2) return false;
            role = (uint32_t)f.v;
        }
    }
    if (r.bad) return false;
    ch->role = (uint8_t)role;
    if (set && !mtChSettingsDecode(set, setLen, ch)) return false;
    ch->role = (uint8_t)role;
    return true;
}

int mtChannelEncode(const MtChannel* ch, int index, uint8_t* out, int cap) {
    PbW w;
    pbInit(&w, out, cap);
    pbU32(&w, 1, (uint32_t)index);
    if (ch->role != MT_CH_OFF) {
        const int s = pbBegin(&w, 2);
        mtChSettingsWrite(&w, ch);
        pbEnd(&w, s);
        pbU32(&w, 3, ch->role);
    }
    return w.ok ? w.n : 0;
}

static const char B64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";

int mtB64UrlEncode(const uint8_t* in, int len, char* out, int cap) {
    int o = 0;
    for (int i = 0; i < len; i += 3) {
        const uint32_t v = (uint32_t)in[i] << 16 | (uint32_t)(i + 1 < len ? in[i + 1] : 0) << 8 | (uint32_t)(i + 2 < len ? in[i + 2] : 0);
        const int k = len - i >= 3 ? 4 : len - i + 1;
        if (o + k >= cap) return -1;
        for (int j = 0; j < k; j++) out[o++] = B64[v >> (18 - 6 * j) & 63];
    }
    if (o >= cap) return -1;
    out[o] = 0;
    return o;
}

static int b64v(char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '-' || c == '+') return 62;
    if (c == '_' || c == '/') return 63;
    return -1;
}

int mtB64UrlDecode(const char* in, int len, uint8_t* out, int cap) {
    uint32_t acc = 0;
    int bits = 0, o = 0;
    for (int i = 0; i < len; i++) {
        if (in[i] == '=') break;
        const int v = b64v(in[i]);
        if (v < 0) return -1;
        acc = acc << 6 | (uint32_t)v;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            if (o >= cap) return -1;
            out[o++] = (uint8_t)(acc >> bits);
            acc &= (1u << bits) - 1;
        }
    }
    if (bits >= 6) return -1;                                // a lone character left over: not base64
    return o;
}

static const char URL_HEAD[] = "https://meshtastic.org/e/#";

int mtChUrl(const MtChannels* c, uint32_t region, uint32_t preset, uint32_t channelNum, uint32_t hopLimit, char* out, int cap) {
    uint8_t buf[600];
    PbW w;
    pbInit(&w, buf, sizeof(buf));
    for (int i = 0; i < MT_CHANNELS; i++) {
        const MtChannel* ch = &c->ch[i];
        if (ch->role == MT_CH_OFF) continue;
        const int s = pbBegin(&w, 1);
        mtChSettingsWrite(&w, ch);
        pbEnd(&w, s);
    }
    const int s = pbBegin(&w, 2);                            // lora_config
    pbBool(&w, 1, true);                                     // use_preset
    pbU32(&w, 2, preset);
    pbU32(&w, 7, region);
    pbU32(&w, 8, hopLimit);
    pbBool(&w, 9, true);                                     // tx_enabled
    pbU32(&w, 11, channelNum);
    pbEnd(&w, s);
    if (!w.ok) return 0;
    const int head = (int)strlen(URL_HEAD);
    if (cap <= head) return 0;
    memcpy(out, URL_HEAD, (size_t)head);
    const int n = mtB64UrlEncode(buf, w.n, out + head, cap - head);
    return n < 0 ? 0 : head + n;
}

static bool readLora(const uint8_t* in, int len, MtUrlLora* l) {
    PbR r;
    PbField f;
    pbReader(&r, in, len);
    l->has = true;
    while (pbNext(&r, &f)) {
        if (f.wireType != PB_VARINT) continue;
        if (f.field == 1) l->usePreset = f.v != 0;
        else if (f.field == 2) l->preset = (uint32_t)f.v;
        else if (f.field == 7) l->region = (uint32_t)f.v;
        else if (f.field == 8) l->hopLimit = (uint32_t)f.v;
        else if (f.field == 11) l->channelNum = (uint32_t)f.v;
    }
    return !r.bad;
}

bool mtChUrlParse(const char* url, MtChannel out[MT_CHANNELS], int* n, bool* add, MtUrlLora* lora) {
    *n = 0;
    *add = false;
    memset(lora, 0, sizeof(*lora));
    const char* e = strstr(url, "/e/");
    const char* hash = strchr(url, '#');
    if (!e || !hash || hash < e) return false;
    for (const char* p = e + 3; p < hash; p++)               // "?add=true" between /e/ and #
        if (strncmp(p, "add=true", 8) == 0) *add = true;
    const char* b = hash + 1;
    int len = (int)strlen(b);
    while (len > 0 && (b[len - 1] == ' ' || b[len - 1] == '\n' || b[len - 1] == '\r')) len--;
    uint8_t buf[700];
    const int bn = mtB64UrlDecode(b, len, buf, sizeof(buf));
    if (bn <= 0) return false;
    PbR r;
    PbField f;
    pbReader(&r, buf, bn);
    while (pbNext(&r, &f)) {
        if (f.field == 1 && f.wireType == PB_LEN) {
            if (*n >= MT_CHANNELS) return false;
            MtChannel* ch = &out[*n];
            ch->role = MT_CH_SECONDARY;
            if (!mtChSettingsDecode(f.data, f.len, ch)) return false;
            (*n)++;
        } else if (f.field == 2 && f.wireType == PB_LEN) {
            if (!readLora(f.data, f.len, lora)) return false;
        }
    }
    return !r.bad && *n > 0;
}

int mtChApply(MtChannels* c, const MtChannel* in, int n, bool add) {
    if (n <= 0 || n > MT_CHANNELS) return -1;
    if (!add) {
        if (!mtChNameOk(in[0].name, true)) return -1;
        for (int i = 1; i < n; i++)
            if (!mtChNameOk(in[i].name, false)) return -1;
        MtChannels t;
        memset(&t, 0, sizeof(t));
        for (int i = 0; i < n; i++) {
            t.ch[i] = in[i];
            t.ch[i].role = i == 0 ? MT_CH_PRIMARY : MT_CH_SECONDARY;
        }
        *c = t;
        return n;
    }
    int taken = 0;
    for (int i = 0; i < n; i++) {
        if (!mtChNameOk(in[i].name, false)) continue;        // as Meshtastic's add: a channel without a name is skipped
        bool there = false;
        for (const MtChannel& ch : c->ch)
            if (ch.role != MT_CH_OFF && strcmp(ch.name, in[i].name) == 0) there = true;
        if (there) continue;
        for (int j = 1; j < MT_CHANNELS; j++)
            if (c->ch[j].role == MT_CH_OFF) {
                c->ch[j] = in[i];
                c->ch[j].role = MT_CH_SECONDARY;
                taken++;
                break;
            }
    }
    return taken;
}

static int hexOut(char* out, int cap, int at, const uint8_t* b, int n) {
    static const char H[] = "0123456789abcdef";
    for (int i = 0; i < n; i++) {
        if (at + 2 >= cap) return -1;
        out[at++] = H[b[i] >> 4];
        out[at++] = H[b[i] & 15];
    }
    out[at] = 0;
    return at;
}

int mtChLine(const MtChannel* ch, int index, char* out, int cap) {
    int n = snprintf(out, (size_t)cap, "K,%d,%u,", index, (unsigned)ch->role);
    if (n < 0 || n >= cap) return 0;
    n = hexOut(out, cap, n, (const uint8_t*)ch->name, (int)strlen(ch->name));
    if (n < 0 || n + 1 >= cap) return 0;
    out[n++] = ',';
    n = hexOut(out, cap, n, ch->psk, ch->pskLen);
    if (n < 0) return 0;
    const int m = snprintf(out + n, (size_t)(cap - n), ",%lu,%u", (unsigned long)ch->posPrecision,
                           (unsigned)((ch->muted ? 1 : 0) | (ch->uplink ? 2 : 0) | (ch->downlink ? 4 : 0)));
    if (m < 0 || m >= cap - n) return 0;
    return n + m;
}

static int nib(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static bool hexIn(const char* s, int len, uint8_t* out, int cap, int* n) {
    if (len % 2 || len / 2 > cap) return false;
    for (int i = 0; i < len; i += 2) {
        const int a = nib(s[i]), b = nib(s[i + 1]);
        if (a < 0 || b < 0) return false;
        out[i / 2] = (uint8_t)(a << 4 | b);
    }
    *n = len / 2;
    return true;
}

static bool numIn(const char* s, int len, unsigned long hi, unsigned long* v) {
    if (len <= 0 || len > 10) return false;
    unsigned long x = 0;
    for (int i = 0; i < len; i++) {
        if (s[i] < '0' || s[i] > '9') return false;
        x = x * 10 + (unsigned long)(s[i] - '0');
    }
    if (x > hi) return false;
    *v = x;
    return true;
}

bool mtChLineParse(const char* line, int* index, MtChannel* ch) {
    const char* f[8];
    int l[8], k = 0;
    const char* p = line;
    for (;;) {
        if (k == 8) return false;
        const char* c = strchr(p, ',');
        f[k] = p;
        l[k] = c ? (int)(c - p) : (int)strlen(p);
        k++;
        if (!c) break;
        p = c + 1;
    }
    if (k != 7 || l[0] != 1 || f[0][0] != 'K') return false;
    MtChannel t;
    memset(&t, 0, sizeof(t));
    unsigned long idx, role, prec, flags;
    if (!numIn(f[1], l[1], MT_CHANNELS - 1, &idx) || !numIn(f[2], l[2], 2, &role) || !numIn(f[5], l[5], 32, &prec) ||
        !numIn(f[6], l[6], 7, &flags))
        return false;
    int nn = 0, pn = 0;
    if (!hexIn(f[3], l[3], (uint8_t*)t.name, MT_CH_NAME - 1, &nn)) return false;
    t.name[nn] = 0;
    if ((int)strlen(t.name) != nn) return false;
    if (!hexIn(f[4], l[4], t.psk, 32, &pn)) return false;
    t.pskLen = (uint8_t)pn;
    t.role = (uint8_t)role;
    if (t.role == MT_CH_OFF || (idx == 0) != (t.role == MT_CH_PRIMARY)) return false;   // the primary is index 0, only
    if (!mtChNameOk(t.name, t.role == MT_CH_PRIMARY)) return false;
    t.posPrecision = (uint32_t)prec;
    t.muted = flags & 1;
    t.uplink = flags & 2;
    t.downlink = flags & 4;
    *index = (int)idx;
    *ch = t;
    return true;
}

int mtChPosLine(const MtChannel* ch, int index, char* out, int cap) {
    if (ch->role == MT_CH_OFF || !ch->posSet) return 0;
    const int n = snprintf(out, (size_t)cap, "P,%d", index);
    return n > 0 && n < cap ? n : 0;
}
bool mtChPosParse(const char* line, int* index) {
    if (line[0] != 'P' || line[1] != ',' || line[2] < '0' || line[2] >= '0' + MT_CHANNELS || line[3]) return false;
    *index = line[2] - '0';
    return true;
}
