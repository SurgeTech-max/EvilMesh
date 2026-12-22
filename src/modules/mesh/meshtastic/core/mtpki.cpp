#include "mtpki.h"

#include <string.h>

#include "aesccm.h"
#include "sha256.h"
#include "x25519.h"

static void put32(uint8_t* p, uint32_t v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static void nonceFor(uint8_t nonce[13], uint32_t from, uint32_t id, uint32_t extraNonce) {
    put32(nonce, id);
    put32(nonce + 4, extraNonce);
    put32(nonce + 8, from);
    nonce[12] = 0;
}

bool mtPkiShared(const uint8_t ownPrivate[32], const uint8_t otherPublic[32], uint8_t key[32]) {
    uint8_t s[32];
    x25519(s, ownPrivate, otherPublic);
    const bool bad = x25519IsZero(s);
    sha256(s, 32, key);
    memset(s, 0, sizeof(s));
    if (bad) memset(key, 0, 32);
    return !bad;
}

int mtPkiSeal(const uint8_t key[32], uint32_t from, uint32_t id, uint32_t extraNonce, const uint8_t* in, int n, uint8_t* out) {
    if (n < 0) return -1;
    uint8_t nonce[13];
    nonceFor(nonce, from, id, extraNonce);
    if (!aesCcmSeal(key, 32, nonce, 13, nullptr, 0, in, (size_t)n, out, out + n, 8)) return -1;
    put32(out + n + 8, extraNonce);
    return n + MT_PKI_OVERHEAD;
}

int mtPkiOpen(const uint8_t key[32], uint32_t from, uint32_t id, const uint8_t* in, int n, uint8_t* out) {
    if (n <= MT_PKI_OVERHEAD) return -1;
    const int len = n - MT_PKI_OVERHEAD;
    const uint32_t extra = (uint32_t)in[len + 8] | (uint32_t)in[len + 9] << 8 | (uint32_t)in[len + 10] << 16 |
                           (uint32_t)in[len + 11] << 24;
    uint8_t nonce[13];
    nonceFor(nonce, from, id, extra);
    return aesCcmOpen(key, 32, nonce, 13, nullptr, 0, in, (size_t)len, out, in + len, 8) ? len : -1;
}

// ------------------------------------------------------------------ (1.40) keys as text
static const char B64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
static int b64Val(char c) {
    for (int i = 0; i < 64; i++) if (B64[i] == c) return i;
    if (c == '-') return 62;                                 // the URL-safe alphabet too
    if (c == '_') return 63;
    return -1;
}
static int hexDigit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}
bool mtKeyFromText(const char* s, uint8_t out[32]) {
    char t[80];
    int n = 0;
    for (; *s; s++) {
        if (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') continue;
        if (n >= (int)sizeof(t) - 1) return false;
        t[n++] = *s;
    }
    t[n] = 0;
    uint8_t k[32];
    bool ok = false;
    if (n == 64) {
        ok = true;
        for (int i = 0; i < 32 && ok; i++) {
            const int a = hexDigit(t[2 * i]), b = hexDigit(t[2 * i + 1]);
            ok = a >= 0 && b >= 0;
            if (ok) k[i] = (uint8_t)(a * 16 + b);
        }
    }
    if (!ok && (n == 44 || n == 43)) {                       // 32 bytes: 42 full characters and one with 2 bits, "="
        if (n == 44 && t[43] != '=') return false;
        uint32_t acc = 0;
        int bits = 0, o = 0;
        for (int i = 0; i < 43; i++) {
            const int v = b64Val(t[i]);
            if (v < 0) return false;
            acc = (acc << 6) | (uint32_t)v;
            bits += 6;
            if (bits >= 8) {
                bits -= 8;
                if (o < 32) k[o++] = (uint8_t)(acc >> bits);
                acc &= (1u << bits) - 1;
            }
        }
        ok = o == 32 && acc == 0;                            // the last character's spare bits must be 0
    }
    if (!ok) return false;
    uint8_t any = 0;
    for (int i = 0; i < 32; i++) any |= k[i];
    if (!any) return false;
    memcpy(out, k, 32);
    return true;
}
void mtKeyToBase64(const uint8_t k[32], char out[45]) {
    int o = 0;
    for (int i = 0; i < 33; i += 3) {
        const uint32_t v = (uint32_t)k[i] << 16 | (uint32_t)(i + 1 < 32 ? k[i + 1] : 0) << 8 | (uint32_t)(i + 2 < 32 ? k[i + 2] : 0);
        out[o++] = B64[(v >> 18) & 63];
        out[o++] = B64[(v >> 12) & 63];
        out[o++] = i + 1 < 32 ? B64[(v >> 6) & 63] : '=';
        out[o++] = i + 2 < 32 ? B64[v & 63] : '=';
    }
    out[44] = 0;
}
