// (1.45) SHA-512 (FIPS 180-4), Ed25519 verification (RFC 8032) and XEdDSA signing (the XEdDSA specification), as
// Meshtastic 2.8 signs packets with the same Curve25519 key it uses for private messages. Written here from those
// documents; nothing copied. The large working values (about 5 KB) are kept off the stack, in one block from the heap
// taken when first needed and given back by ed25519Release(): called from one task only, as x25519() is.
#pragma once
#include <stddef.h>
#include <stdint.h>

// The working block: true when there is one (taken now if needed). Every routine below that needs it fails without it.
bool ed25519Ready();
void ed25519Release();
size_t ed25519WorkBytes();                                 // the working block's size

struct Sha512 {
    uint64_t h[8];
    uint8_t buf[128];
    size_t n;                 // bytes waiting in buf
    uint64_t total;           // bytes hashed so far
};
void sha512Init(Sha512* s);
void sha512Update(Sha512* s, const void* data, size_t len);
void sha512Final(Sha512* s, uint8_t out[64]);
void sha512(const void* data, size_t len, uint8_t out[64]);

// The XEdDSA key pair for an X25519 private key: the Ed25519 public key with its sign bit 0 (the one a peer computes
// from the X25519 public key) and the secret scalar a (mod L) that goes with it. False for an all-zero key.
bool xeddsaKeyPair(const uint8_t x25519Private[32], uint8_t a[32], uint8_t edPublic[32]);

// The Ed25519 public key (sign bit 0) for an X25519 public key, by the birational map of RFC 7748 section 4.1. False
// when there is none (u = -1).
bool edFromX25519(const uint8_t u[32], uint8_t edPublic[32]);

// An XEdDSA signature (R, then s) of msg by the key pair from xeddsaKeyPair; z: 64 random bytes (the nonce also
// depends on the secret and the message, so a weak z does not repeat a nonce for two messages).
bool xeddsaSign(uint8_t sig[64], const uint8_t a[32], const uint8_t edPublic[32], const uint8_t* msg, size_t len,
                const uint8_t z[64]);

// Ed25519 verification, as Meshtastic does it: s below L, both points decode, and s*B == R + k*A (k = SHA-512 of R, A
// and the message, mod L). False also without a working block: call ed25519Ready() first to tell the two apart.
bool ed25519Verify(const uint8_t sig[64], const uint8_t edPublic[32], const uint8_t* msg, size_t len);
