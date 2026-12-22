// Host driver for tools/crosscheck.py: reads one command per line on stdin,
// runs the C++ implementation from the ported core, prints one result line.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <vector>

#include "meshlink.h"
static std::vector<uint8_t> unhex(const char* h) {
    std::vector<uint8_t> o;
    if (h[0] == '-') return o;
    for (size_t i = 0; h[i] && h[i + 1]; i += 2) { unsigned v = 0; sscanf(h + i, "%2x", &v); o.push_back((uint8_t)v); }
    return o;
}
static void printHex(const uint8_t* b, size_t n) { for (size_t i = 0; i < n; i++) printf("%02x", b[i]); }

int main() {
    static char line[70000];
    while (fgets(line, sizeof(line), stdin)) {
        size_t L = strlen(line);
        while (L && (line[L - 1] == '\n' || line[L - 1] == '\r')) line[--L] = 0;
        char* sp = strchr(line, ' ');
        std::string cmd = sp ? std::string(line, (size_t)(sp - line)) : std::string(line);
        const char* arg = sp ? sp + 1 : "";
        if (cmd == "mkeys") {   // word -> aes key | checksum key | channel hash
            MlKeys k;
            mlDeriveKeys(arg, &k);
            printHex(k.aes, 32); printf("|"); printHex(k.mac, 32); printf("|%u\n", (unsigned)k.hash);
        }
        else if (cmd == "menc") {    // word from id hopLimit hopStart type name msgId ackFrom texthex flags sec lat lon [seen ids a,b,c]
            char word[40], name[40], texth[500], seenl[80] = "-";
            unsigned from, id, hl, hs, type, msgId, ackFrom, flags = 0, sec = 0;
            long lat = 0, lon = 0;
            sscanf(arg, "%39s %u %u %u %u %u %39s %u %u %499s %u %u %ld %ld %79s", word, &from, &id, &hl, &hs, &type, name, &msgId, &ackFrom, texth, &flags,
                   &sec, &lat, &lon, seenl);
            MlKeys k;
            mlDeriveKeys(word, &k);
            MlPacket p;
            memset(&p, 0, sizeof(p));
            p.from = from; p.id = id; p.hopLimit = (uint8_t)hl; p.hopStart = (uint8_t)hs; p.type = (uint8_t)type;
            snprintf(p.name, sizeof(p.name), "%s", name);
            p.msgId = (uint16_t)msgId; p.ackFrom = ackFrom;
            p.stamp.flags = (uint8_t)flags; p.stamp.sec = sec; p.stamp.latE7 = (int32_t)lat; p.stamp.lonE7 = (int32_t)lon;
            if (strcmp(seenl, "-")) {                  // (1.33) the message ids a note confirms along the way (ML_F_SEEN)
                for (char* t = strtok(seenl, ","); t && p.nMore < 8; t = strtok(nullptr, ",")) p.more[p.nMore++] = (uint16_t)atoi(t);
            }
            std::vector<uint8_t> tb = unhex(texth);
            if (tb.size() <= (size_t)ML_TEXT_MAX) memcpy(p.text, tb.data(), tb.size());
            uint8_t f[ML_FRAME_MAX];
            const int n = mlEncode(&k, &p, f, sizeof(f));
            if (n <= 0) printf("-\n"); else { printHex(f, (size_t)n); printf("\n"); }
        }
        else if (cmd == "mdec") {    // word framehex
            char word[40];
            static char frameh[700];
            sscanf(arg, "%39s %699s", word, frameh);
            MlKeys k;
            mlDeriveKeys(word, &k);
            std::vector<uint8_t> fb = unhex(frameh);
            MlPacket q;
            if (!mlDecode(&k, fb.data(), (int)fb.size(), &q)) printf("0\n");
            else {
                printf("1|%u|%u|%u|%u|%u|%s|%u|%u|", (unsigned)q.from, (unsigned)q.id, (unsigned)q.hopLimit, (unsigned)q.hopStart, (unsigned)q.type,
                       q.name, (unsigned)q.msgId, (unsigned)q.ackFrom);
                printHex((const uint8_t*)q.text, strlen(q.text));
                printf("|%u|%lu|%ld|%ld|", (unsigned)q.stamp.flags, (unsigned long)q.stamp.sec, (long)q.stamp.latE7, (long)q.stamp.lonE7);
                for (int i = 0; q.type == ML_NOTE && i < q.nMore; i++) printf("%s%u", i ? "," : "", (unsigned)q.more[i]);
                printf("\n");
            }
        }
        else printf("?\n");
        fflush(stdout);
    }
    return 0;
}
