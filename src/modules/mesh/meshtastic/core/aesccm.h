#pragma once
// AES-CCM (1.39): counter mode with a CBC-MAC tag, RFC 3610, as Meshtastic's private messages use it (a 256-bit key,
// a 13-byte nonce, an 8-byte tag, no associated data). Written for NightGlass from the RFC; the block cipher is
// lib/cpcore/aes.h. The tag length and nonce length are general so the RFC's own test packets can be checked.
#include <stddef.h>
#include <stdint.h>

// Encrypt `n` bytes of `in` into `out` (may be the same buffer) and write the `tagLen`-byte tag (4..16, even).
// nonceLen 7..13. false for a bad key, tag or nonce length, or more data than the length field holds.
bool aesCcmSeal(const uint8_t* key, size_t keyLen, const uint8_t* nonce, int nonceLen, const uint8_t* aad, size_t aadLen,
                const uint8_t* in, size_t n, uint8_t* out, uint8_t* tag, int tagLen);
// Decrypt and check: false (and `out` zeroed) if the tag does not match.
bool aesCcmOpen(const uint8_t* key, size_t keyLen, const uint8_t* nonce, int nonceLen, const uint8_t* aad, size_t aadLen,
                const uint8_t* in, size_t n, uint8_t* out, const uint8_t* tag, int tagLen);
