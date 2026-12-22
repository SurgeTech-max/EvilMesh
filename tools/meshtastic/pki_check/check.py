#!/usr/bin/env python3
"""Cross-check NightGlass's X25519, AES-CCM and Meshtastic private-message locking (1.39) against Python's
cryptography package, an independent implementation. Test-only: nothing here goes into the firmware.

usage: check.py <driver> [rounds]"""
import hashlib
import os
import random
import subprocess
import sys

from cryptography.hazmat.primitives.asymmetric.x25519 import X25519PrivateKey, X25519PublicKey
from cryptography.hazmat.primitives.ciphers.aead import AESCCM
from cryptography.hazmat.primitives import serialization
from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey, Ed25519PublicKey

drv = subprocess.Popen([sys.argv[1]], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
rounds = int(sys.argv[2]) if len(sys.argv) > 2 else 300
fails = 0
checks = 0


def ask(line):
    drv.stdin.write(line + "\n")
    drv.stdin.flush()
    return drv.stdout.readline().strip()


def check(name, got, want):
    global fails, checks
    checks += 1
    if got != want:
        fails += 1
        print(f"FAIL {name}\n  got  {got}\n  want {want}")


def ref_x25519(k, u):
    pub = X25519PublicKey.from_public_bytes(u)
    return X25519PrivateKey.from_private_bytes(k).exchange(pub)


def raw_pub(priv):
    return X25519PrivateKey.from_private_bytes(priv).public_key().public_bytes(
        serialization.Encoding.Raw, serialization.PublicFormat.Raw)


# RFC 7748 section 5.2: two single computations and the iterated one (1 and 1000 rounds).
H = bytes.fromhex
for k, u, want in [
    ("a546e36bf0527c9d3b16154b82465edd62144c0ac1fc5a18506a2244ba449ac4",
     "e6db6867583030db3594c1a424b15f7c726624ec26b3353b10a903a6d0ab1c4c",
     "c3da55379de9c6908e94ea4df28d084f32eccf03491c71f754b4075577a28552")]:
    check("rfc7748 5.2 #1", ask(f"X {k} {u}"), want)
    check("rfc7748 5.2 #1 (reference)", ref_x25519(H(k), H(u)).hex(), want)
k2 = "4b66e9d4d1b4673c5ad22691957d6af5c11b6421e0ea01d42ca4169e7918ba0d"
u2 = "e5210f12786811d3f4b7959d0538ae2c31dbe7106fc03c3efc4cd549c715a493"
check("rfc7748 5.2 #2 (against reference)", ask(f"X {k2} {u2}"), ref_x25519(H(k2), H(u2)).hex())
k = u = bytes([9] + [0] * 31)
for i in range(1, 1001):
    nk = H(ask(f"X {k.hex()} {u.hex()}"))
    k, u = nk, k
    if i == 1:
        check("rfc7748 iterated x1", k.hex(), "422c8e7a6227d7bca1350b3e2bb7279f7897b87bb6854b783c60e80311ae3079")
check("rfc7748 iterated x1000", k.hex(), "684cf59ba83309552800ef566f2f4d3c1c3887c49360e3875f2eb94d99532c51")
# RFC 7748 section 6.1: Alice and Bob.
a = "77076d0a7318a57d3c16c17251b26645df4c2f87ebc0992ab177fba51db92c2a"
b = "5dab087e624a8a4b79e17f8b83800ee66f3bb1292618b6fd1c2f8b27ff88e0eb"
check("rfc7748 6.1 alice public", ask(f"B {a}"), "8520f0098930a754748b7ddcb43ef75a0dbf3a0d26381af4eba4a98eaa9b4e6a")
check("rfc7748 6.1 bob public", ask(f"B {b}"), "de9edb7d7b7dc1b4d35b61c2ece435373f8343c85b78674dadfc7e146f882b4f")
check("rfc7748 6.1 shared", ask(f"X {a} de9edb7d7b7dc1b4d35b61c2ece435373f8343c85b78674dadfc7e146f882b4f"),
      ref_x25519(H(a), H("de9edb7d7b7dc1b4d35b61c2ece435373f8343c85b78674dadfc7e146f882b4f")).hex())

# Random scalars and points (any 32 bytes as u, top bit included: both sides must ignore it).
rng = random.Random(1390)
for i in range(rounds):
    k = os.urandom(32)
    u = bytes(rng.getrandbits(8) for _ in range(32))
    if i % 7 == 0:
        u = u[:31] + bytes([u[31] | 0x80])
    try:
        want = ref_x25519(k, u).hex()
    except Exception:      # a low-order point: the reference refuses, ours gives 0 (mtPkiShared refuses it)
        want = "00" * 32
    check(f"x25519 random {i}", ask(f"X {k.hex()} {u.hex()}"), want)
    check(f"x25519 public {i}", ask(f"B {k.hex()}"), raw_pub(k).hex())
# Edge points: 0, 1, p-1, p, p+1 and values just under 2^255 (non-canonical encodings).
p = 2**255 - 19
for v in [0, 1, p - 1, p, p + 1, 2**255 - 1, 2**255 - 20, 325606250916557431795983626356110631294008115727848805560023387167927233504]:
    u = v.to_bytes(32, "little")
    k = os.urandom(32)
    try:
        want = ref_x25519(k, u).hex()
    except Exception:
        want = "00" * 32
    check(f"x25519 edge {v % 1000}", ask(f"X {k.hex()} {u.hex()}"), want)

# RFC 3610 packet vector #1 (AES-128, 13-byte nonce, 8 bytes of associated data, 8-byte tag).
rk = "c0c1c2c3c4c5c6c7c8c9cacbcccdcecf"
rn = "00000003020100a0a1a2a3a4a5"
pkt = bytes(range(31))
want = AESCCM(H(rk), tag_length=8).encrypt(H(rn), pkt[8:], pkt[:8]).hex()
check("rfc3610 #1 reference", want, "588c979a61c663d2f066d0c2c0f989806d5f6b61dac38417e8d12cfdf926e0")
check("rfc3610 #1", ask(f"C {rk} {rn} {pkt[:8].hex()} {pkt[8:].hex()}"), want)

# AES-CCM, random: key 16 or 32 bytes, nonce 7..13, associated data or none, 0..240 bytes; both directions.
for i in range(rounds):
    key = os.urandom(rng.choice([16, 32]))
    nonce = os.urandom(rng.randint(7, 13))
    aad = os.urandom(rng.choice([0, 0, 1, 15, 16, 17, 40]))
    msg = os.urandom(rng.randint(0, 240))
    want = AESCCM(key, tag_length=8).encrypt(nonce, msg, aad or None).hex()
    got = ask(f"C {key.hex()} {nonce.hex()} {aad.hex() or '-'} {msg.hex() or '-'}")
    check(f"ccm seal {i}", got, want)
    check(f"ccm open {i}", ask(f"O {key.hex()} {nonce.hex()} {aad.hex() or '-'} {want}"), msg.hex() or "-")
    bad = bytearray(H(want))
    bad[rng.randrange(len(bad))] ^= 1 << rng.randrange(8)
    check(f"ccm tamper {i}", ask(f"O {key.hex()} {nonce.hex()} {aad.hex() or '-'} {bad.hex()}"), "FAIL")


# Meshtastic private messages, written here from the same description, with the reference primitives.
def mt_seal(priv, pub, frm, pid, extra, data):
    key = hashlib.sha256(ref_x25519(priv, pub)).digest()
    nonce = pid.to_bytes(4, "little") + extra.to_bytes(4, "little") + frm.to_bytes(4, "little") + b"\0"
    return AESCCM(key, tag_length=8).encrypt(nonce, data, None) + extra.to_bytes(4, "little")


def mt_open(priv, pub, frm, pid, wire):
    key = hashlib.sha256(ref_x25519(priv, pub)).digest()
    extra = wire[-4:]
    nonce = pid.to_bytes(4, "little") + extra + frm.to_bytes(4, "little") + b"\0"
    try:
        return AESCCM(key, tag_length=8).decrypt(nonce, wire[:-4], None)
    except Exception:
        return None


for i in range(rounds):
    a, b = os.urandom(32), os.urandom(32)
    A, B = raw_pub(a), raw_pub(b)
    frm, pid, extra = rng.getrandbits(32), rng.getrandbits(32), rng.getrandbits(32)
    data = os.urandom(rng.randint(1, 227))
    want = mt_seal(a, B, frm, pid, extra, data).hex()           # a writes to b
    check(f"pki seal {i}", ask(f"S {a.hex()} {B.hex()} {frm:x} {pid:x} {extra:x} {data.hex()}"), want)
    check(f"pki open {i}", ask(f"P {b.hex()} {A.hex()} {frm:x} {pid:x} {want}"), data.hex())    # b reads it
    ours = H(ask(f"S {b.hex()} {A.hex()} {frm:x} {pid:x} {extra:x} {data.hex()}"))           # b writes to a
    check(f"pki ref opens ours {i}", (mt_open(a, B, frm, pid, ours) or b"").hex(), data.hex())
    c = os.urandom(32)
    check(f"pki wrong key {i}", ask(f"P {c.hex()} {A.hex()} {frm:x} {pid:x} {want}"), "FAIL")
    check(f"pki wrong id {i}", ask(f"P {b.hex()} {A.hex()} {frm:x} {(pid ^ 1):x} {want}"), "FAIL")
    check(f"pki wrong sender {i}", ask(f"P {b.hex()} {A.hex()} {(frm ^ 0x100):x} {pid:x} {want}"), "FAIL")
check("pki low-order public refused", ask(f"S {os.urandom(32).hex()} {'00' * 32} 1 2 3 00"), "BADKEY")

# (1.45) SHA-512, then XEdDSA as Meshtastic 2.8 signs: our signatures checked by the reference's Ed25519 with the public
# key worked out here from the X25519 public key (RFC 7748's map, written again in Python), and the reference's
# signatures checked by ours.
for n in [0, 1, 55, 111, 112, 113, 127, 128, 129, 239, 240, 255, 256, 500]:   # (the driver takes 549 bytes at most)
    m = os.urandom(n)
    check(f"sha512 {n} bytes", ask(f"H {m.hex() or '-'}"), hashlib.sha512(m).hexdigest())
check("sha512 abc", ask(f"H {b'abc'.hex()}"), hashlib.sha512(b"abc").hexdigest())
P = 2**255 - 19
L = 2**252 + 27742317777372353535851937790883648493


def ed_from_x(u_bytes):
    u = int.from_bytes(u_bytes, "little") & ((1 << 255) - 1)
    if (u + 1) % P == 0:
        return None
    return ((u - 1) * pow(u + 1, P - 2, P) % P).to_bytes(32, "little")


def ref_verify(pub, sig, msg):
    try:
        Ed25519PublicKey.from_public_bytes(pub).verify(sig, msg)
        return "OK"
    except Exception:
        return "FAIL"


# RFC 8032 section 7.1, tests 1 and 2 (the reference checks them first)
for sk, pk, msg, sig in [
    ("9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60",
     "d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a", "",
     "e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e065224901555fb8821590a33bacc61e39701cf9b46bd25bf5f0595bbe24655141438e7a100b"),
    ("4ccd089b28ff96da9db6c346ec114e0f5b8a319f35aba624da8cf6ed4fb8a6fb",
     "3d4017c3e843895a92b70aa74d1b7ebc9c982ccf2ec4968cc0cd55f12af4660c", "72",
     "92a009a9f0d4cab8720e820b5f642540a2b27b5416503f8fb3762223ebdb69da085ac1e43e15996e458f3613d0f11d8c387b2eaeb4302aeeb00d291612bb0c00")]:
    check(f"rfc8032 public (reference) {pk[:8]}", Ed25519PrivateKey.from_private_bytes(H(sk)).public_key().public_bytes(
        serialization.Encoding.Raw, serialization.PublicFormat.Raw).hex(), pk)
    check(f"rfc8032 verify (reference) {pk[:8]}", ref_verify(H(pk), H(sig), H(msg)), "OK")
    check(f"rfc8032 verify {pk[:8]}", ask(f"V {sig} {pk} {msg or '-'}"), "OK")
    bad = bytearray(H(sig))
    bad[5] ^= 4
    check(f"rfc8032 tampered {pk[:8]}", ask(f"V {bad.hex()} {pk} {msg or '-'}"), "FAIL")
for i in range(rounds):
    x = os.urandom(32)
    X = raw_pub(x)
    got = ask(f"K {x.hex()}").split()
    A = ed_from_x(X)
    check(f"xeddsa public = the map of the X25519 public {i}", got[1], A.hex())
    check(f"xeddsa scalar below L {i}", int.from_bytes(H(got[0]), "little") < L, True)
    check(f"ed from x25519 {i}", ask(f"M {X.hex()}"), A.hex())
    msg = os.urandom(rng.choice([0, 1, 34, 35, 100, 267]))
    sig = H(ask(f"G {got[0]} {got[1]} {os.urandom(64).hex()} {msg.hex() or '-'}"))
    check(f"xeddsa signature verified by the reference {i}", ref_verify(A, sig, msg), "OK")
    check(f"xeddsa signature verified by ours {i}", ask(f"V {sig.hex()} {A.hex()} {msg.hex() or '-'}"), "OK")
    bm = bytearray(msg + b"\0")
    bm[rng.randrange(len(bm))] ^= 1 << rng.randrange(8)
    check(f"xeddsa other message refused {i}", ask(f"V {sig.hex()} {A.hex()} {bytes(bm).hex()}"), "FAIL")
    bs = bytearray(sig)
    bs[rng.randrange(64)] ^= 1 << rng.randrange(8)
    check(f"xeddsa damaged signature: ours as the reference {i}", ask(f"V {bs.hex()} {A.hex()} {msg.hex() or '-'}"),
          ref_verify(A, bytes(bs), msg))
    # a key made by the reference, a signature by the reference: ours agrees
    e = Ed25519PrivateKey.generate()
    pub = e.public_key().public_bytes(serialization.Encoding.Raw, serialization.PublicFormat.Raw)
    sg = e.sign(msg)
    check(f"reference signature verified by ours {i}", ask(f"V {sg.hex()} {pub.hex()} {msg.hex() or '-'}"), "OK")
    s_big = (int.from_bytes(sg[32:], "little") + L).to_bytes(32, "little")   # s + L: the same point, not canonical
    check(f"s not below L refused {i}", ask(f"V {(sg[:32] + s_big).hex()} {pub.hex()} {msg.hex() or '-'}"), "FAIL")
check("ed from x25519: u = -1 has none", ask(f"M {(P - 1).to_bytes(32, 'little').hex()}"), "NONE")
check("xeddsa: an all-zero key refused", ask(f"K {'00' * 32}"), "ZERO")

drv.stdin.close()
drv.wait()
print(f"pki_check: {checks} checks, {fails} failed")
sys.exit(1 if fails else 0)
