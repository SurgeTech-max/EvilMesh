#include "meshservice.h"

#ifndef EVIL_LITE
#include <Arduino.h>
#include <WiFi.h>
#include <esp_system.h>

#include "../../../core/board.h"
#include "../../../core/module.h"
#include "../../../core/storage.h"
#include "meshnode.h"
#include "meshradio.h"
#include "meshtastic.h"

namespace evil {
namespace meshservice {

// Counted, not measured (docs/NIGHTSIGNAL_MODULE.md): the node takes about 40 KB, 28.1 of them in one piece.
static const uint32_t NODE_COST = 41 * 1024, NODE_BLOCK = 29 * 1024;
static const uint32_t LEAVE_FREE = 23 * 1024;       // free after a start from the menu, or it is not started
static const uint32_t TOO_LOW = 16 * 1024;          // less than this free while another tool runs: the node gives way
static const uint32_t RADIO_TOOL = 48 * 1024;       // what a WiFi or BLE tool takes when its radio is still off
static const size_t STACK_SPARE = 4608;             // the node's own depth is 3.3 KB at most

static bool s_viewing = false, s_inPump = false, s_starting = false;
static int s_tools = 0;                             // tools open now (one started by another counts)
static const char* s_blocked = nullptr;
static uint32_t s_checkMs = 0, s_tryMs = 0, s_bannerMs = 0;
static char s_banner[40] = "";
static bool s_bannerSeen = false;
static TaskHandle_t s_task = nullptr;

// A start that ends in a crash must not repeat at every power-on: the mark survives a reset and is taken away once the
// node has run for a while.
static RTC_NOINIT_ATTR uint32_t s_mark;
static const uint32_t MARK = 0x4e535654u;
static uint32_t s_markMs = 0;

static bool wanted() { return storage().cfgInt("mesh_service", 1) != 0; }
bool running() { return meshnode::mesh() != nullptr; }

// Which texts were not read yet: the card does not keep that, and the node must be able to go and come back without losing it.
static struct { uint32_t from, id; } s_unread[MT_CHAT];
static int s_nUnread = 0;

static bool startNode(const char* when, const char** why) {
  if (!meshnode::start(why)) { Serial.printf("[NightSignal] not started: %s\n", *why); return false; }
  MtMesh* m = meshnode::mesh();
  for (int i = 0; i < m->nChat; i++)
    for (int k = 0; k < s_nUnread; k++) if (m->chat[i].from == s_unread[k].from && m->chat[i].id == s_unread[k].id) m->chat[i].unread = true;
  s_nUnread = 0;
  meshnode::printStatus(when);
  return true;
}
static void stopNode(const char* why) {
  Serial.printf("[NightSignal] stopped: %s\n", why);
  const MtMesh* m = meshnode::mesh();
  s_nUnread = 0;
  for (int i = 0; i < m->nChat; i++) if (m->chat[i].unread) s_unread[s_nUnread++] = {m->chat[i].from, m->chat[i].id};
  meshnode::stop();
}

void begin() {
  s_task = xTaskGetCurrentTaskHandle();
  const esp_reset_reason_t r = esp_reset_reason();
  const bool crashed = s_mark == MARK && (r == ESP_RST_PANIC || r == ESP_RST_INT_WDT || r == ESP_RST_TASK_WDT || r == ESP_RST_WDT);
  s_mark = 0;
  if (crashed) { s_blocked = "it crashed at start: restart once more"; Serial.println("[NightSignal] not started: the last start ended in a crash"); return; }
  if (!(board().caps & CAP_LORA) || !wanted() || !storage().sdOk() || !meshnode::haveKey()) return;
  s_mark = MARK;
  s_starting = true;
  s_markMs = millis();
  const char* why = "";
  startNode("power-on", &why);
}

static void news() {
  meshnode::News w;
  if (s_viewing || !meshnode::takeNews(&w)) return;
  boardBeep(w.bell ? 2700 : 1900, w.bell ? 700 : 100);
  char nm[40];
  mtmNodeName(meshnode::mesh(), w.from, nm, sizeof(nm));
  snprintf(s_banner, sizeof(s_banner), "NightSignal: new from %.16s", nm);
  s_bannerSeen = false;                             // (its seconds count from when it is first seen)
}

static void onceASecond() {
  if (s_starting && millis() - s_markMs >= 20000) { s_mark = 0; s_starting = false; }
  if (s_viewing) return;
  if (running()) {
    if (!wanted()) stopNode("switched off in Settings");
    else if (ESP.getFreeHeap() < TOO_LOW) {
      stopNode("memory is short");
      s_tryMs = millis();
      snprintf(s_banner, sizeof(s_banner), "NightSignal paused: memory is short");
      s_bannerSeen = false;
    }
    return;
  }
  // Back again at the menu, when there is room for it.
  if (s_tools || s_blocked || millis() - s_tryMs < 5000 || !(board().caps & CAP_LORA) || !wanted()) return;
  s_tryMs = millis();
  if (!storage().sdOk() || ESP.getFreeHeap() < NODE_COST + LEAVE_FREE || ESP.getMaxAllocHeap() < NODE_BLOCK || !meshnode::haveKey()) return;
  const char* why = "";
  startNode("back", &why);
}

void pump() {
  if (s_inPump) return;
  s_inPump = true;
  if (running()) { meshnode::poll(s_viewing); news(); }
  if (millis() - s_checkMs >= 1000) { s_checkMs = millis(); onceASecond(); }
  s_inPump = false;
}

// Tools that wait in loops of their own ask the keyboard there, so the node gets its turn too: on the main task only, and
// only if the stack has room below the tool.
void pumpFromInput() {
  if (!running() || s_inPump || s_viewing || xTaskGetCurrentTaskHandle() != s_task) return;
  uint8_t here;
  if ((size_t)(&here - (uint8_t*)pxTaskGetStackStart(nullptr)) < STACK_SPARE) return;
  s_inPump = true;
  meshnode::poll(false);
  news();
  s_inPump = false;
}

bool toolStarts(const char* name, uint32_t caps, uint16_t budgetK) {
  s_tools++;
  if (!running() || !strcmp(name, NS_NAME)) return false;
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
void toolEnds() {
  if (s_tools > 0) s_tools--;
  if (s_tools) return;
  if (running()) meshnode::gpsHold(false);
  else s_tryMs = millis() - 5000;
}
void gpsHold(bool on) { if (running() && !s_tools) meshnode::gpsHold(on); }

void blockUntilRestart(const char* why) {
  s_blocked = why;
  if (running()) stopNode(why);
}

bool openScreen(const char** why) {
  if (s_blocked && !running()) { *why = s_blocked; return false; }
  if (!running()) {
    if (ESP.getFreeHeap() < NODE_COST + TOO_LOW) { *why = "not enough memory (stop the portal?)"; return false; }
    if (!startNode("open", why)) return false;
  } else {
    meshnode::gpsHold(false);
    meshnode::printStatus("open");
  }
  s_viewing = true;
  s_banner[0] = 0;
  return true;
}
void closeScreen() {
  s_viewing = false;
  if (running() && !wanted()) stopNode("closed; the background service is off");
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

}  // namespace meshservice
}  // namespace evil
#endif  // EVIL_LITE
