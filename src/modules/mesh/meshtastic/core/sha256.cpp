#include "sha256.h"

#include <string.h>

static const uint32_t K[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};

static inline uint32_t rotr(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }

static void compress(uint32_t h[8], const uint8_t b[64]) {
    uint32_t w[64];
    for (int i = 0; i < 16; i++)
        w[i] = ((uint32_t)b[i * 4] << 24) | ((uint32_t)b[i * 4 + 1] << 16) | ((uint32_t)b[i * 4 + 2] << 8) | b[i * 4 + 3];
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = h[0], bb = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
    for (int i = 0; i < 64; i++) {
        uint32_t S1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
        uint32_t ch = (e & f) ^ (~e & g);
        uint32_t t1 = hh + S1 + ch + K[i] + w[i];
        uint32_t S0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
        uint32_t mj = (a & bb) ^ (a & c) ^ (bb & c);
        uint32_t t2 = S0 + mj;
        hh = g; g = f; f = e; e = d + t1; d = c; c = bb; bb = a; a = t1 + t2;
    }
    h[0] += a; h[1] += bb; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
}

void sha256Init(Sha256* s) {
    static const uint32_t iv[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    memcpy(s->h, iv, sizeof(iv));
    s->len = 0;
}

void sha256Update(Sha256* s, const uint8_t* d, size_t n) {
    size_t have = (size_t)(s->len % 64);
    s->len += n;
    while (n > 0) {
        size_t take = 64 - have;
        if (take > n) take = n;
        memcpy(s->buf + have, d, take);
        have += take; d += take; n -= take;
        if (have == 64) { compress(s->h, s->buf); have = 0; }
    }
}

void sha256Final(Sha256* s, uint8_t out[32]) {
    uint64_t bits = s->len * 8;
    uint8_t pad[72];
    size_t have = (size_t)(s->len % 64);
    size_t padLen = (have < 56) ? 56 - have : 120 - have;
    memset(pad, 0, sizeof(pad));
    pad[0] = 0x80;
    for (int i = 0; i < 8; i++) pad[padLen + i] = (uint8_t)(bits >> (56 - 8 * i));
    sha256Update(s, pad, padLen + 8);
    for (int i = 0; i < 8; i++) {
        out[i * 4] = (uint8_t)(s->h[i] >> 24); out[i * 4 + 1] = (uint8_t)(s->h[i] >> 16);
        out[i * 4 + 2] = (uint8_t)(s->h[i] >> 8); out[i * 4 + 3] = (uint8_t)s->h[i];
    }
}

void sha256(const uint8_t* d, size_t n, uint8_t out[32]) {
    Sha256 s;
    sha256Init(&s);
    sha256Update(&s, d, n);
    sha256Final(&s, out);
}

// The two half-finished hashes of HMAC (key ^ ipad and key ^ opad already taken in), so that
// PBKDF2 does not hash the key again on every round.
struct Hmac { Sha256 in, out; };

static void hmacStart(Hmac* h, const uint8_t* key, size_t kn) {
    uint8_t k[64];
    memset(k, 0, sizeof(k));
    if (kn > 64) sha256(key, kn, k);
    else if (kn) memcpy(k, key, kn);
    uint8_t pad[64];
    for (int i = 0; i < 64; i++) pad[i] = (uint8_t)(k[i] ^ 0x36);
    sha256Init(&h->in);
    sha256Update(&h->in, pad, 64);
    for (int i = 0; i < 64; i++) pad[i] = (uint8_t)(k[i] ^ 0x5c);
    sha256Init(&h->out);
    sha256Update(&h->out, pad, 64);
}

static void hmacRun(const Hmac* h, const uint8_t* d1, size_t n1, const uint8_t* d2, size_t n2, uint8_t out[32]) {
    Sha256 s = h->in;
    if (n1) sha256Update(&s, d1, n1);
    if (n2) sha256Update(&s, d2, n2);
    uint8_t inner[32];
    sha256Final(&s, inner);
    s = h->out;
    sha256Update(&s, inner, 32);
    sha256Final(&s, out);
}

void hmacSha256(const uint8_t* key, size_t kn, const uint8_t* d, size_t n, uint8_t out[32]) {
    Hmac h;
    hmacStart(&h, key, kn);
    hmacRun(&h, d, n, nullptr, 0, out);
}

void pbkdf2Sha256(const uint8_t* pw, size_t pn, const uint8_t* salt, size_t sn, uint32_t rounds,
                  uint8_t* out, size_t on) {
    Hmac h;
    hmacStart(&h, pw, pn);
    uint32_t block = 1;
    while (on > 0) {
        uint8_t idx[4] = {(uint8_t)(block >> 24), (uint8_t)(block >> 16), (uint8_t)(block >> 8), (uint8_t)block};
        uint8_t u[32], t[32];
        hmacRun(&h, salt, sn, idx, 4, u);
        memcpy(t, u, 32);
        for (uint32_t r = 1; r < rounds; r++) {
            hmacRun(&h, u, 32, nullptr, 0, u);
            for (int i = 0; i < 32; i++) t[i] ^= u[i];
        }
        size_t take = on < 32 ? on : 32;
        memcpy(out, t, take);
        out += take; on -= take; block++;
    }
}
