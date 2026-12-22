#pragma once
// AES-128 / AES-256 block encryption and counter mode, as Meshtastic's channel encryption uses them.
// Only encryption is needed: counter mode runs the cipher forwards in both directions.
// Plain table lookups, not constant-time: it encrypts short radio packets, not secrets under timing attack.
#include <stddef.h>
#include <stdint.h>

struct Aes {
    uint8_t rk[240];     // round keys: 11 x 16 bytes (128-bit key) or 15 x 16 (256-bit key)
    int rounds;
};

// keyLen 16 or 32. false for anything else.
bool aesInit(Aes* a, const uint8_t* key, size_t keyLen);
void aesEncryptBlock(const Aes* a, const uint8_t in[16], uint8_t out[16]);

// XORs data with the key stream that starts at counter block `iv`. The last four bytes of the block count up,
// big-endian (the counter size Meshtastic sets). Applying it twice gives the data back. false for a bad key length.
bool aesCtr(const uint8_t* key, size_t keyLen, const uint8_t iv[16], uint8_t* data, size_t n);
