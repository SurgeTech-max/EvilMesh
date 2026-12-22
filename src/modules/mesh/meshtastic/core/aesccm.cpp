#include "aesccm.h"

#include <string.h>

#include "aes.h"

static bool lengthsOk(int nonceLen, int tagLen, size_t n) {
    if (nonceLen < 7 || nonceLen > 13 || tagLen < 4 || tagLen > 16 || (tagLen & 1)) return false;
    const int L = 15 - nonceLen;                           // bytes of the message length field
    return L >= 8 || n < ((uint64_t)1 << (8 * L));
}

// Counter block A_i: flags (L - 1), the nonce, then i in L bytes, big-endian (RFC 3610 section 2.3).
static void counterBlock(uint8_t a[16], const uint8_t* nonce, int nonceLen, uint32_t i) {
    const int L = 15 - nonceLen;
    memset(a, 0, 16);
    a[0] = (uint8_t)(L - 1);
    memcpy(a + 1, nonce, (size_t)nonceLen);
    for (int k = 0; k < L && k < 4; k++) a[15 - k] = (uint8_t)(i >> (8 * k));
}

// The CBC-MAC over B_0, the associated data (with its length) and the message (RFC 3610 section 2.2).
static void cbcMac(const Aes* aes, const uint8_t* nonce, int nonceLen, const uint8_t* aad, size_t aadLen, const uint8_t* m,
                   size_t n, int tagLen, uint8_t x[16]) {
    const int L = 15 - nonceLen;
    uint8_t b[16];
    b[0] = (uint8_t)((aadLen ? 64 : 0) | (((tagLen - 2) / 2) << 3) | (L - 1));
    memcpy(b + 1, nonce, (size_t)nonceLen);
    for (int k = 0; k < L; k++) b[15 - k] = k < 8 ? (uint8_t)((uint64_t)n >> (8 * k)) : 0;
    aesEncryptBlock(aes, b, x);
    if (aadLen) {                                          // l(a) then a, zero-padded to whole blocks
        uint8_t blk[16];
        size_t used;
        memset(blk, 0, 16);
        if (aadLen < 0xFF00) {
            blk[0] = (uint8_t)(aadLen >> 8);
            blk[1] = (uint8_t)aadLen;
            used = 2;
        } else {                                           // 0xFFFE then 4 bytes (associated data under 4 GB)
            blk[0] = 0xFF;
            blk[1] = 0xFE;
            for (int k = 0; k < 4; k++) blk[2 + k] = (uint8_t)((uint64_t)aadLen >> (8 * (3 - k)));
            used = 6;
        }
        size_t i = 0;
        for (;;) {
            while (used < 16 && i < aadLen) blk[used++] = aad[i++];
            for (int k = 0; k < 16; k++) x[k] ^= blk[k];
            aesEncryptBlock(aes, x, x);
            if (i >= aadLen) break;
            memset(blk, 0, 16);
            used = 0;
        }
    }
    for (size_t off = 0; off < n; off += 16) {
        const size_t len = n - off < 16 ? n - off : 16;
        for (size_t k = 0; k < len; k++) x[k] ^= m[off + k];
        aesEncryptBlock(aes, x, x);
    }
}

// XOR with the key stream S_1, S_2, ... (counter mode from A_1).
static void ctr(const Aes* aes, const uint8_t* nonce, int nonceLen, const uint8_t* in, size_t n, uint8_t* out) {
    uint8_t a[16], s[16];
    uint32_t i = 1;
    for (size_t off = 0; off < n; off += 16, i++) {
        counterBlock(a, nonce, nonceLen, i);
        aesEncryptBlock(aes, a, s);
        const size_t len = n - off < 16 ? n - off : 16;
        for (size_t k = 0; k < len; k++) out[off + k] = in[off + k] ^ s[k];
    }
}

bool aesCcmSeal(const uint8_t* key, size_t keyLen, const uint8_t* nonce, int nonceLen, const uint8_t* aad, size_t aadLen,
                const uint8_t* in, size_t n, uint8_t* out, uint8_t* tag, int tagLen) {
    Aes aes;
    if (!lengthsOk(nonceLen, tagLen, n) || !aesInit(&aes, key, keyLen)) return false;
    uint8_t x[16], a[16], s0[16];
    cbcMac(&aes, nonce, nonceLen, aad, aadLen, in, n, tagLen, x);   // the tag is over the plain text: before `out`
    ctr(&aes, nonce, nonceLen, in, n, out);
    counterBlock(a, nonce, nonceLen, 0);
    aesEncryptBlock(&aes, a, s0);
    for (int k = 0; k < tagLen; k++) tag[k] = x[k] ^ s0[k];
    memset(&aes, 0, sizeof(aes));
    return true;
}

bool aesCcmOpen(const uint8_t* key, size_t keyLen, const uint8_t* nonce, int nonceLen, const uint8_t* aad, size_t aadLen,
                const uint8_t* in, size_t n, uint8_t* out, const uint8_t* tag, int tagLen) {
    Aes aes;
    if (!lengthsOk(nonceLen, tagLen, n) || !aesInit(&aes, key, keyLen)) return false;
    uint8_t x[16], a[16], s0[16];
    ctr(&aes, nonce, nonceLen, in, n, out);
    cbcMac(&aes, nonce, nonceLen, aad, aadLen, out, n, tagLen, x);
    counterBlock(a, nonce, nonceLen, 0);
    aesEncryptBlock(&aes, a, s0);
    uint8_t diff = 0;                                      // compared in full, whatever differs first
    for (int k = 0; k < tagLen; k++) diff |= (uint8_t)(tag[k] ^ x[k] ^ s0[k]);
    memset(&aes, 0, sizeof(aes));
    if (diff) {
        memset(out, 0, n);
        return false;
    }
    return true;
}
