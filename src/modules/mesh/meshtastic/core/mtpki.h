#pragma once
// Meshtastic private messages (1.39): how a direct message is locked so only its addressee can read it, written for
// NightGlass from the protocol's published description (no Meshtastic code is used). Pure logic.
//
// Each node has a Curve25519 key pair; the public key travels in its NodeInfo (User.public_key). Two nodes share
// key = SHA-256(X25519(own private, other's public)). A private message's Data is encrypted with AES-256-CCM under
// that key: nonce = packet id (4 bytes), a random extra nonce (4), the sender's node number (4), 0 (1), all little
// endian; an 8-byte tag. On the air: the encrypted Data, the tag, then the extra nonce (4 bytes), so 12 bytes more
// than a channel packet, and the header's channel hash is 0.
#include <stdint.h>

static const int MT_PKI_OVERHEAD = 12;               // tag (8) + extra nonce (4)

// The key two nodes share. false if the other's public key is a bad (low-order) point.
bool mtPkiShared(const uint8_t ownPrivate[32], const uint8_t otherPublic[32], uint8_t key[32]);
// Lock `n` bytes of encoded Data: writes n + MT_PKI_OVERHEAD bytes to `out` (not the same buffer as `in`).
int mtPkiSeal(const uint8_t key[32], uint32_t from, uint32_t id, uint32_t extraNonce, const uint8_t* in, int n, uint8_t* out);
// Unlock: the Data's length, or -1 if too short or the tag does not match (someone else's key, or damaged).
int mtPkiOpen(const uint8_t key[32], uint32_t from, uint32_t id, const uint8_t* in, int n, uint8_t* out);

// (1.40) A private key as text: 64 hex digits, or base64 (as the Meshtastic app shows keys: 44 characters with its
// "=", or 43 without). Spaces are ignored. False for anything else, and for a key of all zero bytes.
bool mtKeyFromText(const char* s, uint8_t out[32]);
void mtKeyToBase64(const uint8_t k[32], char out[45]);   // 44 characters and a 0
