#include "ed25519.h"

#include <stdlib.h>
#include <string.h>

// ------------------------------------------------------------------ SHA-512 (FIPS 180-4)
// The constants: the first 64 bits of the fractional parts of the cube roots of the first 80 primes (K) and of the
// square roots of the first 8 (the start value), worked out from that definition with exact integer roots.
static const uint64_t K512[80] = {
    0x428a2f98d728ae22ull, 0x7137449123ef65cdull, 0xb5c0fbcfec4d3b2full, 0xe9b5dba58189dbbcull,
    0x3956c25bf348b538ull, 0x59f111f1b605d019ull, 0x923f82a4af194f9bull, 0xab1c5ed5da6d8118ull,
    0xd807aa98a3030242ull, 0x12835b0145706fbeull, 0x243185be4ee4b28cull, 0x550c7dc3d5ffb4e2ull,
    0x72be5d74f27b896full, 0x80deb1fe3b1696b1ull, 0x9bdc06a725c71235ull, 0xc19bf174cf692694ull,
    0xe49b69c19ef14ad2ull, 0xefbe4786384f25e3ull, 0x0fc19dc68b8cd5b5ull, 0x240ca1cc77ac9c65ull,
    0x2de92c6f592b0275ull, 0x4a7484aa6ea6e483ull, 0x5cb0a9dcbd41fbd4ull, 0x76f988da831153b5ull,
    0x983e5152ee66dfabull, 0xa831c66d2db43210ull, 0xb00327c898fb213full, 0xbf597fc7beef0ee4ull,
    0xc6e00bf33da88fc2ull, 0xd5a79147930aa725ull, 0x06ca6351e003826full, 0x142929670a0e6e70ull,
    0x27b70a8546d22ffcull, 0x2e1b21385c26c926ull, 0x4d2c6dfc5ac42aedull, 0x53380d139d95b3dfull,
    0x650a73548baf63deull, 0x766a0abb3c77b2a8ull, 0x81c2c92e47edaee6ull, 0x92722c851482353bull,
    0xa2bfe8a14cf10364ull, 0xa81a664bbc423001ull, 0xc24b8b70d0f89791ull, 0xc76c51a30654be30ull,
    0xd192e819d6ef5218ull, 0xd69906245565a910ull, 0xf40e35855771202aull, 0x106aa07032bbd1b8ull,
    0x19a4c116b8d2d0c8ull, 0x1e376c085141ab53ull, 0x2748774cdf8eeb99ull, 0x34b0bcb5e19b48a8ull,
    0x391c0cb3c5c95a63ull, 0x4ed8aa4ae3418acbull, 0x5b9cca4f7763e373ull, 0x682e6ff3d6b2b8a3ull,
    0x748f82ee5defb2fcull, 0x78a5636f43172f60ull, 0x84c87814a1f0ab72ull, 0x8cc702081a6439ecull,
    0x90befffa23631e28ull, 0xa4506cebde82bde9ull, 0xbef9a3f7b2c67915ull, 0xc67178f2e372532bull,
    0xca273eceea26619cull, 0xd186b8c721c0c207ull, 0xeada7dd6cde0eb1eull, 0xf57d4f7fee6ed178ull,
    0x06f067aa72176fbaull, 0x0a637dc5a2c898a6ull, 0x113f9804bef90daeull, 0x1b710b35131c471bull,
    0x28db77f523047d84ull, 0x32caab7b40c72493ull, 0x3c9ebe0a15c9bebcull, 0x431d67c49c100d4cull,
    0x4cc5d4becb3e42b6ull, 0x597f299cfc657e2aull, 0x5fcb6fab3ad6faecull, 0x6c44198c4a475817ull};
static const uint64_t H512[8] = {
    0x6a09e667f3bcc908ull, 0xbb67ae8584caa73bull, 0x3c6ef372fe94f82bull, 0xa54ff53a5f1d36f1ull,
    0x510e527fade682d1ull, 0x9b05688c2b3e6c1full, 0x1f83d9abfb41bd6bull, 0x5be0cd19137e2179ull};

static uint64_t rotr(uint64_t x, int n) { return (x >> n) | (x << (64 - n)); }

