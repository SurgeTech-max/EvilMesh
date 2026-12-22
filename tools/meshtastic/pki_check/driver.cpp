// Test-only driver (1.39): reads commands on stdin, answers in hex, so check.py can compare NightGlass's X25519,
// AES-CCM and Meshtastic private-message locking with an independent implementation (Python's cryptography).
#include <stdio.h>
#include <string.h>
#include <string>
#include <vector>

#include "aesccm.h"
#include "ed25519.h"
#include "mtpki.h"
#include "x25519.h"

static std::vector<uint8_t> unhex(const char* s) {
    std::vector<uint8_t> v;
    for (; s[0] && s[1] && s[0] != ' ' && s[0] != '\n'; s += 2) {
        unsigned b;
        sscanf(s, "%2x", &b);
        v.push_back((uint8_t)b);
    }
    return v;
}
static void hex(const uint8_t* p, size_t n) { for (size_t i = 0; i < n; i++) printf("%02x", p[i]); }

int main() {
    char line[4096], a[1100], b[1100], c[1100], d[1100];
    while (fgets(line, sizeof(line), stdin)) {
        char cmd[16];
        if (sscanf(line, "%15s", cmd) != 1) continue;
        if (!strcmp(cmd, "X") && sscanf(line, "%*s %1099s %1099s", a, b) == 2) {          // X scalar point
            auto k = unhex(a), u = unhex(b);
            uint8_t o[32];
            x25519(o, k.data(), u.data());
            hex(o, 32);
        } else if (!strcmp(cmd, "B") && sscanf(line, "%*s %1099s", a) == 1) {             // B scalar
            auto k = unhex(a);
            uint8_t o[32];
            x25519Base(o, k.data());
            hex(o, 32);
        } else if (!strcmp(cmd, "C") && sscanf(line, "%*s %1099s %1099s %1099s %1099s", a, b, c, d) == 4) {  // C key nonce aad msg (tag 8)
            auto k = unhex(a), nn = unhex(b), ad = unhex(c[0] == '-' ? "" : c), m = unhex(d[0] == '-' ? "" : d);
            std::vector<uint8_t> o(m.size() + 1), t(16);
            if (!aesCcmSeal(k.data(), k.size(), nn.data(), (int)nn.size(), ad.data(), ad.size(), m.data(), m.size(), o.data(), t.data(), 8))
                printf("ERR");
            else { hex(o.data(), m.size()); hex(t.data(), 8); }
        } else if (!strcmp(cmd, "O") && sscanf(line, "%*s %1099s %1099s %1099s %1099s", a, b, c, d) == 4) {  // O key nonce aad ct||tag8
            auto k = unhex(a), nn = unhex(b), ad = unhex(c[0] == '-' ? "" : c), ct = unhex(d);
            std::vector<uint8_t> o(ct.size() + 1);
            const size_t n = ct.size() - 8;
            if (!aesCcmOpen(k.data(), k.size(), nn.data(), (int)nn.size(), ad.data(), ad.size(), ct.data(), n, o.data(), ct.data() + n, 8))
                printf("FAIL");
            else if (n) hex(o.data(), n); else printf("-");
        } else if (!strcmp(cmd, "H") && sscanf(line, "%*s %1099s", a) == 1) {             // (1.45) H data -> SHA-512
            auto m = unhex(a[0] == '-' ? "" : a);
            uint8_t o[64];
            sha512(m.data(), m.size(), o);
            hex(o, 64);
        } else if (!strcmp(cmd, "K") && sscanf(line, "%*s %1099s", a) == 1) {             // K x25519 private -> a, A
            auto k = unhex(a);
            uint8_t sc[32], pub[32];
            if (!xeddsaKeyPair(k.data(), sc, pub)) printf("ZERO");
            else { hex(sc, 32); printf(" "); hex(pub, 32); }
        } else if (!strcmp(cmd, "M") && sscanf(line, "%*s %1099s", a) == 1) {             // M x25519 public -> Ed25519 public
            auto u = unhex(a);
            uint8_t o[32];
            if (!edFromX25519(u.data(), o)) printf("NONE");
            else hex(o, 32);
        } else if (!strcmp(cmd, "G") && sscanf(line, "%*s %1099s %1099s %1099s %1099s", a, b, c, d) == 4) {  // G a A z msg
            auto sc = unhex(a), pub = unhex(b), z = unhex(c), m = unhex(d[0] == '-' ? "" : d);
            uint8_t o[64];
            xeddsaSign(o, sc.data(), pub.data(), m.data(), m.size(), z.data());
            hex(o, 64);
        } else if (!strcmp(cmd, "V") && sscanf(line, "%*s %1099s %1099s %1099s", a, b, c) == 3) {   // V sig A msg
            auto sg = unhex(a), pub = unhex(b), m = unhex(c[0] == '-' ? "" : c);
            printf(ed25519Verify(sg.data(), pub.data(), m.data(), m.size()) ? "OK" : "FAIL");
        } else if (!strcmp(cmd, "S") ) {                    // S priv pub from id extra data  -> sealed
            char e[1100]; unsigned from, id, extra;
            if (sscanf(line, "%*s %1099s %1099s %x %x %x %1099s", a, b, &from, &id, &extra, e) != 6) continue;
            auto pv = unhex(a), pb = unhex(b), m = unhex(e);
            uint8_t key[32];
            std::vector<uint8_t> o(m.size() + 16);
            if (!mtPkiShared(pv.data(), pb.data(), key)) printf("BADKEY");
            else { int n = mtPkiSeal(key, from, id, extra, m.data(), (int)m.size(), o.data()); hex(o.data(), (size_t)n); }
        } else if (!strcmp(cmd, "P")) {                     // P priv pub from id sealed -> data
            char e[1100]; unsigned from, id;
            if (sscanf(line, "%*s %1099s %1099s %x %x %1099s", a, b, &from, &id, e) != 5) continue;
            auto pv = unhex(a), pb = unhex(b), m = unhex(e);
            uint8_t key[32];
            std::vector<uint8_t> o(m.size() + 1);
            if (!mtPkiShared(pv.data(), pb.data(), key)) printf("BADKEY");
            else { int n = mtPkiOpen(key, from, id, m.data(), (int)m.size(), o.data()); if (n < 0) printf("FAIL"); else hex(o.data(), (size_t)n); }
        }
        printf("\n");
        fflush(stdout);
    }
}
