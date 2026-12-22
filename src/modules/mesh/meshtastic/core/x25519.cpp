#include "scratch.h"
#include "x25519.h"

#include <string.h>

typedef int64_t Fe[16];   // value = sum of limb[i] * 2^(16 i), taken mod p = 2^255 - 19

// Carry each limb into the next, leaving limbs 0..15 in 0..65535 (floor division); what goes past limb 15 is worth
// 2^256 = 38 (mod p), so it comes back into limb 0 times 38. Two passes settle any value this file makes.
static void carry(Fe o) {
    for (int i = 0; i < 16; i++) {
        const int64_t c = o[i] >> 16;          // arithmetic shift: floor, also for negative limbs
        o[i] -= c * 65536;
        if (i < 15) o[i + 1] += c;
        else o[0] += 38 * c;
    }
}

static void feSet(Fe o, const Fe a) { memcpy(o, a, sizeof(Fe)); }
static void feAdd(Fe o, const Fe a, const Fe b) { for (int i = 0; i < 16; i++) o[i] = a[i] + b[i]; }
static void feSub(Fe o, const Fe a, const Fe b) { for (int i = 0; i < 16; i++) o[i] = a[i] - b[i]; }

static void feMul(Fe o, const Fe a, const Fe b) {
    int64_t t[31];
    for (int i = 0; i < 31; i++) t[i] = 0;
    for (int i = 0; i < 16; i++)
        for (int j = 0; j < 16; j++) t[i + j] += a[i] * b[j];
    for (int i = 0; i < 15; i++) t[i] += 38 * t[i + 16];   // 2^(16 (i+16)) = 2^256 * 2^(16 i) = 38 * 2^(16 i)
    for (int i = 0; i < 16; i++) o[i] = t[i];
    carry(o);
    carry(o);
}

static void feSq(Fe o, const Fe a) { feMul(o, a, a); }

static void feMulSmall(Fe o, const Fe a, int64_t k) {
    for (int i = 0; i < 16; i++) o[i] = a[i] * k;
    carry(o);
    carry(o);
}

// a^(p-2) = 1/a. p - 2 = 2^255 - 21: every bit from 254 down to 0 is 1 except bits 2 and 4.
static void feInv(Fe o, const Fe a) {
    Fe c;
    feSet(c, a);
    for (int bit = 253; bit >= 0; bit--) {
        feSq(c, c);
        if (bit != 2 && bit != 4) feMul(c, c, a);
    }
    feSet(o, c);
}

// Swap a and b when `swap` is 1, with masks (no branch on the secret bit).
static void feSwap(Fe a, Fe b, int64_t swap) {
    const int64_t mask = -swap;
    for (int i = 0; i < 16; i++) {
        const int64_t t = mask & (a[i] ^ b[i]);
        a[i] ^= t;
        b[i] ^= t;
    }
}

static void feUnpack(Fe o, const uint8_t in[32]) {
    for (int i = 0; i < 16; i++) o[i] = in[2 * i] | (int64_t)in[2 * i + 1] << 8;
    o[15] &= 0x7fff;                               // the top bit of a u-coordinate is ignored (RFC 7748 section 5)
}

// The unique value in 0..p-1, as 32 little-endian bytes.
static void fePack(uint8_t out[32], const Fe a) {
    Fe t, m;
    feSet(t, a);
    carry(t);
    carry(t);
    carry(t);
    for (int pass = 0; pass < 2; pass++) {         // t < 2^256 < 3p: subtract p at most twice
        m[0] = t[0] - 0xffed;
        for (int i = 1; i < 15; i++) {
            m[i] = t[i] - 0xffff - ((m[i - 1] >> 16) & 1);
            m[i - 1] &= 0xffff;
        }
        m[15] = t[15] - 0x7fff - ((m[14] >> 16) & 1);
        m[14] &= 0xffff;
        const int64_t borrow = (m[15] >> 16) & 1;  // 1: t was below p, keep t
        m[15] &= 0xffff;
        feSwap(t, m, 1 - borrow);
    }
    for (int i = 0; i < 16; i++) {
        out[2 * i] = (uint8_t)(t[i] & 0xff);
        out[2 * i + 1] = (uint8_t)(t[i] >> 8);
    }
}

void x25519Clamp(uint8_t k[32]) {
    k[0] &= 248;
    k[31] &= 127;
    k[31] |= 64;
}

bool x25519IsZero(const uint8_t k[32]) {
    uint8_t acc = 0;
    for (int i = 0; i < 32; i++) acc |= k[i];
    return acc == 0;
}

void x25519(uint8_t out[32], const uint8_t scalar[32], const uint8_t point[32]) {
    // (kept off the stack: about 2 KB, and the Cardputer's loop task has 8 KB; called from one task only)
    MT_WORK(uint8_t[32], k);
    struct Work { Fe x1, x2, z2, x3, z3, a, aa, b, bb, e, c, d, da, cb, t; };
    MT_WORK(Work, w);
    Fe &x1 = w.x1, &x2 = w.x2, &z2 = w.z2, &x3 = w.x3, &z3 = w.z3, &a = w.a, &aa = w.aa, &b = w.b, &bb = w.bb, &e = w.e, &c = w.c, &d = w.d,
       &da = w.da, &cb = w.cb, &t = w.t;
    memcpy(k, scalar, 32);
    x25519Clamp(k);
    feUnpack(x1, point);
    memset(x2, 0, sizeof(Fe));
    x2[0] = 1;
    memset(z2, 0, sizeof(Fe));
    feSet(x3, x1);
    memset(z3, 0, sizeof(Fe));
    z3[0] = 1;
    int64_t swap = 0;
    for (int pos = 254; pos >= 0; pos--) {         // RFC 7748 section 5, the ladder as written there
        const int64_t bit = (k[pos >> 3] >> (pos & 7)) & 1;
        swap ^= bit;
        feSwap(x2, x3, swap);
        feSwap(z2, z3, swap);
        swap = bit;
        feAdd(a, x2, z2);
        feSq(aa, a);
        feSub(b, x2, z2);
        feSq(bb, b);
        feSub(e, aa, bb);
        feAdd(c, x3, z3);
        feSub(d, x3, z3);
        feMul(da, d, a);
        feMul(cb, c, b);
        feAdd(t, da, cb);
        feSq(x3, t);
        feSub(t, da, cb);
        feSq(t, t);
        feMul(z3, x1, t);
        feMul(x2, aa, bb);
        feMulSmall(t, e, 121665);
        feAdd(t, aa, t);
        feMul(z2, e, t);
    }
    feSwap(x2, x3, swap);
    feSwap(z2, z3, swap);
    feInv(z2, z2);
    feMul(x2, x2, z2);
    fePack(out, x2);
    memset(k, 0, sizeof(k));
    memset(x2, 0, sizeof(Fe));
    memset(x3, 0, sizeof(Fe));
}

void x25519Base(uint8_t out[32], const uint8_t scalar[32]) {
    uint8_t nine[32] = {9};
    x25519(out, scalar, nine);
}
