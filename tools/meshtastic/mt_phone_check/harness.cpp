// (1.34, tools/mt_phone_check) Feeds ToRadio / air frames (hex lines "T <hex>", "A <hex>", "S <text>", "N <ms>") into mtphone/mtmesh and prints
// every FromRadio as "F <hex>" and every air frame sent as "O <hex>".
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "mtphone.h"
#include "mtstore.h"
static int unhex(const char* s, uint8_t* o) { int n = 0; while (s[0] && s[1] && s[0] != '\n') { unsigned v; sscanf(s, "%2x", &v); o[n++] = (uint8_t)v; s += 2; } return n; }
static void hex(const char* tag, const uint8_t* b, int n) { printf("%s ", tag); for (int i = 0; i < n; i++) printf("%02x", b[i]); printf("\n"); }
static MtMesh m; static MtPhone p;
int main() {
    uint32_t now = 1000;
    mtmInit(&m, 0xa1b2c3d4, "NightGlass RedFish", "RF", now, 777);
    mtpInit(&p, 3, 22);
    char line[2048]; uint8_t buf[600];
    while (fgets(line, sizeof line, stdin)) {
        if (line[0] == 'T') {
            int n = unhex(line + 2, buf); int r = mtpToRadio(&p, &m, buf, n, now, 1797570000); printf("R %d\n", r);
            if (r == MTPI_KEY && p.keyDue) { mtmSetKeys(&m, p.newKey, 4343); p.keyDue = false; }   // (1.40) as src/mtapp.cpp does
            if (p.radioDue) { m.preset = p.newPreset; m.channelNum = p.newChannelNum; p.radioDue = false; }   // (1.42) as applyRadioPlan
        }
        else if (line[0] == 'A') { int n = unhex(line + 2, buf); int r = mtmOnFrame(&m, buf, n, -90, 6.5f, now, 1797570000); printf("X %d\n", r); }
        else if (line[0] == 'S') { line[strcspn(line, "\n")] = 0; mtmSendText(&m, line + 2, MT_BROADCAST, now, 1797570000); }
        else if (line[0] == 'N') { now += (uint32_t)atoi(line + 2); }
        else if (line[0] == 'D') { int n; while ((n = mtpFromRadio(&p, &m, buf, sizeof buf, now)) > 0) hex("F", buf, n); }
        else if (line[0] == 'O') { int n; while ((n = mtmNextTx(&m, now, 1797570000, buf, sizeof buf)) > 0) { hex("O", buf, n); now += 3000; } }
        else if (line[0] == 'M') printf("M\n");
        else if (line[0] == 'P') mtmShareFix(&m, line[2] == '1', now);
        else if (line[0] == 'C') { line[strcspn(line, "\n")] = 0; printf("C %d\n", mtmSetChannel2(&m, line + 2) ? 1 : 0); }   // (1.37)
        else if (line[0] == 'K') { uint8_t k[32]; unhex(line + 2, k); mtmSetKeys(&m, k, 4242); printf("K 1\n"); }   // (1.39)
        // (1.41) G: a GPS fix; Y 0|1: device metrics / local stats to the app; Q: a restart through the card (every node
        // and message written as src/mtapp.cpp writes them, the mesh and the phone link made anew, the lines read back)
        else if (line[0] == 'G') mtmSetFix(&m, true, 40.0153, -105.2705, 1650);
        else if (line[0] == 'I') { mtmSetSigning(&m, line[2] == '1'); printf("I %d %d\n", m.signOn ? 1 : 0, m.edReady ? 1 : 0); }   // (1.45) signing
        else if (line[0] == 'L') { mtmSetRelay(&m, line[2] == '1'); printf("L %d\n", m.relayOn ? 1 : 0); }   // (1.44) role CLIENT on / off
        else if (line[0] == 'Y') { MtDeviceStats st = {77, 3950, 3600, 150000, 320000}; mtmPhoneTelemetry(&m, &st, line[2] == '1', now, 1797570000); }
        else if (line[0] == 'Q') {
            static char lines[MT_NODES + MT_CHAT][MTS_LINE_MAX];
            int nl = 0, wn = 0, wc = 0, rn = 0, rc = 0;
            for (int i = 0; i < m.nNodes; i++)
                if ((m.nodes[i].heard || m.nodes[i].restored) && mtsNodeLine(&m.nodes[i], lines[nl], MTS_LINE_MAX) > 0) { nl++; wn++; }
            for (int i = 0; i < m.nChat; i++) if (mtsChatLine(&m.chat[i], lines[nl], MTS_LINE_MAX) > 0) { nl++; wc++; }
            uint8_t priv[32]; const bool pki = m.pkiOn; memcpy(priv, m.priv, 32);
            mtmInit(&m, 0xa1b2c3d4, "NightGlass RedFish", "RF", now, 778);
            mtpInit(&p, 4, 22);
            if (pki) mtmSetKeys(&m, priv, 4444);
            for (int i = 0; i < nl; i++) {
                MtNodeRec r; static MtChat c;
                if (mtsNodeParse(lines[i], &r)) { mtmRestoreNode(&m, &r); rn++; }
                else if (mtsChatParse(lines[i], &c)) { mtmRestoreChat(&m, &c); rc++; }
            }
            printf("Q %d %d %d %d\n", wn, wc, rn, rc);
        }
        fflush(stdout);
    }
}
