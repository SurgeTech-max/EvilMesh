#!/usr/bin/env python3
"""Cross-check the ported Meshtastic core against independent Python code.

The part of NightSignal's tools/crosscheck.py that concerns code ported here: Meshtastic's packet format and the
encryption, written and read by the C++ code (src/modules/mesh/meshtastic/core) and by a writer and reader made here
from the format with Python's cryptography package. Left out: pressure height, distances, GPS sentences, sun times,
the LoRa party and the Mesh log reader, whose code is not in this firmware.

    python3 tools/meshtastic/crosscheck.py          (needs: pip install cryptography)

Exit status 0 = everything matched.
"""
import os
import random
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
# CPCORE_DIR lets you point the check at a modified copy of the library (to prove it can fail).
CORE = os.environ.get("CPCORE_DIR") or os.path.join(HERE, "..", "..", "src", "modules", "mesh", "meshtastic", "core")


def build():
    out = os.path.join(tempfile.mkdtemp(prefix="crosscheck_"), "host")
    srcs = [os.path.join(CORE, f) for f in sorted(os.listdir(CORE)) if f.endswith(".cpp")]
    cmd = ["g++", "-std=gnu++17", "-O1", "-Wall", "-Wextra", "-I", CORE, "-o", out,
           os.path.join(HERE, "crosscheck_host.cpp")] + srcs
    subprocess.run(cmd, check=True)
    return out


class Host:
    def __init__(self, exe):
        self.p = subprocess.Popen([exe], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, bufsize=1)

    def ask(self, line):
        self.p.stdin.write(line + "\n")
        self.p.stdin.flush()
        return self.p.stdout.readline().rstrip("\n")

    def close(self):
        self.p.stdin.close()
        self.p.wait()


class Tally:
    def __init__(self):
        self.groups = {}
        self.failures = []

    def check(self, group, ok, detail):
        n, bad = self.groups.get(group, (0, 0))
        self.groups[group] = (n + 1, bad + (0 if ok else 1))
        if not ok and len(self.failures) < 40:
            self.failures.append("%s: %s" % (group, detail))

    def close(self, group, got, want, tol_abs, tol_rel, detail):
        ok = abs(got - want) <= max(tol_abs, tol_rel * abs(want))
        self.check(group, ok, "%s -> C++ %r, Python %r" % (detail, got, want))


NO_LAT = 0x7FFFFFFF


# ---- Mesh: Meshtastic's packet format with our message inside (core/meshlink). An independent implementation:
# AES-CTR from the `cryptography` package, HMAC and PBKDF2 from hashlib, the protobuf written out by hand.
MESH_SALT = b"cardputer-tools/mesh/v1"


def mesh_keys(word):
    import hashlib
    import hmac
    base = hashlib.pbkdf2_hmac("sha256", word.encode(), MESH_SALT, 4096, 32)
    aes = hmac.new(base, b"aes", hashlib.sha256).digest()
    mac = hmac.new(base, b"mac", hashlib.sha256).digest()
    h = 0
    for b in b"CPTools" + aes:
        h ^= b
    return aes, mac, h


def mesh_ctr(aes, frm, pid, data):
    import struct
    from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes
    nonce = struct.pack("<IIII", pid, 0, frm, 0)
    enc = Cipher(algorithms.AES(aes), modes.CTR(nonce)).encryptor()
    return enc.update(data) + enc.finalize()


def pb_varint(v):
    out = b""
    while True:
        b = v & 0x7F
        v >>= 7
        if v:
            out += bytes([b | 0x80])
        else:
            return out + bytes([b])


def mesh_build(word, f, extra=b"", flags_or=0, relay=None):
    import hashlib
    import hmac
    import struct
    aes, mac, h = mesh_keys(word)
    name = f["name"].encode()
    pl = b"CT" + bytes([f["type"], len(name)]) + name
    if f["type"] == 1:
        pl += struct.pack("<H", f["msg_id"]) + f["text"]
    elif f["type"] == 3:            # a note (1.26): number, flags, then the time and the place as the flags say
        pl += struct.pack("<HB", f["msg_id"], f["flags"])
        if f["flags"] & 1:
            pl += struct.pack("<I", f["sec"])
        if f["flags"] & 2:
            pl += struct.pack("<ii", f["lat"], f["lon"])
        if f["flags"] & 16 and f.get("seen"):        # (1.33) confirmations riding along: whose, how many, which
            pl += struct.pack("<IB", f["ack_from"], len(f["seen"])) + b"".join(struct.pack("<H", s) for s in f["seen"])
        pl += f["text"]
    else:
        pl += struct.pack("<IH", f["ack_from"], f["msg_id"])
    pl += hmac.new(mac, struct.pack("<II", f["from"], f["id"]) + pl, hashlib.sha256).digest()[:8]
    data = b"\x08" + pb_varint(256) + b"\x12" + pb_varint(len(pl)) + pl + extra
    head = struct.pack("<IIIBBBB", 0xFFFFFFFF, f["from"], f["id"], (f["hop_limit"] & 7) | (f["hop_start"] << 5) | flags_or, h, 0,
                       f["from"] & 0xFF if relay is None else relay)
    return head + mesh_ctr(aes, f["from"], f["id"], data)


