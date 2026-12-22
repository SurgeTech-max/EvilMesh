#pragma once
// X25519 (1.39): the Curve25519 key agreement of RFC 7748, as Meshtastic's private messages use it. Written for
// NightGlass from the RFC's description (the Montgomery ladder of section 5); no other code is used.
//
// Field elements are 16 signed 16-bit limbs held in 64-bit integers, so products never overflow and no limb needs a
// carry between additions. The ladder's swaps are masked, not branched, so the time does not depend on the secret.
// Not reentrant: its working values are static (kept off the Cardputer's small stack); call it from one task.
// Speed: about 0.5 ms on a PC, 98 ms measured on the Cardputer (1.39.1, the public key at switch-on): done once per
// contact and the result kept.
#include <stdint.h>

// out = X25519(scalar, point): 32-byte little-endian strings. The scalar is clamped as the RFC says.
void x25519(uint8_t out[32], const uint8_t scalar[32], const uint8_t point[32]);
// out = X25519(scalar, 9): the public key that goes with a private key.
void x25519Base(uint8_t out[32], const uint8_t scalar[32]);
// The private key as stored: 32 random bytes, clamped (as Meshtastic stores its own).
void x25519Clamp(uint8_t k[32]);
// True if all 32 bytes are 0 (a shared secret from a bad, low-order public key).
bool x25519IsZero(const uint8_t k[32]);
