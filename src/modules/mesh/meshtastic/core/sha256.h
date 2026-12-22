#pragma once
// SHA-256, HMAC-SHA256 and PBKDF2-HMAC-SHA256 (FIPS 180-4, RFC 2104, RFC 8018).
// Used to turn the party word of the Messages app into a key. Checked against Python's hashlib.
#include <stddef.h>
#include <stdint.h>

struct Sha256 {
    uint32_t h[8];
    uint8_t buf[64];
    uint64_t len;      // bytes taken so far
};
void sha256Init(Sha256* s);
void sha256Update(Sha256* s, const uint8_t* d, size_t n);
void sha256Final(Sha256* s, uint8_t out[32]);
void sha256(const uint8_t* d, size_t n, uint8_t out[32]);

void hmacSha256(const uint8_t* key, size_t kn, const uint8_t* d, size_t n, uint8_t out[32]);
void pbkdf2Sha256(const uint8_t* pw, size_t pn, const uint8_t* salt, size_t sn, uint32_t rounds,
                  uint8_t* out, size_t on);
