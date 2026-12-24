#include "meshservice.h"

#ifndef EVIL_LITE
#include <Arduino.h>
#include <WiFi.h>
#include <esp_system.h>
#include <esp_timer.h>

#include "../../../core/board.h"
#include "../../../core/module.h"
#include "../../../core/storage.h"
#include "meshnode.h"
#include "meshradio.h"
#include "meshsound.h"
#include "meshtastic.h"

namespace evil {
namespace meshservice {

// Counted, not measured (docs/NIGHTSIGNAL_MODULE.md): the node takes about 40 KB, 28.3 of them in one piece.
static const uint32_t NODE_COST = 41 * 1024, NODE_BLOCK = 29 * 1024;
static const uint32_t LEAVE_FREE = 23 * 1024;       // free after a start from the menu, or it is not started
static const uint32_t TOO_LOW = 16 * 1024;          // less than this free while another tool runs: the node gives way
static const uint32_t RADIO_TOOL = 48 * 1024;       // what a WiFi or BLE tool takes when its radio is still off
// What a turn of the node may need below its caller, read from the firmware (docs, "Stack"): 5.5 KB at worst, with the card's
// driver under a key looked up for an acknowledgement; and room for an interrupt.
static const ptrdiff_t STACK_SPARE = 5888;

// The start's budgets. It goes in steps, one a loop; each is short by itself (meshnode::startStep, meshradio::bring).
static const uint32_t STEP_MS = 700;                // one step longer than this (a card may take 500 ms for a write): given up
static const uint32_t UP_WITHIN_MS = 12000;         // all of it, counted in the loops it had (a tool that keeps the CPU does not count)
static const uint32_t TURN_MS = 4000;               // one turn of the running node, saving to the card included: longer, and it is stopped
static const uint32_t STALL_MS = 10000;             // the guard: a turn that is still not over by then ends in a restart without the node

static bool s_viewing = false, s_inPump = false, s_fresh = false;
static bool s_off = false;                          // its radio did not come up: in the background it stays off until a restart
static bool s_going = false;                        // on its way up
static uint32_t s_goneMs = 0, s_lastMs = 0;
static const char* s_when = "";
static char s_blockedText[64];
static int s_tools = 0;                             // tools open now (one started by another counts)
static const char* s_blocked = nullptr;
static uint32_t s_checkMs = 0, s_tryMs = 0, s_bannerMs = 0;
static char s_banner[40] = "";
static bool s_bannerSeen = false, s_bannerMuted = false;
static TaskHandle_t s_task = nullptr;

// A start that ends in a crash must not repeat at every power-on: the mark survives a reset and is taken away once the
// node has run for a while.
static RTC_NOINIT_ATTR uint32_t s_mark;
static const uint32_t MARK = 0x4e535654u;
static uint32_t s_markMs = 0;

// The main loop has no watchdog (core/module.h), so a wait that never ends would freeze the device for good, and nothing can
// take the CPU out of such a wait but a restart. So: a timer runs while the node has its turn, and only then. If it ends,
// the device restarts, and the marks that survive it say that the node stays off this time, and what it was doing.
static RTC_NOINIT_ATTR uint32_t s_stall;
static RTC_NOINIT_ATTR char s_doing[24];
static const uint32_t STALL = 0x4e53a11eu;
static esp_timer_handle_t s_timer = nullptr;
static int s_guards = 0;
static void stalled(void*) {                        // (on the timer's own task: the main one is stuck)
  s_stall = STALL;
  esp_system_abort("NightSignal kept the main loop waiting: restarting without it");
}
// It covers everything the service does on the main loop, also what a tool's start or end makes it do. One inside another
// counts from the first: the whole of it has STALL_MS.
struct Guard {
  char was[sizeof(s_doing)];
  explicit Guard(const char* doing) {
    memcpy(was, s_doing, sizeof(was));
    snprintf(s_doing, sizeof(s_doing), "%s", doing);
    if (s_guards++ == 0 && s_timer) esp_timer_start_once(s_timer, (uint64_t)STALL_MS * 1000);
  }
  ~Guard() {
    if (--s_guards > 0) memcpy(s_doing, was, sizeof(was));   // (after the outermost its name stays: a crash later tells of it)
    else if (s_timer) esp_timer_stop(s_timer);
  }
};

static bool logsTools();
static bool wanted() { return storage().cfgInt("mesh_service", 1) != 0; }
bool running() { return meshnode::mesh() != nullptr; }
bool on() { return meshnode::on(); }

// Which texts were not read yet: the card does not keep that, and the node must be able to go and come back without losing it.
static struct { uint32_t from, id; } s_unread[MT_CHAT];
static int s_nUnread = 0;
// And which nodes know a text sent again under a new packet id (MtNodeRec.again): the core has that in memory only, and learns
// it anew only from what such a node sends. Without this, texts would not get past a second relay after every pause.
static uint32_t s_again[MT_NODES];
static int s_nAgain = 0;
// And when the nodes of private conversations were last heard (millis() runs on over a pause).
static MtAirSeen s_heard[MT_AIR_SEEN];
static int s_nHeard = 0;
static void keepHeard(const MtMesh* m) {
  s_nHeard = 0;
  for (int i = m->nChat - 1; i >= 0 && s_nHeard < MT_AIR_SEEN; i--) {
    const MtChat& c = m->chat[i];
    const uint32_t who = c.from == m->myNum ? c.to : c.from, now = millis();
    uint32_t secs;
    bool have = c.to == MT_BROADCAST, mqtt;
    for (int k = 0; k < s_nHeard; k++) have |= s_heard[k].num == who;
    if (!have && mtmLastHeard(m, who, now, 0, &secs, &mqtt)) s_heard[s_nHeard++] = {who, now - secs * 1000, 0, mqtt};
  }
}

// Only takes the memory; pump() does the rest.
static bool startNode(const char* when, const char** why) {
  Guard g("start");
  meshnode::logNow("start: %s, version " NS_VERSION ", %u KB free", when, (unsigned)(ESP.getFreeHeap() / 1024));
  if (!meshnode::start(why)) { meshnode::logNow("not started: %s", *why); return false; }
  s_when = when;
  s_going = true;
  s_goneMs = 0;
  s_lastMs = millis();
  return true;
}
static void stopNode(const char* why) {
  const uint32_t t0 = millis();
  Guard g("stop: radio");
  if (const MtMesh* m = meshnode::mesh()) {         // (on its way up: the marks are still kept from the last time)
    s_nUnread = 0;
    s_nAgain = 0;
    keepHeard(m);
    for (int i = 0; i < m->nNodes; i++) if (m->nodes[i].again) s_again[s_nAgain++] = m->nodes[i].num;
    for (int i = 0; i < m->nChat; i++) if (m->chat[i].unread) s_unread[s_nUnread++] = {m->chat[i].from, m->chat[i].id};
  }
  s_going = false;
  meshradio::end();
  const uint32_t t1 = millis();
  { Guard g2("stop: card, GPS"); meshnode::stop(); }
  meshnode::logNow("stopped: %s (radio %lu ms, card %lu ms)", why, (unsigned long)(t1 - t0), (unsigned long)(millis() - t1));
}
// It took too long: off until a restart, like after a crash. The menu and the other tools go on.
static void giveUp(const char* what, uint32_t ms) {
  snprintf(s_blockedText, sizeof(s_blockedText), "off until a restart: %s took %lu ms", what, (unsigned long)ms);
  s_blocked = s_blockedText;
  stopNode(s_blocked);
  meshnode::logNow("not started: %s", s_blocked);
  s_mark = 0;
  s_fresh = false;
}

static void started() {
  s_going = false;
  MtMesh* m = meshnode::mesh();
  for (int i = 0; i < m->nChat; i++)
    for (int k = 0; k < s_nUnread; k++) if (m->chat[i].from == s_unread[k].from && m->chat[i].id == s_unread[k].id) m->chat[i].unread = true;
  s_nUnread = 0;
  for (int i = 0; i < m->nNodes; i++)
    for (int k = 0; k < s_nAgain; k++) if (m->nodes[i].num == s_again[k]) m->nodes[i].again = true;
  for (int k = 0; k < s_nHeard; k++) m->airSeen[k] = s_heard[k];
  meshnode::printStatus(s_when);
  if (meshradio::up()) { s_off = false; return; }
  s_off = true;
  if (s_viewing) return;                            // (the screens show the messages, and why there is no radio)
  meshnode::logNow("not started: %s; off until a restart, or opened from the menu", meshradio::why());
  stopNode(meshradio::why());
  s_mark = 0;
  s_fresh = false;
}
static void goOn() {                                // one step of the start
  const uint32_t t0 = millis(), gap = t0 - s_lastMs;
  const char* const what = meshnode::stepName();
  s_goneMs += gap < 250 ? gap : 250;
  Guard g(what);
  const bool up = meshnode::startStep() == meshnode::Start::READY;
  const uint32_t took = millis() - t0;
  s_lastMs = millis();
  s_goneMs += took;
  if (took > STEP_MS) giveUp(what, took);
  else if (up) started();
  else if (s_goneMs > UP_WITHIN_MS) giveUp("the start", s_goneMs);
}

void begin() {
  s_task = xTaskGetCurrentTaskHandle();
  if (!s_timer) {
    const esp_timer_create_args_t t = {stalled, nullptr, ESP_TIMER_TASK, "nightsignal", true};
    if (esp_timer_create(&t, &s_timer) != ESP_OK) s_timer = nullptr;
  }
  s_inPump = s_off = s_going = false;
  s_guards = 0;
  const esp_reset_reason_t r = esp_reset_reason();
  const bool crash = r == ESP_RST_PANIC || r == ESP_RST_INT_WDT || r == ESP_RST_TASK_WDT || r == ESP_RST_WDT;
  const bool crashed = s_mark == MARK && crash, stall = s_stall == STALL && crash;
  s_mark = s_stall = 0;
  s_doing[sizeof(s_doing) - 1] = 0;
  if (stall) {
    snprintf(s_blockedText, sizeof(s_blockedText), "off until a restart: stuck at %s", s_doing);
    s_blocked = s_blockedText;
    meshnode::logNow("not started: it stopped responding at '%s' last time; off until the next restart", s_doing);
    return;
  }
  if (crashed) { s_blocked = "it crashed at start: restart once more"; meshnode::logNow("not started: the last start ended in a crash (at '%s')", s_doing); return; }
  s_blocked = nullptr;
  if (logsTools() && storage().sdOk()) {             // (what the card's own crash.log cannot tell: this firmware does not write it)
    if (r == ESP_RST_BROWNOUT) meshnode::logNow("the last restart was a BROWNOUT: the supply sagged (battery %d%%)", boardBattery());
    else if (crash) meshnode::logNow("the last restart was a CRASH (reset reason %d), NightSignal's last step: '%s'", (int)r, s_doing);
  }
  Guard g("power-on");
  if (!(board().caps & CAP_LORA) || !wanted() || !storage().sdOk() || !meshnode::haveKey()) return;
  s_mark = MARK;
  s_fresh = true;
  s_markMs = millis();
  const char* why = "";
  startNode("power-on", &why);
}

static void news() {
  Guard g("telling of a message");
  meshnode::News w;
  if (s_viewing || !meshnode::takeNews(&w)) return;
  meshnode::Step step("the beep");
  meshsound::beep(w.level, w.bell);
  char nm[40];
  mtmNodeName(meshnode::mesh(), w.from, nm, sizeof(nm));
  s_bannerMuted = !w.level;
  snprintf(s_banner, sizeof(s_banner), "NightSignal: new from %.*s", s_bannerMuted ? 14 : 16, nm);   // (room for the crossed speaker)
  s_bannerSeen = false;                             // (its seconds count from when it is first seen)
}

static void onceASecond() {
  Guard g("the check");
  if (s_fresh && !s_going && millis() - s_markMs >= 20000) { s_mark = 0; s_fresh = false; }
  if (s_viewing) return;
  if (meshnode::on()) {
    if (!wanted()) stopNode("switched off in Settings");
    else if (ESP.getFreeHeap() < TOO_LOW) {
      stopNode("memory is short");
      s_tryMs = millis();
      snprintf(s_banner, sizeof(s_banner), "NightSignal paused: memory is short");
      s_bannerMuted = false;
      s_bannerSeen = false;
    }
    return;
  }
  // Back again at the menu, when there is room for it.
  if (s_tools || s_blocked || s_off || millis() - s_tryMs < 5000 || !(board().caps & CAP_LORA) || !wanted()) return;
  s_tryMs = millis();
  if (!storage().sdOk() || ESP.getFreeHeap() < NODE_COST + LEAVE_FREE || ESP.getMaxAllocHeap() < NODE_BLOCK || !meshnode::haveKey()) return;
  const char* why = "";
  startNode("back", &why);
}

// Measured from the stack pointer itself, not from a local variable's address: that one need not be on this stack (a sanitizer
// keeps such variables elsewhere). A distance that makes no sense is negative, and means no room, never plenty.
static __attribute__((noinline)) bool roomOnStack() {
  return (uint8_t*)__builtin_frame_address(0) - (uint8_t*)pxTaskGetStackStart(nullptr) >= STACK_SPARE;
}

static void turn(bool waitForAck) {
  const uint32_t t0 = millis();
  {
    Guard g("receiving");
    meshnode::poll(waitForAck);
  }
  const uint32_t took = millis() - t0;
  if (took > TURN_MS) giveUp("a turn", took);
  else news();
}

void pump() {
  meshsound::tick();
  if (s_inPump || !roomOnStack()) return;            // (deep only in a serial command given inside another screen)
  s_inPump = true;
  if (s_going) goOn();
  else if (running()) turn(s_viewing);
  if (millis() - s_checkMs >= 1000) { s_checkMs = millis(); onceASecond(); }
  s_inPump = false;
}

// Tools that wait in loops of their own ask the keyboard there, so the node gets its turn too: on the main task only, and
// only if the stack has room below the tool.
void pumpFromInput() {
  if (xTaskGetCurrentTaskHandle() != s_task) return;
  meshsound::tick();                                // (also when the node has just been stopped)
  if (!running() || s_inPump || s_viewing) return;
  if (!roomOnStack()) return;
  s_inPump = true;
  turn(false);
  s_inPump = false;
}

// What a tool's start and end make the service do stands between the user and the tool: guarded as a whole, and written to
// the card at once, so that after a freeze the log's last line says how far it came: not yet open, open, or closed.
static bool logsTools() { return (board().caps & CAP_LORA) && wanted(); }
static bool makeWay(const char* name, uint32_t caps, uint16_t budgetK) {
  if (!meshnode::on() || !strcmp(name, NS_NAME)) return false;
  uint32_t need = (uint32_t)budgetK * 1024;
  if ((caps & (CAP_WIFI | CAP_BLE)) && WiFi.getMode() == WIFI_MODE_NULL && need < RADIO_TOOL) need = RADIO_TOOL;
  if (ESP.getFreeHeap() < need) {
    Serial.printf("[NightSignal] '%s' needs %u KB, %u free\n", name, (unsigned)(need / 1024), (unsigned)(ESP.getFreeHeap() / 1024));
    stopNode("the tool needs the memory");
    return true;
  }
  meshnode::gpsHold(true);
  return false;
}
bool toolStarts(const char* name, uint32_t caps, uint16_t budgetK) {
  Guard g("a tool opens");
  s_tools++;
  const bool stopped = makeWay(name, caps, budgetK);
  if (logsTools()) meshnode::logNow("tool '%.32s' starts; NightSignal %s; %u KB free, %u in one block", name, meshnode::on() ? "on" : "off",
                                    (unsigned)(ESP.getFreeHeap() / 1024), (unsigned)(ESP.getMaxAllocHeap() / 1024));
  return stopped;
}
void toolOpen() {
  Guard g("a tool is open");
  if (logsTools()) meshnode::logNow("tool is open; %u KB free", (unsigned)(ESP.getFreeHeap() / 1024));
}
void toolEnds() {
  Guard g("a tool ends");
  if (logsTools()) meshnode::logNow("tool ended; %u KB free", (unsigned)(ESP.getFreeHeap() / 1024));
  if (s_tools > 0) s_tools--;
  if (s_tools) return;
  if (meshnode::on()) meshnode::gpsHold(false);
  else s_tryMs = millis() - 5000;
}
void gpsHold(bool on) { Guard g("GPS port"); if (meshnode::on() && !s_tools) meshnode::gpsHold(on); }

void blockUntilRestart(const char* why) {
  s_blocked = why;
  if (meshnode::on()) stopNode(why);
}

bool openScreen(const char** why) {
  if (s_blocked && !meshnode::on()) { *why = s_blocked; return false; }
  Guard g("the screen opens");
  if (!meshnode::on()) {
    if (ESP.getFreeHeap() < NODE_COST + TOO_LOW) { *why = "not enough memory (stop the portal?)"; return false; }
    if (!startNode("open", why)) return false;
  } else {
    meshnode::gpsHold(false);
    if (running()) meshnode::printStatus("open");
  }
  s_viewing = true;
  s_banner[0] = 0;
  return true;
}
void closeScreen() {
  s_viewing = false;
  if (!meshnode::on()) return;
  if (!wanted()) stopNode("closed; the background service is off");
  else if (s_off && !meshradio::up()) stopNode("closed; its radio is off");
}
const char* progress(const char** why) {
  *why = s_blocked ? s_blocked : "it stopped";
  return meshnode::on() ? meshnode::stepName() : nullptr;
}

int unread() {
  const MtMesh* m = meshnode::mesh();
  int n = 0;
  for (int i = 0; m && i < m->nChat; i++) n += m->chat[i].unread;
  return n;
}
bool taskbar(char* out, size_t cap, bool* alert, bool* good) {
  *alert = *good = false;
  if (!(board().caps & CAP_LORA) || !wanted()) return false;
  if (!running() || !meshradio::up()) { *alert = true; snprintf(out, cap, "M:-"); return true; }
  const int n = unread();
  *good = n > 0;
  snprintf(out, cap, "M:%d", n);
  return true;
}
const char* banner() {
  if (!s_banner[0]) return nullptr;
  if (!s_bannerSeen) { s_bannerSeen = true; s_bannerMs = millis(); }
  if (millis() - s_bannerMs >= 5000) { s_banner[0] = 0; return nullptr; }
  return s_banner;
}

bool bannerMuted() { return s_bannerMuted; }

}  // namespace meshservice
}  // namespace evil
#endif  // EVIL_LITE