def mesh_read(word, frame):
    import hashlib
    import hmac
    import struct
    aes, mac, h = mesh_keys(word)
    to, frm, pid, flags, ch, _next, _relay = struct.unpack("<IIIBBBB", frame[:16])
    assert to == 0xFFFFFFFF and ch == h
    data = mesh_ctr(aes, frm, pid, frame[16:])
    assert data[:4] == b"\x08\x80\x02\x12"
    n = data[4]
    at = 5
    if n & 0x80:
        n = (n & 0x7F) | (data[5] << 7)
        at = 6
    pl = data[at:at + n]
    assert at + n == len(data)
    body, tag = pl[:-8], pl[-8:]
    assert hmac.new(mac, struct.pack("<II", frm, pid) + body, hashlib.sha256).digest()[:8] == tag
    assert body[:2] == b"CT"
    f = {"from": frm, "id": pid, "hop_limit": flags & 7, "hop_start": flags >> 5, "type": body[2], "msg_id": 0, "ack_from": 0, "text": b"",
         "flags": 0, "sec": 0, "lat": 0, "lon": 0}
    nl = body[3]
    f["name"] = body[4:4 + nl].decode()
    rest = body[4 + nl:]
    if f["type"] == 1:
        f["msg_id"] = struct.unpack("<H", rest[:2])[0]
        f["text"] = rest[2:]
    elif f["type"] == 3:
        f["msg_id"], f["flags"] = struct.unpack("<HB", rest[:3])
        at = 3
        if f["flags"] & 1:
            f["sec"] = struct.unpack("<I", rest[at:at + 4])[0]
            at += 4
        if f["flags"] & 2:
            f["lat"], f["lon"] = struct.unpack("<ii", rest[at:at + 8])
            at += 8
        if f["flags"] & 16:
            f["ack_from"], k = struct.unpack("<IB", rest[at:at + 5])
            at += 5
            f["seen"] = list(struct.unpack("<%dH" % k, rest[at:at + 2 * k]))
            at += 2 * k
        f["text"] = rest[at:]
    else:
        f["ack_from"], f["msg_id"] = struct.unpack("<IH", rest)
    return f


def mesh_fields(f):
    return "%d|%d|%d|%d|%d|%s|%d|%d|%s|%d|%d|%d|%d|%s" % (f["from"], f["id"], f["hop_limit"], f["hop_start"], f["type"], f["name"], f["msg_id"],
                                                          f["ack_from"], f["text"].hex(), f.get("flags", 0), f.get("sec", 0), f.get("lat", 0),
                                                          f.get("lon", 0), ",".join(str(s) for s in f.get("seen", [])))


