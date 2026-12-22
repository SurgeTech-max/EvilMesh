#include "scratch.h"
#include "mtstore.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int putHex(char* out, int cap, int at, const char* s, int maxLen) {
    static const char H[] = "0123456789abcdef";
    for (int i = 0; s[i] && i < maxLen; i++) {
        if (at + 2 >= cap) return -1;
        const uint8_t b = (uint8_t)s[i];
        out[at++] = H[b >> 4];
        out[at++] = H[b & 15];
    }
    out[at] = 0;
    return at;
}

static int nib(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// A hex field into a string of at most cap - 1 characters: false if it is not hex, too long, or holds a 0 byte.
static bool getHex(const char* s, int len, char* out, int cap) {
    if (len % 2 || len / 2 > cap - 1) return false;
    for (int i = 0; i < len; i += 2) {
        const int a = nib(s[i]), b = nib(s[i + 1]);
        if (a < 0 || b < 0 || (a | b) == 0) return false;
        out[i / 2] = (char)(a << 4 | b);
    }
    out[len / 2] = 0;
    return true;
}

// Split a line at commas: up to `max` fields (pointers into the line, with their lengths). The count, or -1.
static int split(const char* line, const char** f, int* len, int max) {
    int n = 0;
    const char* p = line;
    for (;;) {
        if (n == max) return -1;
        const char* c = strchr(p, ',');
        f[n] = p;
        len[n] = c ? (int)(c - p) : (int)strlen(p);
        n++;
        if (!c) return n;
        p = c + 1;
    }
}

// A whole decimal or hex field, in range; false for anything else (an empty field, a sign where none belongs, junk).
static bool num(const char* s, int len, bool hex, long long lo, long long hi, long long* v) {
    if (len <= 0 || len > 12) return false;
    char b[16];
    memcpy(b, s, (size_t)len);
    b[len] = 0;
    if (hex) { for (int i = 0; i < len; i++) if (nib(b[i]) < 0) return false; }
    else { for (int i = 0; i < len; i++) if (!((b[i] >= '0' && b[i] <= '9') || (i == 0 && b[i] == '-' && len > 1))) return false; }
    char* end = nullptr;
    const long long x = strtoll(b, &end, hex ? 16 : 10);
    if (!end || *end || x < lo || x > hi) return false;
    *v = x;
    return true;
}

int mtsNodeLine(const MtNodeRec* r, char* out, int cap) {
    const int snr4 = (int)(r->snr * 4.0f);
    int n = snprintf(out, (size_t)cap, "N,%08lx,%lu,%d,%lu,%u,%d,%u,%d,%d,%ld,%ld,%ld,%lu,", (unsigned long)r->num, (unsigned long)r->heardUnix,
                     (r->hasUser ? 1 : 0) | (r->hasPos ? 2 : 0), (unsigned long)r->hw, (unsigned)r->role, (int)r->hops, (unsigned)(r->ch > 1 ? 0 : r->ch),
                     snr4 < -9999 ? -9999 : snr4 > 9999 ? 9999 : snr4, r->rssi < -999 ? -999 : r->rssi > 999 ? 999 : r->rssi, (long)r->latI,
                     (long)r->lonI, (long)(r->alt < -1000000 ? -1000000 : r->alt > 1000000 ? 1000000 : r->alt), (unsigned long)r->posTime);
    if (n < 0 || n >= cap) return 0;
    n = putHex(out, cap, n, r->shortName, (int)sizeof(r->shortName) - 1);
    if (n < 0 || n + 1 >= cap) return 0;
    out[n++] = ',';
    n = putHex(out, cap, n, r->longName, (int)sizeof(r->longName) - 1);
    return n < 0 ? 0 : n;
}

bool mtsNodeParse(const char* line, MtNodeRec* r) {
    const char* f[17];
    int l[17];
    if (split(line, f, l, 17) != 16 || l[0] != 1 || f[0][0] != 'N') return false;
    long long v[14];
    static const struct { bool hex; long long lo, hi; } R[14] = {
        {false, 0, 0}, {true, 1, 0xFFFFFFFEll}, {false, 0, 0xFFFFFFFFll}, {false, 0, 3}, {false, 0, 0xFFFFFFFFll}, {false, 0, 255},
        {false, -1, 7}, {false, 0, 1}, {false, -9999, 9999}, {false, -999, 999}, {false, -900000000ll, 900000000ll},
        {false, -1800000000ll, 1800000000ll}, {false, -1000000ll, 1000000ll}, {false, 0, 0xFFFFFFFFll}};
    for (int i = 1; i < 14; i++)
        if (!num(f[i], l[i], R[i].hex, R[i].lo, R[i].hi, &v[i])) return false;
    MtNodeRec t;
    memset(&t, 0, sizeof(t));
    t.num = (uint32_t)v[1];
    t.heardUnix = (uint32_t)v[2];
    t.hasUser = (v[3] & 1) != 0;
    t.hasPos = (v[3] & 2) != 0;
    t.hw = (uint32_t)v[4];
    t.role = (uint8_t)v[5];
    t.hops = (int8_t)v[6];
    t.ch = (uint8_t)v[7];
    t.snr = (float)v[8] / 4.0f;
    t.rssi = (int)v[9];
    t.latI = (int32_t)v[10];
    t.lonI = (int32_t)v[11];
    t.alt = (int32_t)v[12];
    t.posTime = (uint32_t)v[13];
    if (!getHex(f[14], l[14], t.shortName, (int)sizeof(t.shortName)) && l[14] != 0) return false;
    if (!getHex(f[15], l[15], t.longName, (int)sizeof(t.longName)) && l[15] != 0) return false;
    if (l[14] == 0) t.shortName[0] = 0;
    if (l[15] == 0) t.longName[0] = 0;
    *r = t;
    return true;
}

int mtsChatLine(const MtChat* c, char* out, int cap) {
    int n = snprintf(out, (size_t)cap, "C,%08lx,%08lx,%08lx,%lu,%u,%u,%d,%08lx,", (unsigned long)c->from, (unsigned long)c->to,
                     (unsigned long)c->id, (unsigned long)c->unixT, (unsigned)c->state, (unsigned)(c->ch > 1 ? 0 : c->ch),
                     (c->pki ? 1 : 0) | (c->fromPhone ? 2 : 0) | (c->phoneHas ? 4 : 0) | (c->reaction ? 8 : 0), (unsigned long)c->replyId);
    if (n < 0 || n >= cap) return 0;
    n = putHex(out, cap, n, c->text, MT_TEXT_MAX);
    if (n < 0 || n + 1 >= cap) return 0;
    out[n++] = ',';
    n = putHex(out, cap, n, c->emo, (int)sizeof(c->emo) - 1);
    return n < 0 ? 0 : n;
}

bool mtsChatParse(const char* line, MtChat* c) {
    const char* f[12];
    int l[12];
    if (split(line, f, l, 12) != 11 || l[0] != 1 || f[0][0] != 'C') return false;
    long long v[9];
    static const struct { bool hex; long long lo, hi; } R[9] = {
        {false, 0, 0}, {true, 0, 0xFFFFFFFFll}, {true, 0, 0xFFFFFFFFll}, {true, 0, 0xFFFFFFFFll}, {false, 0, 0xFFFFFFFFll},
        {false, 0, MTC_FAILED}, {false, 0, 1}, {false, 0, 15}, {true, 0, 0xFFFFFFFFll}};
    for (int i = 1; i < 9; i++)
        if (!num(f[i], l[i], R[i].hex, R[i].lo, R[i].hi, &v[i])) return false;
    MT_WORK(MtChat, t);                                        // (about 240 bytes: off the stack)
    memset(&t, 0, sizeof(t));
    if (!getHex(f[9], l[9], t.text, (int)sizeof(t.text)) || !t.text[0]) return false;
    if (l[10] && !getHex(f[10], l[10], t.emo, (int)sizeof(t.emo))) return false;
    t.from = (uint32_t)v[1];
    t.to = (uint32_t)v[2];
    t.id = (uint32_t)v[3];
    t.unixT = (uint32_t)v[4];
    t.state = (uint8_t)v[5];
    t.ch = (uint8_t)v[6];
    t.pki = (v[7] & 1) != 0;
    t.fromPhone = (v[7] & 2) != 0;
    t.phoneHas = (v[7] & 4) != 0;
    t.reaction = (v[7] & 8) != 0;
    t.replyId = (uint32_t)v[8];
    *c = t;
    return true;
}

int mtsWaypointLine(const MtWpRec* r, char* out, int cap) {
    const MtWaypoint& w = r->w;
    int n = snprintf(out, (size_t)cap, "W,%08lx,%08lx,%ld,%ld,%lu,%08lx,%08lx,%lu,%u,", (unsigned long)w.id, (unsigned long)r->from,
                     (long)w.latI, (long)w.lonI, (unsigned long)w.expire, (unsigned long)w.lockedTo, (unsigned long)w.icon,
                     (unsigned long)r->heardUnix, (unsigned)(r->ch < MT_CHANNELS ? r->ch : 0));
    if (n < 0 || n >= cap) return 0;
    n = putHex(out, cap, n, w.name, (int)sizeof(w.name) - 1);
    if (n < 0 || n + 1 >= cap) return 0;
    out[n++] = ',';
    n = putHex(out, cap, n, w.desc, (int)sizeof(w.desc) - 1);
    return n < 0 ? 0 : n;
}

bool mtsWaypointParse(const char* line, MtWpRec* r) {
    const char* f[13];
    int l[13];
    if (split(line, f, l, 13) != 12 || l[0] != 1 || f[0][0] != 'W') return false;
    long long v[10];
    static const struct { bool hex; long long lo, hi; } R[10] = {
        {false, 0, 0}, {true, 1, 0xFFFFFFFFll}, {true, 1, 0xFFFFFFFEll}, {false, -900000000ll, 900000000ll},
        {false, -1800000000ll, 1800000000ll}, {false, 0, 0xFFFFFFFFll}, {true, 0, 0xFFFFFFFFll}, {true, 0, 0xFFFFFFFFll},
        {false, 0, 0xFFFFFFFFll}, {false, 0, MT_CHANNELS - 1}};
    for (int i = 1; i < 10; i++)
        if (!num(f[i], l[i], R[i].hex, R[i].lo, R[i].hi, &v[i])) return false;
    if (v[3] == 0 && v[4] == 0) return false;               // (a waypoint at 0, 0 is never kept)
    MtWpRec t;
    memset(&t, 0, sizeof(t));
    if (l[10] && !getHex(f[10], l[10], t.w.name, (int)sizeof(t.w.name))) return false;
    if (l[11] && !getHex(f[11], l[11], t.w.desc, (int)sizeof(t.w.desc))) return false;
    t.w.id = (uint32_t)v[1];
    t.from = (uint32_t)v[2];
    t.w.hasLat = t.w.hasLon = true;
    t.w.latI = (int32_t)v[3];
    t.w.lonI = (int32_t)v[4];
    t.w.expire = (uint32_t)v[5];
    t.w.lockedTo = (uint32_t)v[6];
    t.w.icon = (uint32_t)v[7];
    t.heardUnix = (uint32_t)v[8];
    t.ch = (uint8_t)v[9];
    *r = t;
    return true;
}

// (1.42) Channels 2 to 7: 1.41 reads only 0 and 1 and drops a line with another (and saves without it), so the
// N and C lines say 0 and the channel follows on a line of its own, which 1.41 skips and 1.42 reads.
int mtsNodeChLine(const MtNodeRec* r, char* out, int cap) {
    if (r->ch <= 1 || r->ch >= MT_CHANNELS) return 0;
    const int n = snprintf(out, (size_t)cap, "X,%08lx,%u", (unsigned long)r->num, (unsigned)r->ch);
    return n > 0 && n < cap ? n : 0;
}
int mtsNodeRawLine(const MtNodeRec* r, char* out, int cap) {
    if (!r->rawShort[0] && !r->rawLong[0]) return 0;
    int n = snprintf(out, (size_t)cap, "G,%08lx,", (unsigned long)r->num);
    if (n < 0 || n >= cap) return 0;
    n = putHex(out, cap, n, r->rawShort, (int)sizeof(r->rawShort) - 1);
    if (n < 0 || n + 1 >= cap) return 0;
    out[n++] = ',';
    n = putHex(out, cap, n, r->rawLong, (int)sizeof(r->rawLong) - 1);
    return n < 0 ? 0 : n;
}
bool mtsNodeRawParse(const char* line, uint32_t* numOut, char shortName[5], char longName[40]) {
    const char* f[5];
    int l[5];
    long long a;
    if (split(line, f, l, 5) != 4 || l[0] != 1 || f[0][0] != 'G' || !num(f[1], l[1], true, 1, 0xFFFFFFFEll, &a)) return false;
    char s[5] = "", g[40] = "";
    if (l[2] && !getHex(f[2], l[2], s, (int)sizeof(s))) return false;
    if (l[3] && !getHex(f[3], l[3], g, (int)sizeof(g))) return false;
    memcpy(shortName, s, sizeof(s));
    memcpy(longName, g, sizeof(g));
    *numOut = (uint32_t)a;
    return true;
}
int mtsChatRawLine(const MtMesh* m, const MtChat* c, char* out, int cap) {
    if (!c->rawLen || !c->rawAt) return 0;
    int n = snprintf(out, (size_t)cap, "U,%08lx,%08lx,", (unsigned long)c->from, (unsigned long)c->id);
    if (n < 0 || n + 2 * c->rawLen >= cap) return 0;
    for (int i = 0; i < c->rawLen; i++) n += snprintf(out + n, 3, "%02x", m->rawText[c->rawAt - 1][i]);
    return n;
}
bool mtsChatRawParse(const char* line, uint32_t* from, uint32_t* id, uint8_t* raw, int cap, int* len) {
    const char* f[5];
    int l[5];
    long long a, b;
    if (split(line, f, l, 5) != 4 || l[0] != 1 || f[0][0] != 'U' || !num(f[1], l[1], true, 1, 0xFFFFFFFEll, &a) ||
        !num(f[2], l[2], true, 0, 0xFFFFFFFFll, &b) || l[3] < 2 || l[3] % 2 || l[3] / 2 > cap) return false;
    auto nib = [](char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1; };
    for (int i = 0; i < l[3]; i += 2) {                      // (any byte, a zero too: the sender's own)
        const int h = nib(f[3][i]), k = nib(f[3][i + 1]);
        if (h < 0 || k < 0) return false;
        raw[i / 2] = (uint8_t)(h << 4 | k);
    }
    *from = (uint32_t)a;
    *id = (uint32_t)b;
    *len = l[3] / 2;
    return true;
}
// (1.46) A node's marks (favourite, ignored, muted) on a line of their own too: 1.45 skips it.
int mtsNodeFlagLine(const MtNodeRec* r, char* out, int cap) {
    if (!r->flags) return 0;
    const int n = snprintf(out, (size_t)cap, "F,%08lx,%u", (unsigned long)r->num, (unsigned)r->flags);
    return n > 0 && n < cap ? n : 0;
}
bool mtsNodeFlagParse(const char* line, uint32_t* numOut, uint8_t* flags) {
    const char* f[4];
    int l[4];
    long long a, b;
    if (split(line, f, l, 4) != 3 || l[0] != 1 || f[0][0] != 'F' || !num(f[1], l[1], true, 1, 0xFFFFFFFEll, &a) ||
        !num(f[2], l[2], false, 1, 7, &b)) return false;
    *numOut = (uint32_t)a;
    *flags = (uint8_t)b;
    return true;
}
int mtsChatChLine(const MtChat* c, char* out, int cap) {
    if (c->ch <= 1 || c->ch >= MT_CHANNELS) return 0;
    const int n = snprintf(out, (size_t)cap, "Y,%08lx,%08lx,%u", (unsigned long)c->from, (unsigned long)c->id, (unsigned)c->ch);
    return n > 0 && n < cap ? n : 0;
}
bool mtsChParse(const char* line, char* kind, uint32_t* a, uint32_t* b, uint8_t* ch) {
    const char* f[5];
    int l[5];
    const int n = split(line, f, l, 5);
    if (n < 3 || l[0] != 1 || (f[0][0] != 'X' && f[0][0] != 'Y') || n != (f[0][0] == 'X' ? 3 : 4)) return false;
    long long v[3];
    if (!num(f[1], l[1], true, 0, 0xFFFFFFFFll, &v[0])) return false;
    if (n == 4 && !num(f[2], l[2], true, 0, 0xFFFFFFFFll, &v[1])) return false;
    if (!num(f[n - 1], l[n - 1], false, 2, MT_CHANNELS - 1, &v[2])) return false;
    *kind = f[0][0];
    *a = (uint32_t)v[0];
    *b = n == 4 ? (uint32_t)v[1] : 0;
    *ch = (uint8_t)v[2];
    return true;
}

// ------------------------------------------------------------------ (1.46) settings from the phone app
void mtsAppDefaults(MtAppSet* a) {
    memset(a, 0, sizeof(*a));
    a->rxBoost = a->smart = true;
    a->smartM = MT_SMART_M;
    a->smartS = MT_SMART_S;
}
int mtsAppFormat(const MtAppSet* a, char* out, int cap) {
    int n = snprintf(out, (size_t)cap, "TXPOWER:%u\nRXBOOST:%d\nNOMQTT:%d\nUNMSG:%d\nSMART:%d,%u,%u\nPIN:%06lu\n", (unsigned)a->txPower, a->rxBoost ? 1 : 0,
                     a->ignoreMqtt ? 1 : 0, a->unmessageable ? 1 : 0, a->smart ? 1 : 0, (unsigned)a->smartM, (unsigned)a->smartS, (unsigned long)a->pin);
    if (n > 0 && n < cap) n += snprintf(out + n, (size_t)(cap - n), "NEIGH:%d,%lu,%d\n", a->neigh ? 1 : 0, (unsigned long)a->neighS, a->neighAir ? 1 : 0);
    if (n > 0 && n < cap && a->fixedPos)
        n += snprintf(out + n, (size_t)(cap - n), "FIXED:%ld,%ld,%ld\n", (long)a->latI, (long)a->lonI, (long)a->alt);
    return n > 0 && n < cap ? n : 0;
}
bool mtsAppLine(const char* line, MtAppSet* a) {
    const char* c = strchr(line, ':');
    if (!c) return false;
    const char* f[4];
    int l[4];
    const int n = split(c + 1, f, l, 4);
    const size_t k = (size_t)(c - line);
    auto is = [&](const char* key) { return strlen(key) == k && strncmp(line, key, k) == 0; };
    long long v[3];
    if (is("FIXED")) {
        if (n != 3 || !num(f[0], l[0], false, -900000000ll, 900000000ll, &v[0]) || !num(f[1], l[1], false, -1800000000ll, 1800000000ll, &v[1]) ||
            !num(f[2], l[2], false, -1000000ll, 1000000ll, &v[2])) return false;
        a->fixedPos = true;
        a->latI = (int32_t)v[0];
        a->lonI = (int32_t)v[1];
        a->alt = (int32_t)v[2];
        return true;
    }
    if (is("NEIGH")) {
        if (n != 3 || !num(f[0], l[0], false, 0, 1, &v[0]) || !num(f[1], l[1], false, 0, 7 * 86400, &v[1]) || !num(f[2], l[2], false, 0, 1, &v[2]) ||
            (v[1] && v[1] < (long long)MT_NEIGH_MIN_S)) return false;
        a->neigh = v[0] != 0;
        a->neighS = (uint32_t)v[1];
        a->neighAir = v[2] != 0;
        return true;
    }
    if (is("SMART")) {
        if (n != 3 || !num(f[0], l[0], false, 0, 1, &v[0]) || !num(f[1], l[1], false, 1, 65535, &v[1]) || !num(f[2], l[2], false, MT_SMART_S, 65535, &v[2])) return false;
        a->smart = v[0] != 0;
        a->smartM = (uint16_t)v[1];
        a->smartS = (uint16_t)v[2];
        return true;
    }
    if (n != 1) return false;
    if (is("PIN")) {
        if (!num(f[0], l[0], false, 0, 999999, &v[0]) || (v[0] && v[0] < 100000)) return false;
        a->pin = (uint32_t)v[0];
        return true;
    }
    if (is("TXPOWER")) {
        if (!num(f[0], l[0], false, 0, 30, &v[0])) return false;
        a->txPower = (uint8_t)v[0];
        return true;
    }
    if (!num(f[0], l[0], false, 0, 1, &v[0])) return false;
    if (is("RXBOOST")) a->rxBoost = v[0] != 0;
    else if (is("NOMQTT")) a->ignoreMqtt = v[0] != 0;
    else if (is("UNMSG")) a->unmessageable = v[0] != 0;
    else return false;
    return true;
}
