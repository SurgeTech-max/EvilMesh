#include "meshnode.h"

#ifndef EVIL_LITE
#include <Arduino.h>
#include <Preferences.h>
#include <esp_random.h>
#include <stdarg.h>
#include <time.h>

#include "../../../core/board.h"
#include "../../../core/storage.h"
#include "../../gps/gps_core.h"
#include "core/ed25519.h"
#include "core/meshlink.h"
#include "core/mtchan.h"
#include "core/mtstore.h"
#include "core/olderlog.h"
#include "core/scratch.h"
#include "core/sha256.h"
#include "core/x25519.h"
#include "meshradio.h"
#include "meshsound.h"
#include "meshtastic.h"

namespace evil {
namespace meshnode {

// NightSignal's files (src/mtapp.cpp there; the formats are core/mtstore, mtchan, mtradio). Private: never print a key, a
// text or a position. conf.txt, channels.txt and app.txt are only read here.
static const char* const CONF_PATH = "/meshtastic/conf.txt";
static const char* const CHANS_PATH = "/meshtastic/channels.txt";
static const char* const APP_PATH = "/meshtastic/app.txt";
static const char* const KEYS_PATH = "/meshtastic/keys.txt";
static const char* const NODES_PATH = "/meshtastic/nodes.txt";
static const char* const CHAT_PATH = "/meshtastic/chat.txt";
static const char* const CHAT_OLDER_PATH = "/nightsignal/mtchat_old.txt";
static const uint32_t CHAT_OLD_MAX = 1000000;       // then it is put aside under that name and a new one begun
static const char* const LOG_PATH = "/meshtastic/log.txt";
static const char* const LOG_OLD = "/meshtastic/log_old.txt";
static const uint32_t LOG_MAX = 64 * 1024;
static const int LOG_BUF = 2048, LOG_LINE = 280;
static const uint32_t LOG_QUIET_MS = 4000;
static const uint32_t STORE_EVERY_MS = 5 * 60 * 1000;
static const uint32_t STOP_MS = 1500;               // stopping: after this no other file is begun (the old ones stay whole)
static const int KEYS_MAX = 500;                    // lines of keys.txt
static const int NODES_FILE = 64;                   // nodes in nodes.txt (NightSignal's MT_NODES)
static const int CHAT_ROOM = 8;                     // texts kept free of the file of older ones: the last 8

struct Seen { uint32_t from, id, hash; };         // a text of the older file (loadChat)
// What kept the loop in a stretch of time: the longest gap between two looks at the radio, and the slowest Step.
struct Stretch { uint32_t gapMs, stepMs, stepEnd; const char* step; };
struct Node {
  uint32_t myNum = 0;
  char longName[40] = "", shortName[5] = "";
  // conf.txt
  bool sharePos = false, okToMqtt = false, teleDev = false, teleEnv = false, relay = false, sign = false;
  uint8_t hops = 0;
  uint32_t niSecs = 0, posSecs = 0, teleMin = 0;
  uint32_t region = MT_REGION_US, preset = MT_PRESET_LONG_FAST, slotNum = 0;
  MtAppSet app;
  MtRadioPlan plan;
  // the key for private messages
  bool keyPending = false;
  uint32_t keyPendingMs = 0;
  char pkiNote[32] = "";
  // what is saved
  uint32_t keysSaved = 0, keysSaveMs = 0, storeSaved = 0, storeSaveMs = 0, cardQuietMs = 0, oldMs = 0;
  int keyLines = 0;
  uint32_t keyKnown = 0, keyLast = 0, keySumMs = 0; // keys heard that the card has already: told of in the log as a sum
  bool chatDue = false;                             // a text came or went: chat.txt within seconds, not minutes
  uint32_t chatMs = 0;
  // the radio's loop
  MlLbt lbt = {};
  uint32_t lastSendMs = 0, radioTryMs = 0;
  bool sentAny = false;
  uint8_t frame[256];
  // the log
  char log[LOG_BUF] = "";
  int logLen = 0;
  uint32_t logLost = 0, watchSeq = 0, damagedSeen = 0, scansSeen = 0, scansBusySeen = 0;
  uint32_t loopLastMs = 0, stretchFrom = 0;
  Stretch loop = {}, beforeTx = {};                 // the stretch now measured, and the one before the packet watched
  char way[28], as[24], words[48], path[180];       // (off the stack: logEvents runs deep)
  // clock and place
  gpsx::GpsCore gps;
  bool gpsHeld = false;                             // another tool has its serial port
  uint32_t clockUnix = 0, clockMs = 0, fixMs = 0, readingsMs = 0;
  // for the screen
  News news = {};
  bool newsDue = false;
  uint32_t newsMs = 0;
  char note[48] = "";
  bool noteDue = false;
  // the way up (startStep)
  uint8_t step = 0;
  bool ready = false, key = false, fileOpen = false, keysDue = false;
  bool stopping = false;
  uint32_t stopFrom = 0;
  fs::File file;                                    // the one being read, over several steps
  bool fileMore = false;
  int pass = 0, nSeen = 0;
  Seen* seen = nullptr;
  // working space, off the stack
  char line[MTS_LINE_MAX + 2];
  MtChat chat;
};
static Node* N = nullptr;
static MtMesh* M = nullptr;

MtMesh* mesh() { return N && N->ready ? M : nullptr; }
bool on() { return N != nullptr; }
const MtRadioPlan& plan() { return N->plan; }
const char* presetName() { return mtPresetName(N->preset); }
const char* privateNote() { return N->pkiNote; }
bool sharing() { return N->sharePos; }
static void say(const char* s) { snprintf(N->note, sizeof(N->note), "%s", s); N->noteDue = true; }
const char* takeNote() { if (!N->noteDue) return nullptr; N->noteDue = false; return N->note; }

// ------------------------------------------------------------------ the clock: the GPS's, else the system's if it was set
uint32_t unixNow() {
  if (N->clockUnix) return N->clockUnix + (millis() - N->clockMs) / 1000;
  const time_t t = time(nullptr);
  return t > 1767225600 && t < 4000000000LL ? (uint32_t)t : 0;       // (from 1 Jan 2026: the chip starts at 1970)
}
bool clockKnown() { return unixNow() != 0; }

static void pollGps() {
  N->gps.feed();
  TinyGPSPlus& g = N->gps.raw();
  if (!g.date.isValid() || !g.time.isValid() || !g.time.isUpdated() || !g.location.isValid() || g.date.year() < 2026 || g.date.year() > 2090) return;
  const uint32_t age = g.time.age();
  int y = g.date.year();
  const int mo = g.date.month(), d = g.date.day();
  if (mo < 1 || mo > 12 || d < 1 || age > 2000) return;
  y -= mo <= 2;                                                       // days since 1970-01-01 (proleptic Gregorian)
  const int era = y / 400, yoe = y - era * 400, doy = (153 * (mo + (mo > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  const uint32_t days = (uint32_t)(era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468);
  N->clockUnix = days * 86400u + g.time.hour() * 3600u + g.time.minute() * 60u + g.time.second();
  N->clockMs = millis() - age;
}

// ------------------------------------------------------------------ files: written beside, then put in place
static void tmpOf(const char* path, char* out, size_t cap) { snprintf(out, cap, "%s.tmp", path); }
static fs::File openRead(const char* path) {
  char tmp[48];
  tmpOf(path, tmp, sizeof(tmp));
  if (storage().exists(path)) return storage().open(path, FILE_READ, false);
  if (storage().exists(tmp)) return storage().open(tmp, FILE_READ, false);   // (a save cut short left only the new one)
  return fs::File();
}
static bool late() { return N->stopping && millis() - N->stopFrom >= STOP_MS; }
static fs::File beginFile(const char* path) {
  if (late()) return fs::File();
  char tmp[48];
  tmpOf(path, tmp, sizeof(tmp));
  if (!storage().exists(path) && storage().exists(tmp)) storage().rename(tmp, path);   // never empty the only copy
  return storage().open(tmp, FILE_WRITE);
}
static bool finishFile(fs::File& f, const char* path, bool ok) {
  char tmp[48];
  tmpOf(path, tmp, sizeof(tmp));
  const size_t want = f ? f.position() : 0;
  if (f) f.close();
  if (ok) {                                         // the last bytes leave at close(): were they taken?
    fs::File r = storage().open(tmp, FILE_READ, false);
    ok = r && r.size() == want;
    if (r) r.close();
  }
  if (!ok) { storage().remove(tmp); return false; }
  storage().remove(path);
  return storage().rename(tmp, path);
}
static void readLine(fs::File& f, char* line, int cap, bool* more) {
  int len = 0;
  for (;;) {
    uint8_t c = '\n';
    *more = f.available() > 0 && f.read(&c, 1) == 1;
    if (!*more || c == '\n') break;
    if (c != '\r' && len < cap - 1) line[len++] = (char)c;
  }
  line[len] = 0;
}
static bool putLine(fs::File& f, int len) {         // N->line, `len` long
  N->line[len] = '\n';
  return f.write((const uint8_t*)N->line, (size_t)len + 1) == (size_t)len + 1;
}

// ------------------------------------------------------------------ /meshtastic/log.txt, as NightSignal keeps it: what happened
// to direct messages. Node numbers and packet ids only. To the card only while the radio is quiet.
static void logLine(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
static void logLine(const char* fmt, ...) {
  char* const line = N->log + N->logLen;            // (written in its place: nothing of it on the stack)
  const int left = LOG_BUF - N->logLen, cap = left < LOG_LINE ? left : LOG_LINE;
  if (left < 40) { N->logLost++; return; }
  const uint32_t now = millis(), u = unixNow();
  int n = u ? snprintf(line, (size_t)cap, "%lu %02lu:%02lu:%02lu ", (unsigned long)now, (unsigned long)(u / 3600 % 24),
                       (unsigned long)(u / 60 % 60), (unsigned long)(u % 60))
            : snprintf(line, (size_t)cap, "%lu --:--:-- ", (unsigned long)now);
  va_list ap;
  va_start(ap, fmt);
  n += vsnprintf(line + n, (size_t)(cap - n - 1), fmt, ap);
  va_end(ap);
  if (n > cap - 2) {
    if (cap < LOG_LINE) { line[0] = 0; N->logLost++; return; }   // the buffer is full
    n = cap - 2;
  }
  line[n++] = '\n';
  line[n] = 0;
  N->logLen += n;
}
static fs::File openLog() {
  fs::File f = storage().open(LOG_PATH, FILE_APPEND);
  if (f && f.size() > LOG_MAX) {
    f.close();
    storage().remove(LOG_OLD);
    storage().rename(LOG_PATH, LOG_OLD);
    f = storage().open(LOG_PATH, FILE_APPEND);
  }
  return f;
}
// Written and closed before the next thing is done: if that never ends, the last line says what it was.
void logNow(const char* fmt, ...) {
  char line[160];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(line, sizeof(line), fmt, ap);
  va_end(ap);
  Serial.printf("[NightSignal] %s\n", line);
  if (!storage().sdOk()) return;
  fs::File f = openLog();
  if (!f) return;
  f.printf("%lu --:--:-- %s\n", (unsigned long)millis(), line);
  f.close();
}
// Nothing goes to the card by itself while a packet is on the air, or while a text's next try (its late ones too) or an
// acknowledgement is due within the next second: a write can stop the loop for 0.4 s. Not held for a text that itself waits
// for the hour's sending limit. (NightSignal's cardHold; what other tools of Evil write is not asked.)
static bool cardHold() {
  if (!meshradio::up()) return meshradio::bringing();   // (some steps of the loop, and then a try may be due)
  return meshradio::busy() || (meshradio::dutyAllows(255, false) && mtmTxSoon(M, millis(), 1000));
}
static void logFlush(bool force) {
  if (!N->logLen || !storage().sdOk()) return;
  const uint32_t now = millis();
  if (!force) {
    const bool full = N->logLen > LOG_BUF * 5 / 8 && now - N->lastSendMs >= 300;
    if (mtmAckWaitMs(M, now) >= 0 || cardHold()) return;
    if (!full && now - N->lastSendMs < LOG_QUIET_MS) return;
    for (int i = 0; !full && i < MT_TXQ; i++)
      if (M->tx[i].used && M->tx[i].tries < mtmTriesOf(&M->tx[i]) && (int32_t)(M->tx[i].nextMs - now) < 1500) return;
  }
  Step step("log to the card");
  fs::File f = openLog();
  if (!f) return;
  f.write((const uint8_t*)N->log, (size_t)N->logLen);
  if (N->logLost) f.printf("%lu (%lu lines did not fit in the buffer)\n", (unsigned long)now, (unsigned long)N->logLost);
  f.close();
  N->logLen = 0;
  N->logLost = 0;
}
// how a packet came: ", direct" or ", 2 hops, by ..78"; and the relay a frame of this device names: " via ..78"
static const char* wayIn(const MtEvent& e) {
  if (!e.via && !e.hops) return ", direct";
  if (!e.via) snprintf(N->way, sizeof(N->way), ", %u hop%s, relay unknown", e.hops, e.hops == 1 ? "" : "s");
  else snprintf(N->way, sizeof(N->way), ", %u hop%s, by ..%02x", e.hops, e.hops == 1 ? "" : "s", e.via);
  return N->way;
}
static const char* wayOut(const MtEvent& e) {
  N->way[0] = 0;
  if (e.via) snprintf(N->way, sizeof(N->way), " via ..%02x", e.via);
  return N->way;
}
static const char* sentAs(const MtEvent& e) {      // a text sent again goes under a packet id of its own
  N->as[0] = 0;
  if (e.port == MT_PORT_TEXT && e.ref) snprintf(N->as, sizeof(N->as), ", as id %08lx", (unsigned long)e.ref);
  return N->as;
}
static const char* portName(uint8_t p) {
    return p == MT_PORT_TEXT ? "text" : p == MT_PORT_ROUTING ? "ack" : p == MT_PORT_NODEINFO ? "card" : p == MT_PORT_POSITION ? "position" : p == MT_PORT_TRACEROUTE ? "path" : "other";
}
const char* heardWords(uint32_t num, bool* lately) {
  uint32_t secs;
  bool mqtt;
  const bool known = mtmLastHeard(M, num, millis(), unixNow(), &secs, &mqtt);
  if (lately) *lately = known && secs < MT_HEARD_LATELY_S;
  mtHeardWords(N->words, sizeof(N->words), known, secs, mqtt);
  return N->words;
}
static const char* heardWhat(const MtEvent& e) {    // what a packet of a partner's was (MTE_HEARD)
  const char* to = e.err == 0 ? "to everyone" : e.err == 1 ? "to this device" : "to another node";
  if (!e.ref) snprintf(N->words, sizeof(N->words), e.pki ? "a private packet %s" : "one on an unknown channel %s", to);
  else if (e.ref == MT_PORT_TELEMETRY) snprintf(N->words, sizeof(N->words), "telemetry %s", to);
  else if (e.ref == MT_PORT_WAYPOINT) snprintf(N->words, sizeof(N->words), "waypoint %s", to);
  else if (e.ref < 256 && strcmp(portName((uint8_t)e.ref), "other")) snprintf(N->words, sizeof(N->words), "%s %s", portName((uint8_t)e.ref), to);
  else snprintf(N->words, sizeof(N->words), "port %lu %s", (unsigned long)e.ref, to);
  return N->words;
}
void pathWay(char* out, int cap, uint32_t from, const uint32_t* hop, int n, const int8_t* snr, int ns, uint32_t to, bool numbers) {
  out[0] = 0;
  for (int i = -1, o = 0; i < n + (to != 0) && o < cap; i++) {
    const uint32_t who = i < 0 ? from : i < n ? hop[i] : to;
    char w[12], q[10] = "";
    const MtNodeRec* r = mtmNode(M, who);
    if (who == M->myNum) snprintf(w, sizeof(w), "you");
    else if (who == MT_HOP_UNKNOWN) snprintf(w, sizeof(w), "?");
    else if (!numbers && r && r->hasUser && r->shortName[0]) snprintf(w, sizeof(w), "%s", r->shortName);
    else snprintf(w, sizeof(w), "!%08lx", (unsigned long)who);
    if (i >= 0 && i < ns && snr[i] != MT_SNR_UNKNOWN) {   // (quarters of a dB, one decimal; no float: that costs much stack)
      const int a = abs((int)snr[i]);
      snprintf(q, sizeof(q), " %s%d.%c", snr[i] < 0 ? "-" : "", a / 4, "0258"[a % 4]);
    } else if (i >= 0) snprintf(q, sizeof(q), " ?");
    o += snprintf(out + o, (size_t)(cap - o), "%s%s%s", i < 0 ? "" : " > ", w, q);
  }
}

// The log tells two stretches of each packet apart (NightSignal 1.3): before it, since the last such line, and while it was on the
// air. The gap and the step of a stretch are started and taken together, so a step is never longer than its gap.
Step::Step(const char* n) : name(n), t0(millis()) {}
Step::~Step() {
  if (!N) return;
  const uint32_t now = millis(), d = now - ((int32_t)(N->stretchFrom - t0) > 0 ? N->stretchFrom : t0);
  if (d >= 20 && d > N->loop.stepMs) { N->loop.stepMs = d; N->loop.step = name; N->loop.stepEnd = now; }
}
static void loopLook() {
  const uint32_t now = millis();
  if (now - N->loopLastMs > N->loop.gapMs) N->loop.gapMs = now - N->loopLastMs;
  N->loopLastMs = now;
}
static Stretch stretchEnd() {                       // what was measured up to now; the next stretch begins
  loopLook();
  const Stretch s = N->loop;
  N->loop = {};
  N->stretchFrom = N->loopLastMs;
  return s;
}

// The events the mesh logic left (lib/cpcore/mtmesh.h), as lines.
static void logEvents() {
    MtEvent e;
    while (mtmEventPop(M, &e)) {
        const unsigned long peer = e.peer, id = e.id, ref = e.ref;
        switch (e.kind) {
            case MTE_TX:
                if (e.port == MT_PORT_ROUTING)
                    logLine("tx ack to !%08lx for %08lx (id %08lx, ch %u)%s", peer, ref, id, e.ch, wayOut(e));
                else if (e.port == MT_PORT_NODEINFO && e.err == 1 && !e.ref)   // (1.45.2) asking for its key (a text waits)
                    logLine("tx card to !%08lx id %08lx ch %u, asking its card: a text waits for its key", peer, id, e.ch);
                else if (e.port == MT_PORT_NODEINFO && e.ref)          // (1.45.1) an ask: why, how far, how many this hour
                    logLine("tx card to !%08lx id %08lx try %u ch %u, asking its name (%s, hop limit %lu; %lu asked in the last hour)", peer, id,
                            e.tryNo, e.ch, (e.ref & 0xff) == MT_ASK_DIRECT ? "heard directly" : (e.ref & 0xff) == MT_ASK_OPENED ? "opened" : "written to",
                            (unsigned long)(e.ref >> 8), (unsigned long)e.err);
                else
                    logLine("tx %s to !%08lx id %08lx try %u ch %u%s%s%s%s", portName(e.port), peer, id, e.tryNo, e.ch, e.pki ? " private" : "",
                            e.fromPhone ? " from app" : "", wayOut(e), sentAs(e));
                N->watchSeq = meshradio::sentCount() + 1;               // sent right after this (radioLoop)
                N->beforeTx = stretchEnd();
                break;
            case MTE_ACKED:
                logLine("ACKED %s id %08lx by !%08lx, %lu ms after try %u (%d dBm, %d dB)%s", portName(e.port), id, peer, ref, e.tryNo, e.rssi, e.snr, wayIn(e));
                break;
            case MTE_REFUSED:
                logLine("REFUSED id %08lx by !%08lx: error %lu (%s)", id, peer, (unsigned long)e.err,
                        e.err == MT_ROUTING_ERR_NO_CHANNEL ? (e.pki ? "channel/key mismatch: its radio holds an old key for this node, or this one an old key of its"
                                                                    : "channel/key mismatch: it takes private direct messages only")
                        : e.err == MT_ROUTING_ERR_PKI_UNKNOWN_PUBKEY ? "unknown key"
                        : e.err == MT_ROUTING_ERR_PKI_FAILED ? "private failed" : "other");
                if (e.err == MT_ROUTING_ERR_NO_CHANNEL) say(e.pki ? "refused: it holds an old key for us (remove, re-add)" : "refused: it takes private messages only");
                break;
            case MTE_KEY_RETRY: logLine("key sent to !%08lx; id %08lx tried again as %08lx", peer, id, ref); break;
            case MTE_FAILED: logLine("FAILED %s id %08lx to !%08lx after %u tries; it was %s", portName(e.port), id, peer, e.tryNo, heardWords(e.peer)); break;
            case MTE_DM_IN:
                logLine("rx %s from !%08lx id %08lx%s%s ch %u (%d dBm, %d dB)%s%s", portName(e.port), peer, id, e.copy ? " COPY" : "", e.pki ? " private" : "",
                        e.ch, e.rssi, e.snr, wayIn(e), sentAs(e));
                break;
            case MTE_ACK_DUE:
                logLine("ack for %08lx from !%08lx queued (id %08lx, after %d ms)%s", ref, peer, id, (int)e.rssi,
                        e.err ? (e.err == MT_ROUTING_ERR_PKI_UNKNOWN_PUBKEY ? " as unknown key" : " as a refusal") : "");
                break;
            case MTE_ACK_SKIPPED: logLine("copy of %08lx from !%08lx not acked again (acked under 5 s ago)", id, peer); break;
            case MTE_OWN_HEARD:
                logLine("own id %08lx (try %u) heard passed on by relay ..%02lx, %lu hop%s (%d dBm, %d dB)", id, e.tryNo, peer & 0xff, ref, ref == 1 ? "" : "s",
                        e.rssi, e.snr);
                break;
            case MTE_ACK_STRAY: logLine("ack from !%08lx for %08lx matches nothing waiting (%d dBm, %d dB)", peer, ref, e.rssi, e.snr); break;
            // (1.45.2)
            case MTE_RELAYED:
                logLine("RELAYED %s id %08lx to !%08lx by ..%02lx after try %u: tries go on until its ack", portName(e.port), id, peer, ref & 0xff,
                        e.tryNo);                            // (1.45.3: they stopped here in 1.45.2)
                break;
            case MTE_RELAYED_END:                            // (1.45.3)
                logLine("NO ACK for %s id %08lx to !%08lx after %u tries, heard passed on: stays relayed (a late ack still counts); it was %s", portName(e.port), id,
                        peer, e.tryNo, heardWords(e.peer));
                break;
            case MTE_LATE_ACK:
                if (e.err) logLine("late refusal of id %08lx by !%08lx: error %lu, %lu ms after its last try (it was %s)", id, peer, (unsigned long)e.err, ref,
                                   e.tryNo == MTC_HEARD ? "relayed" : e.tryNo == MTC_FAILED ? "failed" : "delivered");
                else logLine("ACKED late id %08lx by !%08lx, %lu ms after its last try (it was %s) (%d dBm, %d dB)", id, peer, ref,
                             e.tryNo == MTC_HEARD ? "relayed" : e.tryNo == MTC_FAILED ? "failed" : "delivered already", e.rssi, e.snr);
                if (e.err == MT_ROUTING_ERR_NO_CHANNEL) say(e.pki ? "refused: it holds an old key for us (remove, re-add)" : "refused: it takes private messages only");
                break;
            case MTE_KEY_WAIT: logLine("text id %08lx to !%08lx waits for its key (up to %lu s)", id, peer, (unsigned long)(MT_KEY_WAIT_MS / 1000)); break;
            case MTE_KEY_CAME: logLine("key of !%08lx came after %lu ms: text id %08lx goes private", peer, ref, id); break;
            case MTE_UNLOCKED:
                logLine("no key for !%08lx: text id %08lx goes UNLOCKED (channel key; Meshtastic 2.7+ refuses that)", peer, id);
                say("no key came: sent unlocked");
                break;
            // (1.49) was the other side on the air? Every packet of a partner no other line tells of; the path test
            case MTE_HEARD:
                logLine("HEARD !%08lx: %s, id %08lx%s%s (%d dBm, %d dB)", peer, heardWhat(e), id, wayIn(e), e.copy ? ", through MQTT" : "", e.rssi, e.snr);
                break;
            case MTE_PATH_COPY: logLine("path test id %08lx heard passed on by relay ..%02lx, %lu on its way so far", id, peer & 0xff, ref); break;
            case MTE_PATH: {
                const MtPath& p = M->path;
                char* const a = N->path;
                a[0] = 0;
                if (e.tryNo == MTPA_ANSWERED) {
                    pathWay(a, sizeof(N->path), M->myNum, p.r.towards, p.r.nTowards, p.r.snrTowards, p.r.nSnrTowards, p.to, true);
                    logLine("PATH TEST id %08lx: !%08lx answered after %lu ms; there: %s", id, peer, ref, a);
                    pathWay(a, sizeof(N->path), p.to, p.r.back, p.r.nBack, p.r.snrBack, p.r.nSnrBack, M->myNum, true);
                    logLine("  back: %s", a);
                } else if (e.tryNo == MTPA_REFUSED) logLine("PATH TEST id %08lx: !%08lx answered after %lu ms without a route (error %lu)", id, peer, ref, (unsigned long)e.err);
                else {
                    if (p.copies) pathWay(a, sizeof(N->path), M->myNum, p.r.towards, p.r.nTowards, p.r.snrTowards, p.r.nSnrTowards, 0, true);
                    logLine("PATH TEST id %08lx: no answer from !%08lx in %lu s; it was %s; %s%s", id, peer, ref / 1000, heardWords(e.peer),
                            !p.sent ? "never sent" : p.copies ? "last heard passed on: " : "nobody heard passing it on", a);
                }
                break;
            }
            case MTE_KEY_FOUND: logLine("key of !%08lx found in keys.txt (%s)", peer, ref ? "a private message from it" : "writing to it"); break;
        }
    }
    if (M->evLost) { logLine("(%lu events lost)", (unsigned long)M->evLost); M->evLost = 0; }
    const uint32_t dmg = meshradio::damaged();              // frames the radio heard but could not read (bad checksum)
    if (dmg > N->damagedSeen) logLine("%lu damaged frame%s heard", (unsigned long)(dmg - N->damagedSeen), dmg - N->damagedSeen == 1 ? "" : "s");
    N->damagedSeen = dmg;
}
// A frame to one node: its time on the air and how long after it the radio was listening again.
static void logTiming() {
  const meshradio::Sent s = meshradio::lastSent();
  if (!N->watchSeq || s.seq < N->watchSeq) return;
  const uint32_t sc = meshradio::scans(), sb = meshradio::scansBusy();
  const Stretch on = stretchEnd(), &pre = N->beforeTx;
  char onStep[56] = "", preStep[80] = "";
  if (on.step) snprintf(onStep, sizeof(onStep), "; slowest step: %s, %lu ms", on.step, (unsigned long)on.stepMs);
  if (pre.step) {
    const int32_t ago = (int32_t)(N->lastSendMs - pre.stepEnd);   // (a key looked up for this very packet ends just after: 0)
    snprintf(preStep, sizeof(preStep), "; slowest step: %s, %lu ms, ended %ld.%ld s earlier", pre.step, (unsigned long)pre.stepMs,
             ago > 0 ? (long)(ago / 1000) : 0l, ago > 0 ? (long)(ago % 1000 / 100) : 0l);
  }
  char end[72];
  if (s.fail) snprintf(end, sizeof(end), "SEND FAILED (%s), given up %d ms after it", s.fail, s.lateMs);
  else snprintf(end, sizeof(end), "listening again %d ms after it ended", s.lateMs);
  logLine("  on the air %lu ms; %s; meanwhile: longest loop gap %lu ms%s; before it: longest loop gap %lu ms%s; %lu scan%s, %lu busy",
          (unsigned long)s.airMs, end, (unsigned long)on.gapMs, onStep, (unsigned long)pre.gapMs, preStep,
          (unsigned long)(sc - N->scansSeen), sc - N->scansSeen == 1 ? "" : "s", (unsigned long)(sb - N->scansBusySeen));
  N->scansSeen = sc;
  N->scansBusySeen = sb;
  N->watchSeq = 0;
}

// ------------------------------------------------------------------ settings
static void eachLine(const char* path, void (*take)(const char* line)) {
  fs::File f = openRead(path);
  bool more = f;
  while (more) {
    readLine(f, N->line, sizeof(N->line), &more);
    if (N->line[0]) take(N->line);
  }
  if (f) f.close();
  memset(N->line, 0, sizeof(N->line));              // (channel keys pass through here)
}
// The same for a file that may be long, over several steps: true when it is done. Line by line for some ms at a time.
static const uint32_t READ_MS = 60;
static bool someLines(const char* path, void (*take)(const char* line)) {
  if (!N->fileOpen) { N->file = openRead(path); N->fileMore = N->file; N->fileOpen = true; }
  const uint32_t t0 = millis();
  while (N->fileMore) {
    readLine(N->file, N->line, sizeof(N->line), &N->fileMore);
    if (N->line[0]) take(N->line);
    if (N->fileMore && millis() - t0 >= READ_MS) return false;
  }
  if (N->file) N->file.close();
  N->file = fs::File();
  N->fileOpen = false;
  return true;
}
static uint32_t numIn(const char* s, uint32_t lo, uint32_t hi) {   // 0: out of range (then the default)
  const unsigned long v = strtoul(s, nullptr, 10);
  return v >= lo && v <= hi ? (uint32_t)v : 0;
}
static void confLine(const char* l) {
  const auto is = [&](const char* k) { return strncmp(l, k, strlen(k)) == 0; };
  if (is("POS:")) N->sharePos = l[4] == '1';
  else if (is("NAME:") && mtNameOk(l + 5)) snprintf(N->longName, sizeof(N->longName), "%s", l + 5);
  else if (is("SHORT:") && mtShortOk(l + 6)) snprintf(N->shortName, sizeof(N->shortName), "%s", l + 6);
  else if (is("CH2:") && mtChannelNameOk(l + 4) && M->chans.ch[1].role == MT_CH_OFF) {      // 1.41's second channel, with the public key
    MtChannel& c = M->chans.ch[1];                  // (channels.txt, read after this, takes its place)
    c.role = MT_CH_SECONDARY;
    snprintf(c.name, sizeof(c.name), "%s", l + 4);
    c.psk[0] = 1;
    c.pskLen = 1;
  }
  else if (mtRadioConfLine(l, N->myNum, &N->region, &N->preset, &N->slotNum) < 0 && is("REGION:"))
    Serial.println("[NightSignal] the region in conf.txt was not set on this Cardputer: US kept");
  else if (is("HOPS:")) N->hops = (uint8_t)numIn(l + 5, 1, 7);
  else if (is("NISECS:")) N->niSecs = numIn(l + 7, MT_NODEINFO_MIN_S, 7 * 86400);
  else if (is("POSSECS:")) N->posSecs = numIn(l + 8, MT_POS_MIN_S, 86400);
  else if (is("MQTT:")) N->okToMqtt = l[5] == '1';
  else if (is("TELE:") && (l[5] == '0' || l[5] == '1') && (l[6] == '0' || l[6] == '1') && l[7] == ',') {
    N->teleDev = l[5] == '1';
    N->teleEnv = l[6] == '1';
    N->teleMin = numIn(l + 8, MT_TELE_MIN_S / 60, 7 * 1440);
  }
  else if (is("ROLE:")) N->relay = strcmp(l + 5, "1") == 0;
  else if (is("SIGN:")) N->sign = strcmp(l + 5, "1") == 0;
}
static void loadChannels() {
  fs::File f = openRead(CHANS_PATH);
  if (!f) return;
  MtChannels c;
  memset(&c, 0, sizeof(c));
  bool more = true;
  while (more) {
    readLine(f, N->line, sizeof(N->line), &more);
    int idx = 0;
    MtChannel one;
    if (!N->line[0]) continue;
    if (mtChPosParse(N->line, &idx)) c.ch[idx].posSet = c.ch[idx].role != MT_CH_OFF;
    else if (mtChLineParse(N->line, &idx, &one) && idx >= 0 && idx < MT_CHANNELS) c.ch[idx] = one;
    memset(&one, 0, sizeof(one));
  }
  f.close();
  if (c.ch[0].role == MT_CH_PRIMARY) M->chans = c;
  else Serial.println("[NightSignal] channels.txt not readable: LongFast only");
  memset(&c, 0, sizeof(c));
  memset(N->line, 0, sizeof(N->line));
}
// The radio from the region, preset and slot: Meshtastic's own calculation (core/mtradio).
static void makePlan() {
  const int most = N->app.txPower && N->app.txPower < 22 ? N->app.txPower : 22;
  const auto make = [&] { return mtRadioPlan(N->region, N->preset, N->slotNum, mtChName(&M->chans, 0, mtPresetName(N->preset)), most, &N->plan); };
  if (!make()) { N->region = MT_REGION_US; N->preset = MT_PRESET_LONG_FAST; N->slotNum = 0; make(); }
  if (N->plan.fellBack) { N->preset = MT_PRESET_LONG_FAST; N->slotNum = 0; make(); }
  if (N->slotNum > N->plan.slots) { N->slotNum = 0; make(); }
  M->region = N->region;
  M->preset = N->preset;
  M->channelNum = N->slotNum;
  const MtChannels c = M->chans;
  mtmSetChannels(M, &c, mtPresetName(N->preset));
}

// ------------------------------------------------------------------ keys. This Cardputer's own: in its flash storage (NVS "ngmt",
// "priv") with a copy on the card, as NightSignal keeps it. A full-flash image wipes the first; the copy then brings it back.
static int hexVal(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }
static bool unhex32(const char* s, uint8_t out[32]) {
  for (int i = 0; i < 32; i++) {
    const int a = hexVal(s[2 * i]), b = a < 0 ? -1 : hexVal(s[2 * i + 1]);
    if (b < 0) return false;
    out[i] = (uint8_t)(a * 16 + b);
  }
  return true;
}
static uint32_t ownNum() {
  const uint64_t e = ESP.getEfuseMac();
  uint8_t mac[6];
  for (int i = 0; i < 6; i++) mac[i] = (uint8_t)(e >> (8 * i));
  return mtNodeNum(mac);
}
static void keyPath(char* path, size_t cap) { snprintf(path, cap, "/meshtastic/key_%08lx.txt", (unsigned long)ownNum()); }
bool haveKey() {
  char path[40];
  keyPath(path, sizeof(path));
  if (storage().exists(path)) return true;
  Preferences nv;
  if (!nv.begin("ngmt", true)) return false;
  const bool have = nv.getBytesLength("priv") == 32;
  nv.end();
  return have;
}
static bool readKeyFile(uint8_t priv[32], bool* unreadable) {
  char path[40], line[96] = "";
  keyPath(path, sizeof(path));
  *unreadable = false;
  if (!storage().exists(path)) return false;
  fs::File f = storage().open(path, FILE_READ, false);
  bool more = true, ok = false;
  while (f && more && !ok) {
    readLine(f, line, sizeof(line), &more);
    ok = strncmp(line, "PRIV:", 5) == 0 && strlen(line + 5) >= 64 && unhex32(line + 5, priv);
  }
  if (f) f.close();
  memset(line, 0, sizeof(line));
  *unreadable = !ok;
  return ok;
}
static bool writeKeyFile(const uint8_t priv[32]) {
  char path[40];
  keyPath(path, sizeof(path));
  fs::File f = storage().open(path, FILE_WRITE);
  if (!f) return false;
  f.print("PRIV:");
  for (int i = 0; i < 32; i++) f.printf("%02x", priv[i]);
  f.print("\n");
  f.close();
  uint8_t back[32];
  bool bad = false;
  const bool ok = readKeyFile(back, &bad) && memcmp(back, priv, 32) == 0;
  memset(back, 0, sizeof(back));
  return ok;
}
// false: none yet (keyPending: one is made once the radio is up), or a key file that cannot be read: private messages stay
// off then and the file is left as it is.
static bool ownKey(uint8_t priv[32]) {
  Preferences nv;
  const bool nvOk = nv.begin("ngmt", false);
  uint8_t card[32];
  bool unreadable = false, have = false;
  const bool onCard = readKeyFile(card, &unreadable);
  if (nvOk && nv.getBytesLength("priv") == 32 && nv.getBytes("priv", priv, 32) == 32) {
    have = true;
    if (!onCard) writeKeyFile(priv);                // the card's copy: missing or unreadable
    else if (memcmp(card, priv, 32) != 0) Serial.println("[NightSignal] the card's key copy differs from the Cardputer's own: left as it is");
  } else if (onCard) {
    have = true;
    memcpy(priv, card, 32);
    if (nvOk && nv.putBytes("priv", priv, 32) == 32) Serial.println("[NightSignal] key taken from the card and kept in the Cardputer");
  } else if (unreadable) snprintf(N->pkiNote, sizeof(N->pkiNote), "off: key file unreadable");
  else {
    snprintf(N->pkiNote, sizeof(N->pkiNote), "making a key");
    N->keyPending = true;
    N->keyPendingMs = millis();
  }
  if (nvOk) nv.end();
  memset(card, 0, sizeof(card));
  return have;
}
// A new one: the chip's random numbers mixed with timing, the SX1262's own noise and the chip's number, through SHA-256.
static void makeKey(uint8_t priv[32]) {
  Sha256 h;
  sha256Init(&h);
  for (int i = 0; i < 64; i++) {
    uint32_t v[2] = {esp_random(), (uint32_t)micros()};
    sha256Update(&h, (const uint8_t*)v, sizeof(v));
    delayMicroseconds(20 + (v[0] & 63));
  }
  uint8_t rf[16];
  sha256Update(&h, rf, (size_t)meshradio::noise(rf, sizeof(rf)));
  const uint32_t after[2] = {esp_random(), (uint32_t)micros()};
  sha256Update(&h, (const uint8_t*)after, sizeof(after));
  const uint64_t mac = ESP.getEfuseMac();
  sha256Update(&h, (const uint8_t*)&mac, sizeof(mac));
  sha256Final(&h, priv);
  x25519Clamp(priv);
  memset(rf, 0, sizeof(rf));
}
static void applyKey(const uint8_t priv[32], const char* how) {
  const uint32_t t0 = millis();
  mtmSetKeys(M, priv, esp_random());
  N->pkiNote[0] = 0;
  Serial.printf("[NightSignal] private messages on (key %s, made ready in %lu ms)\n", how, (unsigned long)(millis() - t0));
  logLine("private messages on (key %s)", how);
}

// keys.txt: other nodes' public keys, "%08lx %d <64 hex>" a line; looked up when needed, new ones added at the end.
static bool keyLine(const char* line, uint32_t* num, uint8_t* ch, uint8_t key[32]) {
  const char* sp = strchr(line, ' ');
  if (!sp || sp - line != 8 || strlen(line) < 8 + 1 + 1 + 1 + 64 || sp[2] != ' ') return false;
  *num = (uint32_t)strtoul(line, nullptr, 16);
  *ch = (uint8_t)(sp[1] >= '0' && sp[1] <= '7' ? sp[1] - '0' : 0);
  return unhex32(sp + 3, key);
}
// ctx: set when the core asks, for a message (then the log says so if there is none; found: MTE_KEY_FOUND says it).
static bool keyStoreLookup(void* ctx, uint32_t num, uint8_t key[32], uint8_t* ch) {
  Step step("key looked up on the card");
  fs::File f = openRead(KEYS_PATH);
  char line[100];
  bool more = f, found = false;
  for (int n = 0; more && !found && n < KEYS_MAX + 50; n++) {
    readLine(f, line, sizeof(line), &more);
    uint32_t k;
    found = keyLine(line, &k, ch, key) && k == num;
  }
  if (f) f.close();
  if (ctx && !found) logLine("key of !%08lx needed for a message, looked up: %s", (unsigned long)num, storage().sdOk() ? "not in keys.txt" : "no card");
  return found;
}
// First those of the nodes listed, then the rest while there is room: the file twice, over several steps (true: done).
static void peerKeyLine(const char* l) {
  uint32_t num;
  uint8_t ch, key[32];
  if (N->pass == 0) N->keyLines++;
  else if (M->nNodes >= MT_NODES) { N->fileMore = false; return; }
  if (!keyLine(l, &num, &ch, key)) return;
  const MtNodeRec* had = mtmNode(M, num);
  if ((N->pass == 0 && !had) || (had && had->keyKept) || !mtmNodeKey(M, num, key, ch, millis(), false)) return;
  for (int i = 0; i < M->nNodes; i++) if (M->nodes[i].num == num) M->nodes[i].keyKept = true;
}
static bool loadPeerKeys() {
  if (N->pass == 0 && !N->fileOpen) { mtmSetKeyStore(M, keyStoreLookup, N); N->keyLines = 0; }
  if (!someLines(KEYS_PATH, peerKeyLine)) return false;
  if (N->pass++ == 0) return false;
  N->pass = 0;
  N->keysSaved = M->keysLearned;
  return true;
}
static int keyText(const MtNodeRec* r, char* line, size_t cap) {
  int n = snprintf(line, cap, "%08lx %d ", (unsigned long)r->num, r->ch);
  for (int k = 0; k < 32; k++) n += snprintf(line + n, cap - (size_t)n, "%02x", r->key[k]);
  return n + snprintf(line + n, cap - (size_t)n, "\n");
}
static void saveAllKeys() {                         // the whole file: only when a key in it changed, or it is full
  fs::File f = beginFile(KEYS_PATH);
  if (!f) return;
  char line[100];
  bool ok = true;
  int n = 0;
  for (int i = 0; ok && i < M->nNodes; i++) {
    if (!M->nodes[i].hasKey) continue;
    const int len = keyText(&M->nodes[i], line, sizeof(line));
    ok = f.write((const uint8_t*)line, (size_t)len) == (size_t)len;
    n++;
  }
  fs::File old = storage().exists(KEYS_PATH) ? storage().open(KEYS_PATH, FILE_READ, false) : fs::File();
  bool more = old;
  if (!old && storage().exists(KEYS_PATH)) ok = false;   // (there, but it did not open: nothing is replaced then)
  while (ok && more && n < KEYS_MAX) {              // then those of nodes no longer in the list, as they were
    uint32_t num;
    uint8_t ch, key[32];
    readLine(old, line, sizeof(line), &more);
    if (!keyLine(line, &num, &ch, key)) continue;
    const MtNodeRec* r = mtmNode(M, num);
    if (r && r->hasKey) continue;
    const size_t len = strlen(line);
    ok = f.write((const uint8_t*)line, len) == len && f.write((const uint8_t*)"\n", 1) == 1;
    n++;
  }
  if (old) old.close();
  if (!finishFile(f, KEYS_PATH, ok)) { Serial.println("[NightSignal] node keys not saved: the card did not take them (the old file is kept)"); return; }
  N->keyLines = n;
  for (int i = 0; i < M->nNodes; i++) M->nodes[i].keyKept = M->nodes[i].hasKey;
}
static bool endsOpen(const char* path) {            // the last line has no end (a battery lost while writing it)
  fs::File f = storage().exists(path) ? storage().open(path, FILE_READ, false) : fs::File();
  uint8_t c = '\n';
  if (f && f.size() > 0 && f.seek(f.size() - 1)) f.read(&c, 1);
  if (f) f.close();
  return c != '\n';
}
static void savePeerKeys() {
  Step step("keys to the card");
  N->keysSaved = M->keysLearned;
  if (N->keyLines >= KEYS_MAX || !storage().exists(KEYS_PATH)) { saveAllKeys(); return; }
  for (int i = 0; i < M->nNodes; i++) {
    MtNodeRec* r = &M->nodes[i];
    if (!r->hasKey || r->keyKept) continue;
    if (late()) return;                             // (the node sends its key again; it is asked for when needed)
    uint8_t was[32], ch = 0;
    if (keyStoreLookup(nullptr, r->num, was, &ch)) {
      if (memcmp(was, r->key, 32) != 0) { saveAllKeys(); return; }    // another key than the card's: that line is replaced
      r->keyKept = true;
      N->keyKnown++;
      N->keyLast = r->num;
      continue;
    }
    char line[100];
    const int len = keyText(r, line, sizeof(line));
    const bool cut = endsOpen(KEYS_PATH);
    fs::File f = storage().open(KEYS_PATH, FILE_APPEND, false);
    if (!f) return;
    if (cut) f.write((const uint8_t*)"\n", 1);
    r->keyKept = f.write((const uint8_t*)line, (size_t)len) == (size_t)len;
    f.close();
    N->keyLines++;
  }
  if (N->keyKnown && (!N->keySumMs || millis() - N->keySumMs >= 600000)) {
    logLine("keys heard that keys.txt has already: %lu since the last such line (looked up on the card, the last one of !%08lx)",
            (unsigned long)N->keyKnown, (unsigned long)N->keyLast);
    N->keyKnown = 0;
    N->keySumMs = millis();
  }
}

// ------------------------------------------------------------------ the node list and the conversations
static MtNodeRec* nodeRec(uint32_t num) {
  for (int i = 0; i < M->nNodes; i++) if (M->nodes[i].num == num) return &M->nodes[i];
  return nullptr;
}
static void nodeLine(const char* l) {
  MtNodeRec r;
  char kind;
  uint32_t a, b;
  uint8_t v;
  if (mtsNodeParse(l, &r)) mtmRestoreNode(M, &r);
  else if (mtsChParse(l, &kind, &a, &b, &v) && kind == 'X') { if (MtNodeRec* n = nodeRec(a)) n->ch = v; }
  else if (mtsNodeFlagParse(l, &a, &v)) { if (MtNodeRec* n = nodeRec(a)) n->flags = v; }
  else if (mtsNodeRawParse(l, &a, r.rawShort, r.rawLong)) {
    if (MtNodeRec* n = nodeRec(a)) { memcpy(n->rawShort, r.rawShort, sizeof(r.rawShort)); memcpy(n->rawLong, r.rawLong, sizeof(r.rawLong)); }
  }
}

// Texts go to the file of older ones (NightSignal's) before they leave the memory, once each: the first `upto` in memory.
static void keepTexts(int upto) {
  int due = 0;
  for (int i = 0; i < upto; i++) due += !M->chat[i].kept;
  if (!due || !storage().sdOk()) return;
  Step step("older texts to the card");
  const bool cut = endsOpen(CHAT_OLD_PATH);
  fs::File f = storage().open(CHAT_OLD_PATH, FILE_APPEND);
  if (f && f.size() > CHAT_OLD_MAX) {
    f.close();
    storage().remove(CHAT_OLDER_PATH);
    storage().rename(CHAT_OLD_PATH, CHAT_OLDER_PATH);
    f = storage().open(CHAT_OLD_PATH, FILE_APPEND);
  }
  if (!f) { Serial.println("[NightSignal] older messages: the card did not open the file"); return; }
  size_t want = f.size(), endsAt[MT_CHAT] = {};
  if (cut && want && f.write((const uint8_t*)"\n", 1) == 1) want++;
  for (int i = 0; i < upto; i++) {
    if (M->chat[i].kept) continue;
    bool ok = true;
    for (int k = 0; k < 2 && ok; k++) {
      const int len = k ? mtsChatChLine(&M->chat[i], N->line, MTS_LINE_MAX) : mtsChatLine(&M->chat[i], N->line, MTS_LINE_MAX);
      if (len <= 0) continue;
      ok = putLine(f, len);
      want += (size_t)len + 1;
    }
    if (!ok) break;
    endsAt[i] = want;
  }
  f.close();
  fs::File r = storage().open(CHAT_OLD_PATH, FILE_READ, false);      // only what is whole on the card counts as kept
  const size_t have = r ? r.size() : 0;
  if (r) r.close();
  for (int i = 0; i < upto; i++) if (endsAt[i] && endsAt[i] <= have) M->chat[i].kept = true;
}
// Called before anything that may add a text: the oldest one is about to be pushed out.
static void makeRoom() { if (M->nChat == MT_CHAT && !M->chat[0].kept) keepTexts(M->nChat - CHAT_ROOM); }

static uint32_t textHash(const char* s) { return mtDjb2(s); }
static int fileRead(void* ctx, uint32_t off, uint8_t* buf, int n) {
  fs::File* f = (fs::File*)ctx;
  return f->seek(off) ? (int)f->read(buf, (size_t)n) : -1;
}
// The last texts of the older file, to know which of chat.txt's are in it already.
static void loadSeen() {
  static const int SEEN = 40;
  N->seen = (Seen*)malloc(sizeof(Seen) * SEEN);
  N->nSeen = 0;
  fs::File f = openRead(CHAT_OLD_PATH);
  if (f && N->seen) {
    Older* o = (Older*)malloc(sizeof(Older));
    const OlderFile file = {(uint32_t)f.size(), fileRead, nullptr, &f};
    f.seek(o ? olderTailStart(o, &file, SEEN) : file.size);
    free(o);
    bool more = true;
    while (more && N->nSeen < SEEN) {
      readLine(f, N->line, sizeof(N->line), &more);
      if (mtsChatParse(N->line, &N->chat)) N->seen[N->nSeen++] = {N->chat.from, N->chat.id, textHash(N->chat.text)};
    }
  }
  if (f) f.close();
}
static void chatLine(const char* l) {
  char kind;
  uint32_t a, b;
  uint8_t cn;
  if (mtsChatParse(l, &N->chat)) {
    N->chat.kept = false;
    for (int i = 0; i < N->nSeen; i++) N->chat.kept |= N->seen[i].from == N->chat.from && N->seen[i].id == N->chat.id && N->seen[i].hash == textHash(N->chat.text);
    makeRoom();                                     // (NightSignal may have left more than 16 in the file)
    mtmRestoreChat(M, &N->chat);
  } else if (mtsChParse(l, &kind, &a, &b, &cn) && kind == 'Y') {
    for (int i = M->nChat - 1; i >= 0; i--) if (M->chat[i].from == a && M->chat[i].id == b) { M->chat[i].ch = cn; break; }
  } else {
    uint8_t raw[MT_DATA_PAYLOAD_MAX];
    int rl = 0;
    if (!mtsChatRawParse(l, &a, &b, raw, sizeof(raw), &rl)) return;
    for (int i = M->nChat - 1; i >= 0; i--) if (M->chat[i].from == a && M->chat[i].id == b) { mtmChatRaw(M, &M->chat[i], raw, rl); break; }
  }
}

static bool saveNodes() {
  Step step("nodes to the card");
  fs::File f = beginFile(NODES_PATH);
  if (!f) return false;
  int idx[MT_NODES];
  const int n = mtmNodesToKeep(M, idx, MT_NODES);
  bool ok = true;
  for (int at = 0; at < n && ok; at++) {
    const MtNodeRec* r = &M->nodes[idx[at]];
    if (mtsNodeLine(r, N->line, MTS_LINE_MAX) <= 0) continue;
    ok = putLine(f, (int)strlen(N->line));
    int x;                                          // its channel (2-7), its names as they came, its marks: a line each
    if (ok && (x = mtsNodeChLine(r, N->line, MTS_LINE_MAX)) > 0) ok = putLine(f, x);
    if (ok && (x = mtsNodeRawLine(r, N->line, MTS_LINE_MAX)) > 0) ok = putLine(f, x);
    if (ok && (x = mtsNodeFlagLine(r, N->line, MTS_LINE_MAX)) > 0) ok = putLine(f, x);
  }
  // NightSignal lists 64 nodes and this module 40: those there is no room for here stay in the file as they are.
  fs::File old = storage().exists(NODES_PATH) ? storage().open(NODES_PATH, FILE_READ, false) : fs::File();
  bool more = old;
  if (!old && storage().exists(NODES_PATH)) ok = false;   // (there, but it did not open: nothing is replaced then)
  uint32_t carried = 0;                             // the node whose lines are being carried over (0: none)
  for (int total = n; ok && more;) {
    readLine(old, N->line, sizeof(N->line), &more);
    MtNodeRec r;
    char kind;
    uint32_t a, b;
    uint8_t v;
    if (mtsNodeParse(N->line, &r)) {
      carried = r.num != M->myNum && !mtmNode(M, r.num) && total < NODES_FILE ? r.num : 0;
      total += carried != 0;
      a = r.num;
    } else if (!(mtsChParse(N->line, &kind, &a, &b, &v) && kind == 'X') && !mtsNodeFlagParse(N->line, &a, &v) &&
               !mtsNodeRawParse(N->line, &a, r.rawShort, r.rawLong)) continue;
    if (carried && a == carried) ok = putLine(f, (int)strlen(N->line));
  }
  if (old) old.close();
  return finishFile(f, NODES_PATH, ok);
}
static bool saveChat() {
  Step step("chat to the card");
  fs::File f = beginFile(CHAT_PATH);
  if (!f) return false;
  bool ok = true;
  for (int i = 0; i < M->nChat && ok; i++) {
    int x = mtsChatLine(&M->chat[i], N->line, MTS_LINE_MAX);
    if (x <= 0) continue;
    ok = putLine(f, x);
    if (ok && (x = mtsChatChLine(&M->chat[i], N->line, MTS_LINE_MAX)) > 0) ok = putLine(f, x);
    if (ok && (x = mtsChatRawLine(M, &M->chat[i], N->line, MTS_LINE_MAX)) > 0) ok = putLine(f, x);
  }
  return finishFile(f, CHAT_PATH, ok);
}
static void saveStore() {
  N->storeSaved = M->storeGen;
  N->storeSaveMs = millis();
  const bool a = saveNodes(), b = saveChat();
  if (!a || !b) Serial.println("[NightSignal] node list and messages NOT all written: the old files are kept");
}

// ------------------------------------------------------------------ the radio
static void startRadio() {
  N->radioTryMs = millis();
  meshradio::begin(N->plan, N->app.rxBoost);
}
static void airtime(int bytes, bool tx) { mtmAirtime(M, millis(), mtFrameAirMs(bytes, N->plan.sf, N->plan.bwKhz, N->plan.cr), tx); }

static void onFrame(int n, int rssi, float snr) {
  const uint32_t now = millis();
  makeRoom();
  const MtRx r = mtmOnFrame(M, N->frame, n, rssi, snr, now, unixNow());
  if (r != MTR_TEXT || M->nChat == 0) return;
  MtChat* c = &M->chat[M->nChat - 1];
  c->unread = true;                                 // until its conversation is drawn
  N->chatDue = true;
  N->chatMs = now;
  const MtNodeRec* from = mtmNode(M, c->from);
  if ((c->to == MT_BROADCAST && c->ch < MT_CHANNELS && M->chans.ch[c->ch].muted) || (from && (from->flags & MT_NF_MUTED))) return;
  News w = {c->to != MT_BROADCAST, c->bell, c->ch, c->from, 0};
  w.level = meshsound::level(w.priv, w.bell);
  if (N->newsDue) {                                 // two before the sound is due: the newest is named, and the louder one is heard
    w.bell |= N->news.bell;
    if (N->news.level > w.level) w.level = N->news.level;
  }
  N->news = w;
  N->newsDue = true;
  N->newsMs = now;
}
bool takeNews(News* out) {                          // after the acknowledgement, which goes within 0.2 s (a busy channel: 3 s at most)
  if (!N->newsDue || (mtmAckWaitMs(M, millis()) >= 0 && millis() - N->newsMs < 3000)) return false;
  N->newsDue = false;
  *out = N->news;
  return true;
}

// A chip that had to be brought up anew. With the battery: a supply that sags while sending is one thing that does this to it.
static __attribute__((noinline)) void logRadio() {
  if (const char* n = meshradio::takeNote()) logLine("%s (battery %d%%)", n, boardBattery());
}

// NightSignal's loop for the radio (src/meshapp.cpp, poll), without its own Mesh.
static void radioLoop(bool waitForAck) {
  logRadio();
  if (!meshradio::up()) {                           // tried again every 30 s, a step a loop
    if (meshradio::bringing()) meshradio::bring();
    else if (millis() - N->radioTryMs >= 30000) startRadio();
    if (!meshradio::up()) return;
  }
  for (int guard = 0; guard < 4; guard++) {
    int rssi = 0;
    float snr = 0;
    const int n = meshradio::receive(N->frame, sizeof(N->frame), &rssi, &snr);
    if (n == 0) break;
    if (n < 0) continue;
    airtime(n, false);
    onFrame(n, rssi, snr);
  }
  // An acknowledgement goes within a few slots: waited for here, so that nothing else (card, screen) comes between.
  if (waitForAck && !meshradio::busy()) {           // (not while another tool is on the screen: it would stand still)
    const int w = mtmAckWaitMs(M, millis());
    if (w > 0 && w <= 250) delay((uint32_t)w);
  }
  const uint32_t now = millis();
  if (meshradio::busy() || !meshradio::up()) return;   // (it may have been let go just now: meshradio.cpp, lost)
  const bool gap = N->sentAny && now - N->lastSendMs < MT_GAP_MS && !mtmAckDue(M, now);   // 2.5 s between two packets, not before an ack
  const bool due = !gap && meshradio::dutyAllows(255, false) && mtmTxDue(M, now);
  N->lbt.maxMs = N->preset == MT_PRESET_LONG_FAST ? 0 : mtFrameAirMs(255, N->plan.sf, N->plan.bwKhz, N->plan.cr) + 300;
  N->lbt.backoffMs = due ? 1 + (esp_random() % 8u) * mtSlotMs(N->plan.sf, N->plan.bwKhz) : 0;
  const bool hold = mlLbtHold(&N->lbt, due, due && meshradio::channelBusy(!mlLbtBacking(&N->lbt, now)), now);
  if (gap || hold || !meshradio::up() || !meshradio::dutyAllows(255, false)) return;
  M->quiet = meshradio::dutyLimited() && !meshradio::dutyAllows(60, true);   // half the hour's share used: only what was asked for
  const int len = mtmNextTx(M, now, unixNow(), N->frame, sizeof(N->frame));   // (also when nothing is due: its bookkeeping)
  if (len > 0) logTiming();                         // the packet before, if just over: its line before this one starts
  logEvents();                                      // now: a frame's timing is the next send's
  if (len <= 0) return;
  mlLbtSent(&N->lbt);
  meshradio::send(N->frame, len);
  airtime(len, true);
  N->lastSendMs = now;
  N->sentAny = true;
}

bool sendText(const char* text, uint32_t to, uint8_t ch, uint32_t replyId, bool emoji, const char** why) {
  if (!meshradio::up()) { *why = "the radio is not on"; return false; }
  makeRoom();
  const bool ok = replyId ? mtmSendReply(M, text, to, replyId, emoji, millis(), unixNow(), ch) : mtmSendText(M, text, to, millis(), unixNow(), ch);
  if (!ok) *why = "wait: four messages still going out";
  else { N->chatDue = true; N->chatMs = millis(); }
  return ok;
}

// ------------------------------------------------------------------ on, off, and once a loop
static void feedReadings() {
  MtDeviceStats st;
  memset(&st, 0, sizeof(st));
  const int pct = boardBattery();
  st.battery = pct < 0 ? 0 : (uint32_t)pct;
  st.uptimeS = millis() / 1000;
  mtmTeleReadings(M, pct >= 0 ? &st : nullptr, nullptr);
}

void printStatus(const char* when) {
  Serial.printf("[NightSignal] %s: heap %u free, %u lowest since power-on, %u largest block; stack %u spare; radio %s; %d nodes, %lu heard, %lu sent\n", when,
                (unsigned)ESP.getFreeHeap(), (unsigned)ESP.getMinFreeHeap(), (unsigned)ESP.getMaxAllocHeap(), (unsigned)uxTaskGetStackHighWaterMark(nullptr),
                meshradio::up() ? "on" : meshradio::why(), M ? M->nNodes : 0, M ? (unsigned long)M->heardFrames : 0ul, M ? (unsigned long)M->sentFrames : 0ul);
}

bool start(const char** why) {
  // The card is needed: the key's copy is on it, and a new key made without looking there would make every node that
  // knows the old one refuse this one.
  storage().ensureMounted();
  if (!storage().sdOk()) { *why = "needs the SD card"; return false; }
  N = new (std::nothrow) Node();
  M = (MtMesh*)malloc(sizeof(MtMesh));
  if (!N || !M || !mtWorkBegin()) {
    *why = "not enough memory";
    mtWorkEnd();
    free(M);
    delete N;
    M = nullptr;
    N = nullptr;
    return false;
  }
  memset((void*)M, 0, sizeof(*M));                  // (stop() may come before the first step fills it)
  N->myNum = ownNum();
  mtShortName(N->myNum, N->shortName);
  snprintf(N->longName, sizeof(N->longName), "NightGlass %s", N->shortName);   // (NightSignal's default: the same node, the same name)
  return true;
}

enum { S_CONF, S_KEY, S_NODES, S_OLDER, S_CHAT, S_KEYS, S_GPS, S_RADIO, S_RADIO_UP, S_LISTEN, S_COUNT };
const char* stepName() {
  static const char* const NAMES[S_COUNT] = {"settings", "own key", "node list", "older messages", "messages", "node keys", "GPS port", "radio init", "radio init", "listening"};
  return N && N->step < S_COUNT ? NAMES[N->step] : "running";
}
Start startStep() {
  switch (N->step) {
    case S_CONF:
      mtsAppDefaults(&N->app);
      mtmInit(M, N->myNum, N->longName, N->shortName, millis(), esp_random());
      eachLine(CONF_PATH, confLine);
      loadChannels();
      eachLine(APP_PATH, [](const char* l) { mtsAppLine(l, &N->app); });
      snprintf(M->me.longName, sizeof(M->me.longName), "%s", N->longName);
      snprintf(M->me.shortName, sizeof(M->me.shortName), "%s", N->shortName);
      if (N->hops) M->hops = N->hops;
      if (N->niSecs) M->nodeinfoEveryMs = N->niSecs * 1000u;
      if (N->posSecs) M->posEveryMs = N->posSecs * 1000u;
      M->okToMqtt = N->okToMqtt;
      M->app = N->app;
      M->me.unmsg = N->app.unmessageable;
      mtmShareFix(M, N->sharePos, millis());
      makePlan();
      logLine("=== " NS_NAME " " NS_VERSION " on, node !%08lx, hop limit %u, %s %s", (unsigned long)N->myNum, (unsigned)M->hops, mtRegion(N->region)->name, presetName());
      break;
    case S_KEY: {
      uint8_t priv[32];
      N->key = ownKey(priv);
      if (N->key) applyKey(priv, "kept");
      memset(priv, 0, sizeof(priv));
      break;
    }
    case S_NODES: if (!someLines(NODES_PATH, nodeLine)) return Start::MORE; break;
    case S_OLDER: loadSeen(); break;
    case S_CHAT:
      if (!someLines(CHAT_PATH, chatLine)) return Start::MORE;
      free(N->seen);
      N->seen = nullptr;
      break;
    case S_KEYS: if (N->key && !loadPeerKeys()) return Start::MORE; break;
    case S_GPS:
      logNow("start: GPS port %s", N->gpsHeld ? "left to another tool" : "opened");
      if (!N->gpsHeld) N->gps.begin();
      break;
    case S_RADIO:
      logNow("start: radio init");
      N->damagedSeen = meshradio::damaged();        // (they count on over a pause of the node)
      N->scansSeen = meshradio::scans();
      N->scansBusySeen = meshradio::scansBusy();
      startRadio();
      break;
    case S_RADIO_UP: {
      const meshradio::Bring b = meshradio::bring();
      if (b == meshradio::Bring::MORE) return Start::MORE;
      if (b == meshradio::Bring::UP) logNow("start: radio up");
      else logNow("start: radio off: %s", meshradio::why());
      break;
    }
    case S_LISTEN: {
      const uint32_t now = millis();
      N->storeSaved = M->storeGen;
      N->storeSaveMs = N->keysSaveMs = N->cardQuietMs = now;
      feedReadings();
      mtmTeleSend(M, N->teleDev, N->teleEnv, (N->teleMin ? N->teleMin : 60) * 60u, now);
      mtmSetRelay(M, N->relay);
      if (!mtmSetSigning(M, N->sign)) Serial.printf("[NightSignal] signing left off: not enough memory (%u bytes needed)\n", (unsigned)ed25519WorkBytes());
      N->ready = true;
      N->loopLastMs = N->stretchFrom = now;
      N->step++;
      logNow("start: %s as node !%08lx, %s %s, %d channels, %d nodes and %d messages from the card", meshradio::up() ? "listening" : "on without a radio",
             (unsigned long)N->myNum, mtRegion(N->region)->name, presetName(), mtChCount(&M->chans), M->nNodes, M->nChat);
      return Start::READY;
    }
    default: return Start::READY;
  }
  N->step++;
  return Start::MORE;
}

void stop() {
  if (!N) return;
  meshradio::end();                                 // first: nothing is sent while the card is written
  if (N->ready) {                                   // (a node still on its way up has read only part of its files: it writes none)
    // Somebody waits for the tool or the menu. The texts first: they are what cannot be had again.
    N->stopping = true;
    N->stopFrom = millis();
    const bool store = M->storeGen != N->storeSaved || N->chatDue;
    if (store) saveChat();
    if (store) saveNodes();
    if (M->keysLearned != N->keysSaved) savePeerKeys();
    if (late()) logLine("the card is slow: not everything was saved (%lu ms)", (unsigned long)(millis() - N->stopFrom));
    logEvents();
    logTiming();
    logLine(NS_NAME " off");
    logFlush(true);
  }
  if (N->file) N->file.close();
  free(N->seen);
  N->gps.end();
  mtmSetSigning(M, false);
  memset(M->priv, 0, sizeof(M->priv));
  free(M);
  delete N;
  M = nullptr;
  N = nullptr;
  mtWorkEnd();
}

// The serial port of the GPS is one that other tools open too (wardriving, UART shell, GPS diagnostics). The clock runs on.
void gpsHold(bool on) {
  if (!N || N->gpsHeld == on) return;
  N->gpsHeld = on;
  if (on) N->gps.end(); else if (N->ready) N->gps.begin();   // (on the way up: its step looks at gpsHeld)
}

void poll(bool waitForAck) {
  pollGps();
  radioLoop(waitForAck);
  const uint32_t now = millis();
  loopLook();
  logEvents();
  logTiming();
  logFlush(false);
  // Nothing is written to the card while a text waits for its acknowledgement, a packet is due or the radio is sending;
  // after 10 minutes of that it is written all the same, but never just before a try (cardHold).
  const bool noAck = !meshradio::busy() && mtmAckWaitMs(M, now) < 0, quiet = noAck && !mtmTxDue(M, now) && !mtmTextWaits(M, true);
  if (quiet || !meshradio::up()) N->cardQuietMs = now;
  const bool cardOk = !cardHold() && (quiet || !meshradio::up() || (noAck && now - N->cardQuietMs >= 600000));
  if (cardOk && M->keysLearned != N->keysSaved && now - N->keysSaveMs >= 15000) { N->keysSaveMs = now; savePeerKeys(); }
  if (cardOk && M->storeGen != N->storeSaved && now - N->storeSaveMs >= STORE_EVERY_MS) saveStore();
  // The device may be switched off at any time: a text is on the card a few seconds after it came or went.
  if (cardOk && N->chatDue && now - N->chatMs >= 2000) { N->chatDue = false; saveChat(); }
  // Many texts in those 5 minutes: the older ones to the card before they are pushed out, and both files together.
  if (cardOk && M->nChat >= MT_CHAT - 4 && now - N->oldMs >= 2000) {
    int due = 0;
    for (int i = 0; i < M->nChat - CHAT_ROOM; i++) due += !M->chat[i].kept;
    if (due >= 4) { N->oldMs = now; keepTexts(M->nChat - CHAT_ROOM); saveChat(); }
  }
  if (N->keysDue) N->keysDue = !loadPeerKeys();
  if (N->keyPending && ((meshradio::up() && !meshradio::busy()) || now - N->keyPendingMs >= 10000)) {   // the first key
    N->keyPending = false;
    uint8_t priv[32];
    makeKey(priv);
    Preferences nv;
    bool kept = nv.begin("ngmt", false);
    if (kept) { kept = nv.putBytes("priv", priv, 32) == 32; nv.end(); }
    kept = writeKeyFile(priv) || kept;
    if (kept) { applyKey(priv, "made"); N->keysDue = true; }
    else snprintf(N->pkiNote, sizeof(N->pkiNote), "off: key not saved");
    memset(priv, 0, sizeof(priv));
  }
  mtmTick(M, now);
  if (now - N->readingsMs >= 10000) { N->readingsMs = now; feedReadings(); }
  if (N->sharePos && now - N->fixMs >= 5000) {
    N->fixMs = now;
    TinyGPSPlus& g = N->gps.raw();
    const bool fix = g.location.isValid() && g.location.age() < (N->gpsHeld ? 600000u : 10000u);   // (held: the last place, for 10 minutes)
    if (N->app.fixedPos) mtmSetFix(M, true, N->app.latI / 1e7, N->app.lonI / 1e7, (int)N->app.alt);
    else mtmSetFix(M, fix, fix ? g.location.lat() : 0, fix ? g.location.lng() : 0, fix ? (int)g.altitude.meters() : 0);
  }
}

}  // namespace meshnode
}  // namespace evil
#endif  // EVIL_LITE