def mesh_checks(h, t, rnd):
    alnum = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789"
    words = ["ridgeline", "abcd", "blue-heron-2026!"] + ["".join(chr(rnd.randrange(33, 127)) for _ in range(rnd.randrange(4, 17))) for _ in range(40)]
    words = [w for w in words if "%" not in w]
    for wd in words:
        aes, mac, hh = mesh_keys(wd)
        t.check("mesh_keys", h.ask("mkeys " + wd) == "%s|%s|%d" % (aes.hex(), mac.hex(), hh), "word %r" % wd)
    for i in range(500):
        wd = rnd.choice(words)
        f = dict(type=rnd.choice([1, 2, 3, 3]), name="".join(rnd.choice(alnum) for _ in range(rnd.randrange(1, 11))), msg_id=rnd.getrandbits(16),
                 ack_from=0, text=b"", hop_limit=rnd.randrange(8), hop_start=rnd.randrange(8), flags=0, sec=0, lat=0, lon=0)
        f["from"] = rnd.randrange(1, 0xFFFFFFFF)
        f["id"] = rnd.randrange(1, 1 << 32)
        if f["type"] in (1, 3):
            f["text"] = bytes(rnd.randrange(32, 127) for _ in range(rnd.choice([1, 2, 99, 100, 199, 200, rnd.randrange(1, 201)])))
        else:
            f["ack_from"] = rnd.getrandbits(32)
        if f["type"] == 3:
            # 8: a position update (1.27), only with a place; 16: confirmations ride along (1.33); 32: the one-text SOS (1.33)
            f["flags"] = rnd.choice([0, 1, 2, 3, 3, 3, 7, 10, 11, 16, 19, 27, 32, 35, 51])
            if f["flags"] & 16:
                f["ack_from"] = rnd.randrange(1, 1 << 32)
                f["seen"] = [rnd.getrandbits(16) for _ in range(rnd.randrange(1, 5))]
            if f["flags"] & 1:
                f["sec"] = rnd.getrandbits(32)
            if f["flags"] & 2:
                f["lat"] = rnd.randrange(-900000000, 900000001)
                f["lon"] = rnd.randrange(-1800000000, 1800000001)
            # what fits a frame: 227 bytes of payload (1.33: frames of at most 249 bytes, as Meshtastic relays take longer ones for
            # noise) less the name, the stamp, the confirmations riding along and the checksum
            seen_len = 5 + 2 * len(f.get("seen", [])) if f["flags"] & 16 else 0
            room = min(200, 227 - (4 + len(f["name"]) + 3 + (4 if f["flags"] & 1 else 0) + (8 if f["flags"] & 2 else 0) + seen_len + 8))
            if len(f["text"]) > room:
                t.check("mesh_note_too_long", h.ask("menc %s %d %d %d %d 3 %s %d %d %s %d %d %d %d %s" % (
                    wd, f["from"], f["id"], f["hop_limit"], f["hop_start"], f["name"], f["msg_id"], f["ack_from"], f["text"].hex(), f["flags"],
                    f["sec"], f["lat"], f["lon"], ",".join(str(s) for s in f.get("seen", [])) or "-")) == "-",
                    "a note of %d characters with room for %d was encoded" % (len(f["text"]), room))
                f["text"] = f["text"][:room]
        want = mesh_fields(f)
        frame = h.ask("menc %s %d %d %d %d %d %s %d %d %s %d %d %d %d %s" % (wd, f["from"], f["id"], f["hop_limit"], f["hop_start"], f["type"],
                                                                            f["name"], f["msg_id"], f["ack_from"], f["text"].hex() or "-", f["flags"],
                                                                            f["sec"], f["lat"], f["lon"],
                                                                            ",".join(str(s) for s in f.get("seen", [])) or "-"))
        try:
            got = mesh_fields(mesh_read(wd, bytes.fromhex(frame)))
        except Exception as e:      # noqa: a frame the reference cannot open is a failure, whatever the reason
            got = "unreadable: %r" % e
        t.check("mesh_cpp_to_py", got == want, "wanted %s, Python read %s" % (want, got))
        # Built by Python, with the relay byte a node rewrites when it passes the packet on.
        frame = mesh_build(wd, f, relay=rnd.randrange(256))
        got = h.ask("mdec %s %s" % (wd, frame.hex()))
        t.check("mesh_py_to_cpp", got == "1|" + want, "wanted %s, firmware read %s" % (want, got))
        # Anything more inside the encrypted part would lie outside the checksum: such a packet is refused whole.
        extra = rnd.choice([b"\x48\x01", b"\x35" + bytes(4), b"\x18\x00\x48\x03"])
        longer = mesh_build(wd, f, extra)
        if len(longer) <= 255:
            t.check("mesh_refuse", h.ask("mdec %s %s" % (wd, longer.hex())) == "0", "a packet with fields outside the checksum was accepted")
        if i < 200:
            bad = bytearray(frame)
            at = rnd.choice([k for k in range(len(bad)) if k not in (12, 14, 15)])     # (12, 14, 15: what a relay may rewrite)
            bad[at] ^= 1 << rnd.randrange(8)
            t.check("mesh_refuse", h.ask("mdec %s %s" % (wd, bytes(bad).hex())) == "0", "damaged frame accepted (byte %d)" % at)
            other = rnd.choice([w for w in words if w != wd])
            t.check("mesh_refuse", h.ask("mdec %s %s" % (other, frame.hex())) == "0", "frame accepted under another channel word")
            t.check("mesh_refuse", h.ask("mdec %s %s" % (wd, mesh_build(wd, f, flags_or=0x10).hex())) == "0", "a packet that came through MQTT was accepted")
            if f["type"] == 3:      # stamp flags nobody knows, an update without a place, or ride-along flag without its ids: refused
                odd = dict(f, flags=rnd.choice([8, 9, 12, 64, 128, 64 | (f["flags"] & 3)] + ([] if f.get("seen") else [16, 16 | (f["flags"] & 3)])))
                t.check("mesh_refuse", h.ask("mdec %s %s" % (wd, mesh_build(wd, odd).hex())) == "0", "stamp flags %d accepted" % odd["flags"])
                t.check("mesh_refuse", h.ask("menc %s %d %d %d %d 3 %s %d 0 %s %d %d %d %d" % (
                    wd, odd["from"], odd["id"], odd["hop_limit"], odd["hop_start"], odd["name"], odd["msg_id"], odd["text"].hex(), odd["flags"],
                    odd["sec"], odd["lat"], odd["lon"])) == "-", "a note with stamp flags %d was encoded" % odd["flags"])


def main():
    h = Host(build())
    t = Tally()
    mesh_checks(h, t, random.Random(20261216))
    h.close()

    total = bad = 0
    print("%-16s %8s %8s" % ("check", "cases", "failed"))
    for name in sorted(t.groups):
        cnt, b = t.groups[name]
        total += cnt
        bad += b
        print("%-16s %8d %8d" % (name, cnt, b))
    print("%-16s %8d %8d" % ("TOTAL", total, bad))
    for f in t.failures:
        print("FAIL", f)
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