static void sha512Block(Sha512* s, const uint8_t* p) {
    uint64_t w[80];
    for (int i = 0; i < 16; i++) {
        uint64_t v = 0;
        for (int j = 0; j < 8; j++) v = v << 8 | p[8 * i + j];
        w[i] = v;
    }
    for (int i = 16; i < 80; i++) {
        const uint64_t s0 = rotr(w[i - 15], 1) ^ rotr(w[i - 15], 8) ^ (w[i - 15] >> 7);
        const uint64_t s1 = rotr(w[i - 2], 19) ^ rotr(w[i - 2], 61) ^ (w[i - 2] >> 6);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint64_t a = s->h[0], b = s->h[1], c = s->h[2], d = s->h[3], e = s->h[4], f = s->h[5], g = s->h[6], h = s->h[7];
    for (int i = 0; i < 80; i++) {
        const uint64_t t1 = h + (rotr(e, 14) ^ rotr(e, 18) ^ rotr(e, 41)) + ((e & f) ^ (~e & g)) + K512[i] + w[i];
        const uint64_t t2 = (rotr(a, 28) ^ rotr(a, 34) ^ rotr(a, 39)) + ((a & b) ^ (a & c) ^ (b & c));
        h = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
    }
    s->h[0] += a; s->h[1] += b; s->h[2] += c; s->h[3] += d; s->h[4] += e; s->h[5] += f; s->h[6] += g; s->h[7] += h;
}

void sha512Init(Sha512* s) {
    memcpy(s->h, H512, sizeof(H512));
    s->n = 0;
    s->total = 0;
}

void sha512Update(Sha512* s, const void* data, size_t len) {
    const uint8_t* p = (const uint8_t*)data;
    s->total += len;
    while (len > 0) {
        size_t take = 128 - s->n;
        if (take > len) take = len;
        memcpy(s->buf + s->n, p, take);
        s->n += take;
        p += take;
        len -= take;
        if (s->n == 128) { sha512Block(s, s->buf); s->n = 0; }
    }
}

void sha512Final(Sha512* s, uint8_t out[64]) {
    const uint64_t bits = s->total * 8;
    const uint8_t one = 0x80;
    sha512Update(s, &one, 1);
    const uint8_t zero = 0;
    while (s->n != 112) sha512Update(s, &zero, 1);
    uint8_t len[16] = {0};                                   // the length in bits, 128 bits big-endian (high half 0)
    for (int i = 0; i < 8; i++) len[15 - i] = (uint8_t)(bits >> (8 * i));
    sha512Update(s, len, 16);
    for (int i = 0; i < 8; i++)
        for (int j = 0; j < 8; j++) out[8 * i + j] = (uint8_t)(s->h[i] >> (56 - 8 * j));
}

void sha512(const void* data, size_t len, uint8_t out[64]) {
    Sha512 s;
    sha512Init(&s);
    sha512Update(&s, data, len);
    sha512Final(&s, out);
}

// ------------------------------------------------------------------ the field, mod p = 2^255 - 19
// As in x25519.cpp: 16 limbs of 16 bits in int64, carried after each product.
typedef int64_t Fe[16];

static void carry(Fe o) {
    for (int i = 0; i < 16; i++) {
        const int64_t c = o[i] >> 16;
        o[i] -= c * 65536;
        if (i < 15) o[i + 1] += c;
        else o[0] += 38 * c;
    }
}
static void feSet(Fe o, const Fe a) { memcpy(o, a, sizeof(Fe)); }
static void feSmall(Fe o, int64_t v) { memset(o, 0, sizeof(Fe)); o[0] = v; }
static void feAdd(Fe o, const Fe a, const Fe b) { for (int i = 0; i < 16; i++) o[i] = a[i] + b[i]; }
static void feSub(Fe o, const Fe a, const Fe b) { for (int i = 0; i < 16; i++) o[i] = a[i] - b[i]; }
static void feMul(Fe o, const Fe a, const Fe b) {
    int64_t t[31];
    for (int i = 0; i < 31; i++) t[i] = 0;
    for (int i = 0; i < 16; i++)
        for (int j = 0; j < 16; j++) t[i + j] += a[i] * b[j];
    for (int i = 0; i < 15; i++) t[i] += 38 * t[i + 16];
    for (int i = 0; i < 16; i++) o[i] = t[i];
    carry(o);
    carry(o);
}
static void feSq(Fe o, const Fe a) { feMul(o, a, a); }
static void feSwap(Fe a, Fe b, int64_t swap) {
    const int64_t mask = -swap;
    for (int i = 0; i < 16; i++) {
        const int64_t t = mask & (a[i] ^ b[i]);
        a[i] ^= t;
        b[i] ^= t;
    }
}
static void feUnpack(Fe o, const uint8_t in[32]) {          // the top bit is not part of the value
    for (int i = 0; i < 16; i++) o[i] = in[2 * i] | (int64_t)in[2 * i + 1] << 8;
    o[15] &= 0x7fff;
}
static void fePack(uint8_t out[32], const Fe a) {           // the unique value in 0..p-1
    Fe t, m;
    feSet(t, a);
    carry(t);
    carry(t);
    carry(t);
    for (int pass = 0; pass < 2; pass++) {
        m[0] = t[0] - 0xffed;
        for (int i = 1; i < 15; i++) {
            m[i] = t[i] - 0xffff - ((m[i - 1] >> 16) & 1);
            m[i - 1] &= 0xffff;
        }
        m[15] = t[15] - 0x7fff - ((m[14] >> 16) & 1);
        m[14] &= 0xffff;
        const int64_t borrow = (m[15] >> 16) & 1;
        m[15] &= 0xffff;
        feSwap(t, m, 1 - borrow);
    }
    for (int i = 0; i < 16; i++) {
        out[2 * i] = (uint8_t)(t[i] & 0xff);
        out[2 * i + 1] = (uint8_t)(t[i] >> 8);
    }
}
static bool feEqual(const Fe a, const Fe b) {
    uint8_t x[32], y[32];
    fePack(x, a);
    fePack(y, b);
    uint8_t acc = 0;
    for (int i = 0; i < 32; i++) acc |= (uint8_t)(x[i] ^ y[i]);
    return acc == 0;
}
static bool feIsZero(const Fe a) {
    uint8_t x[32];
    fePack(x, a);
    uint8_t acc = 0;
    for (int i = 0; i < 32; i++) acc |= x[i];
    return acc == 0;
}
static int feParity(const Fe a) {                           // the "sign" of RFC 8032: the lowest bit of the value
    uint8_t x[32];
    fePack(x, a);
    return x[0] & 1;
}
// a^e for an exponent of the form lo, 0xff ... 0xff, hi (little-endian): p - 2, (p - 5) / 8 and (p - 1) / 4 all are.
static void fePowSpecial(Fe o, const Fe a, uint8_t lo, uint8_t hi) {
    uint8_t e[32];
    memset(e, 0xff, sizeof(e));
    e[0] = lo;
    e[31] = hi;
    Fe c;
    feSmall(c, 1);
    for (int bit = 255; bit >= 0; bit--) {
        feSq(c, c);
        if ((e[bit >> 3] >> (bit & 7)) & 1) feMul(c, c, a);
    }
    feSet(o, c);
}
static void feInv(Fe o, const Fe a) { fePowSpecial(o, a, 0xeb, 0x7f); }       // a^(p-2)

// ------------------------------------------------------------------ the curve: -x^2 + y^2 = 1 + d x^2 y^2
struct Pt {
    Fe x, y, z, t;                                           // extended coordinates: x = X/Z, y = Y/Z, x*y = T/Z
};

static bool ready = false;
static Fe D, D2, SQRTM1;                                     // d = -121665/121666, 2d, sqrt(-1)

// The working values (about 5 KB), in one block from the heap: taken when first needed, given back by ed25519Release
// (signing switched off), so the firmware carries none of it while signing is off.
struct Work {
    Pt base, pa, pr, sb, ka, r1, e;
    Fe add[8], dec[6];
    Sha512 s;
    uint8_t h[64], k[32], r[32];
};
static Work* W = nullptr;
#define BASE (W->base)

static bool decodePoint(Pt* p, const uint8_t in[32]);

bool ed25519Ready() {
    if (W) return true;
    W = (Work*)calloc(1, sizeof(Work));
    if (!W) return false;
    ready = false;                                           // the base point lives in the block: worked out again
    return true;
}

size_t ed25519WorkBytes() { return sizeof(Work); }

void ed25519Release() {
    if (!W) return;
    memset(W, 0, sizeof(Work));
    free(W);
    W = nullptr;
}

static void setup() {
    if (ready) return;
    Fe a, b;
    feSmall(a, 121666);
    feInv(b, a);
    feSmall(a, -121665);
    feMul(D, a, b);
    feAdd(D2, D, D);
    feSmall(a, 2);
    fePowSpecial(SQRTM1, a, 0xfb, 0x1f);                     // 2^((p-1)/4): 2 is not a square, so this squares to -1
    ready = true;                                            // (decodePoint below needs D and SQRTM1)
    uint8_t enc[32];                                         // the base point: y = 4/5, x "positive" (even)
    feSmall(a, 5);
    feInv(b, a);
    feSmall(a, 4);
    feMul(a, a, b);
    fePack(enc, a);
    decodePoint(&BASE, enc);
}

static void ptZero(Pt* p) {
    feSmall(p->x, 0);
    feSmall(p->y, 1);
    feSmall(p->z, 1);
    feSmall(p->t, 0);
}

// p = p + q, the complete formula for a = -1 (RFC 8032 section 5.1.4); also right when p and q are the same point
static void ptAdd(Pt* p, const Pt* q) {
    Fe* t = W->add;
    Fe &a = t[0], &b = t[1], &c = t[2], &d = t[3], &e = t[4], &f = t[5], &g = t[6], &h = t[7];
    feSub(a, p->y, p->x);
    feSub(h, q->y, q->x);
    feMul(a, a, h);
    feAdd(b, p->y, p->x);
    feAdd(h, q->y, q->x);
    feMul(b, b, h);
    feMul(c, p->t, D2);
    feMul(c, c, q->t);
    feMul(d, p->z, q->z);
    feAdd(d, d, d);
    feSub(e, b, a);
    feSub(f, d, c);
    feAdd(g, d, c);
    feAdd(h, b, a);
    feMul(p->x, e, f);
    feMul(p->y, g, h);
    feMul(p->t, e, h);
    feMul(p->z, f, g);
}

static void ptSwap(Pt* p, Pt* q, int64_t swap) {
    feSwap(p->x, q->x, swap);
    feSwap(p->y, q->y, swap);
    feSwap(p->z, q->z, swap);
    feSwap(p->t, q->t, swap);
}

// out = s * q for a 256-bit little-endian s, the same steps whatever s is (no branch on its bits)
static void ptMul(Pt* out, const uint8_t s[32], const Pt* q) {
    Pt& r1 = W->r1;
    ptZero(out);
    r1 = *q;
    for (int i = 255; i >= 0; i--) {
        const int64_t bit = (s[i >> 3] >> (i & 7)) & 1;
        ptSwap(out, &r1, bit);
        ptAdd(&r1, out);
        ptAdd(out, out);
        ptSwap(out, &r1, bit);
    }
}

static void encodePoint(uint8_t out[32], const Pt* p) {
    Fe zi, x, y;
    feInv(zi, p->z);
    feMul(x, p->x, zi);
    feMul(y, p->y, zi);
    fePack(out, y);
    out[31] |= (uint8_t)(feParity(x) << 7);
}

// RFC 8032 section 5.1.3. A y of p or more (not the canonical encoding) is refused.
static bool decodePoint(Pt* p, const uint8_t in[32]) {
    setup();
    Fe* w = W->dec;
    Fe &u = w[0], &v = w[1], &v3 = w[2], &x = w[3], &vx2 = w[4], &t = w[5];
    const int sign = in[31] >> 7;
    feUnpack(p->y, in);
    uint8_t again[32];
    fePack(again, p->y);
    again[31] |= (uint8_t)(sign << 7);
    if (memcmp(again, in, 32) != 0) return false;
    feSq(u, p->y);
    feMul(v, u, D);
    feSmall(t, 1);
    feSub(u, u, t);                                          // u = y^2 - 1
    feAdd(v, v, t);                                          // v = d y^2 + 1
    feSq(v3, v);
    feMul(v3, v3, v);                                        // v^3
    feSq(x, v3);
    feMul(x, x, v);
    feMul(x, x, u);                                          // u v^7
    fePowSpecial(x, x, 0xfd, 0x0f);                          // (u v^7)^((p-5)/8)
    feMul(x, x, v3);
    feMul(x, x, u);                                          // x = u v^3 (u v^7)^((p-5)/8)
    feSq(vx2, x);
    feMul(vx2, vx2, v);
    if (!feEqual(vx2, u)) {
        feSmall(t, 0);
        feSub(t, t, u);
        if (!feEqual(vx2, t)) return false;                  // no square root: not a point
        feMul(x, x, SQRTM1);
    }
    if (feIsZero(x) && sign) return false;
    if (feParity(x) != sign) {
        feSmall(t, 0);
        feSub(x, t, x);
    }
    feSet(p->x, x);
    feSmall(p->z, 1);
    feMul(p->t, p->x, p->y);
    return true;
}

// ------------------------------------------------------------------ scalars, mod L = 2^252 + 27742317777372353535851937790883648493
static const uint32_t LW[8] = {0x5cf5d3edu, 0x5812631au, 0xa2f79cd6u, 0x14def9deu, 0, 0, 0, 0x10000000u};

// out (32 bytes) = the little-endian number in (nw 32-bit words) mod L: long division one bit at a time, the
// subtraction always worked out and kept by a mask (the same steps whatever the value).
static void scReduce(uint8_t out[32], const uint32_t* in, int nw) {
    uint32_t r[9] = {0};
    for (int bit = nw * 32 - 1; bit >= 0; bit--) {
        for (int i = 8; i > 0; i--) r[i] = r[i] << 1 | r[i - 1] >> 31;
        r[0] = r[0] << 1 | ((in[bit >> 5] >> (bit & 31)) & 1);
        uint32_t t[9];
        uint64_t borrow = 0;
        for (int i = 0; i < 9; i++) {
            const uint64_t d = (uint64_t)r[i] - (i < 8 ? LW[i] : 0) - borrow;
            t[i] = (uint32_t)d;
            borrow = (d >> 32) & 1;
        }
        const uint32_t keep = (uint32_t)0 - (uint32_t)borrow;   // all ones: r was below L, keep r
        for (int i = 0; i < 9; i++) r[i] = (r[i] & keep) | (t[i] & ~keep);
    }
    for (int i = 0; i < 8; i++)
        for (int j = 0; j < 4; j++) out[4 * i + j] = (uint8_t)(r[i] >> (8 * j));
}
static void wordsOf(uint32_t* w, const uint8_t* b, int nbytes) {
    for (int i = 0; i < nbytes / 4; i++) w[i] = (uint32_t)b[4 * i] | (uint32_t)b[4 * i + 1] << 8 | (uint32_t)b[4 * i + 2] << 16 | (uint32_t)b[4 * i + 3] << 24;
}
static void scFromHash(uint8_t out[32], const uint8_t h[64]) {
    uint32_t w[16];
    wordsOf(w, h, 64);
    scReduce(out, w, 16);
}
// out = (h * a + r) mod L
static void scMulAdd(uint8_t out[32], const uint8_t h[32], const uint8_t a[32], const uint8_t r[32]) {
    uint32_t hw[8], aw[8], rw[8], prod[17] = {0};
    wordsOf(hw, h, 32);
    wordsOf(aw, a, 32);
    wordsOf(rw, r, 32);
    for (int i = 0; i < 8; i++) {
        uint64_t c = 0;
        for (int j = 0; j < 8; j++) {
            const uint64_t v = (uint64_t)hw[i] * aw[j] + prod[i + j] + c;
            prod[i + j] = (uint32_t)v;
            c = v >> 32;
        }
        prod[i + 8] += (uint32_t)c;
    }
    uint64_t c = 0;
    for (int i = 0; i < 17; i++) {
        const uint64_t v = (uint64_t)prod[i] + (i < 8 ? rw[i] : 0) + c;
        prod[i] = (uint32_t)v;
        c = v >> 32;
    }
    scReduce(out, prod, 17);
}
static bool scBelowL(const uint8_t s[32]) {
    uint32_t w[8];
    wordsOf(w, s, 32);
    for (int i = 7; i >= 0; i--) {
        if (w[i] < LW[i]) return true;
        if (w[i] > LW[i]) return false;
    }
    return false;                                            // equal to L
}

// ------------------------------------------------------------------ XEdDSA and Ed25519
bool xeddsaKeyPair(const uint8_t x25519Private[32], uint8_t a[32], uint8_t edPublic[32]) {
    uint8_t acc = 0;
    for (int i = 0; i < 32; i++) acc |= x25519Private[i];
    if (acc == 0 || !ed25519Ready()) return false;
    setup();
    uint8_t* k = W->k;
    Pt& e = W->e;
    memcpy(k, x25519Private, 32);                            // clamped as X25519 clamps it: the same point on both curves
    k[0] &= 248;
    k[31] &= 127;
    k[31] |= 64;
    ptMul(&e, k, &BASE);
    encodePoint(edPublic, &e);
    uint32_t w[8];
    wordsOf(w, k, 32);
    scReduce(a, w, 8);                                       // a = k mod L
    if (edPublic[31] & 0x80) {                               // the sign bit set: -k goes with the point -E (sign 0)
        const uint8_t zero[32] = {0};
        uint8_t minusOne[32];                                // L - 1, so that (L - 1) * a + 0 = -a mod L
        for (int i = 0; i < 8; i++)
            for (int j = 0; j < 4; j++) minusOne[4 * i + j] = (uint8_t)((i == 0 ? LW[0] - 1 : LW[i]) >> (8 * j));
        scMulAdd(a, minusOne, a, zero);
        edPublic[31] &= 0x7f;
    }
    memset(k, 0, 32);
    memset(&e, 0, sizeof(e));
    return true;
}

bool edFromX25519(const uint8_t u[32], uint8_t edPublic[32]) {
    Fe x, one, num, den;                                     // (needs only the field: no block)
    feUnpack(x, u);
    feSmall(one, 1);
    feSub(num, x, one);
    feAdd(den, x, one);
    if (feIsZero(den)) return false;
    feInv(den, den);
    feMul(num, num, den);                                    // y = (u - 1) / (u + 1)
    fePack(edPublic, num);                                   // sign bit 0
    return true;
}

bool xeddsaSign(uint8_t sig[64], const uint8_t a[32], const uint8_t edPublic[32], const uint8_t* msg, size_t len,
                const uint8_t z[64]) {
    if (!ed25519Ready()) return false;
    setup();
    Sha512& s = W->s;
    uint8_t *h = W->h, *r = W->r, *k = W->k;
    Pt& rp = W->e;
    uint8_t prefix[32];                                      // hash_1: the hash of (2^256 - 2) as 32 bytes, then the input
    memset(prefix, 0xff, sizeof(prefix));
    prefix[0] = 0xfe;
    sha512Init(&s);
    sha512Update(&s, prefix, 32);
    sha512Update(&s, a, 32);
    sha512Update(&s, msg, len);
    sha512Update(&s, z, 64);
    sha512Final(&s, h);
    scFromHash(r, h);
    ptMul(&rp, r, &BASE);
    encodePoint(sig, &rp);                                   // R
    sha512Init(&s);
    sha512Update(&s, sig, 32);
    sha512Update(&s, edPublic, 32);
    sha512Update(&s, msg, len);
    sha512Final(&s, h);
    scFromHash(k, h);
    scMulAdd(sig + 32, k, a, r);                             // s = r + k a
    memset(r, 0, 32);
    memset(h, 0, 64);
    memset(&s, 0, sizeof(s));
    return true;
}

bool ed25519Verify(const uint8_t sig[64], const uint8_t edPublic[32], const uint8_t* msg, size_t len) {
    if (!scBelowL(sig + 32) || !ed25519Ready()) return false;
    setup();
    Pt &pa = W->pa, &pr = W->pr, &sb = W->sb, &ka = W->ka;
    Sha512& s = W->s;
    uint8_t *h = W->h, *k = W->k;
    if (!decodePoint(&pa, edPublic) || !decodePoint(&pr, sig)) return false;
    sha512Init(&s);
    sha512Update(&s, sig, 32);
    sha512Update(&s, edPublic, 32);
    sha512Update(&s, msg, len);
    sha512Final(&s, h);
    scFromHash(k, h);
    ptMul(&sb, sig + 32, &BASE);
    ptMul(&ka, k, &pa);
    ptAdd(&pr, &ka);                                         // R + k A
    Fe l, r;                                                 // the same point: X1 Z2 = X2 Z1 and Y1 Z2 = Y2 Z1
    feMul(l, sb.x, pr.z);
    feMul(r, pr.x, sb.z);
    if (!feEqual(l, r)) return false;
    feMul(l, sb.y, pr.z);
    feMul(r, pr.y, sb.z);
    return feEqual(l, r);
}
