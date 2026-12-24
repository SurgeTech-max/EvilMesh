#pragma once
// Remote command protocol for Commander ↔ Agent communication over NightSignal (Meshtastic DMs).
// Shared by both firmware variants. Command messages: "!RC|<CMD>[|<param>]". Result messages:
// "!RR|<CMD>[|N/M|<data>]" or "!RR|<CMD>|<data>". All sent as private (PKI-encrypted) DMs.
#include <cstring>
#include <cstdint>
#include <cstdio>

namespace evil {
namespace rc {

static const char* const CMD_PREFIX = "!RC|";
static const char* const RSP_PREFIX = "!RR|";
static const int PREFIX_LEN = 4;
static const int MAX_PAYLOAD = 200;

enum Cmd : uint8_t {
  CMD_WIFI_SCAN,
  CMD_WIFI_DEAUTH,
  CMD_WIFI_STATUS,
  CMD_BLE_SCAN,
  CMD_BLE_STATUS,
  CMD_STATUS,
  CMD_RESTART,
  CMD_PING,
  CMD_UNKNOWN,
  CMD_COUNT = CMD_UNKNOWN
};

struct CmdInfo {
  const char* name;
  const char* desc;
  bool hasParam;
};

static const CmdInfo kCmds[] = {
  {"WIFI_SCAN",   "Scan for WiFi networks",          false},
  {"WIFI_DEAUTH", "Send deauth frames to BSSID",     true},
  {"WIFI_STATUS", "WiFi state and IP",               false},
  {"BLE_SCAN",    "Scan for BLE devices",            false},
  {"BLE_STATUS",  "BLE state",                       false},
  {"STATUS",      "Battery, heap, uptime, GPS, FW",  false},
  {"RESTART",     "Reboot the Agent",                false},
  {"PING",        "Alive check (returns PONG)",      false},
};

struct Parsed {
  Cmd cmd;
  char param[64];
};

inline bool isCommand(const char* text) { return strncmp(text, CMD_PREFIX, PREFIX_LEN) == 0; }
inline bool isResult(const char* text)  { return strncmp(text, RSP_PREFIX, PREFIX_LEN) == 0; }
inline bool isProtocol(const char* text) { return isCommand(text) || isResult(text); }

inline bool parseCommand(const char* text, Parsed* out) {
  if (!isCommand(text)) return false;
  const char* body = text + PREFIX_LEN;
  const char* pipe = strchr(body, '|');
  char name[32];
  if (pipe) {
    int n = (int)(pipe - body);
    if (n >= (int)sizeof(name)) n = (int)sizeof(name) - 1;
    memcpy(name, body, (size_t)n);
    name[n] = 0;
    snprintf(out->param, sizeof(out->param), "%s", pipe + 1);
  } else {
    snprintf(name, sizeof(name), "%s", body);
    out->param[0] = 0;
  }
  out->cmd = CMD_UNKNOWN;
  for (int i = 0; i < CMD_COUNT; i++) {
    if (strcmp(name, kCmds[i].name) == 0) { out->cmd = (Cmd)i; break; }
  }
  return true;
}

inline int formatCommand(char* buf, int cap, Cmd cmd, const char* param = nullptr) {
  if (param && param[0])
    return snprintf(buf, (size_t)cap, "%s%s|%s", CMD_PREFIX, kCmds[cmd].name, param);
  return snprintf(buf, (size_t)cap, "%s%s", CMD_PREFIX, kCmds[cmd].name);
}

inline int formatResult(char* buf, int cap, const char* cmd, const char* data) {
  return snprintf(buf, (size_t)cap, "%s%s|%s", RSP_PREFIX, cmd, data);
}

inline int formatResultPart(char* buf, int cap, const char* cmd, int part, int total, const char* data) {
  return snprintf(buf, (size_t)cap, "%s%s|%d/%d|%s", RSP_PREFIX, cmd, part, total, data);
}

inline int formatBusy(char* buf, int cap) {
  return snprintf(buf, (size_t)cap, "%sBUSY", RSP_PREFIX);
}

inline int formatUnknown(char* buf, int cap, const char* name) {
  return snprintf(buf, (size_t)cap, "%sUNKNOWN|%s", RSP_PREFIX, name);
}

struct ResultParts {
  static const int MAX_PARTS = 16;
  char parts[MAX_PARTS][MAX_PAYLOAD];
  int count;
};

inline void splitResult(const char* cmd, const char* data, ResultParts* out) {
  out->count = 0;
  int dataLen = (int)strlen(data);
  if (dataLen == 0) {
    formatResult(out->parts[0], MAX_PAYLOAD, cmd, "OK");
    out->count = 1;
    return;
  }
  // header overhead: "!RR|CMD|N/M|" ~ 16-20 bytes; leave room
  int overhead = PREFIX_LEN + (int)strlen(cmd) + 8;
  int chunkSize = MAX_PAYLOAD - overhead;
  if (chunkSize < 20) chunkSize = 20;
  int total = (dataLen + chunkSize - 1) / chunkSize;
  if (total > ResultParts::MAX_PARTS) total = ResultParts::MAX_PARTS;
  if (total <= 1) {
    formatResult(out->parts[0], MAX_PAYLOAD, cmd, data);
    out->count = 1;
    return;
  }
  for (int i = 0; i < total && i < ResultParts::MAX_PARTS; i++) {
    int off = i * chunkSize;
    int len = dataLen - off;
    if (len > chunkSize) len = chunkSize;
    char chunk[MAX_PAYLOAD];
    memcpy(chunk, data + off, (size_t)len);
    chunk[len] = 0;
    formatResultPart(out->parts[i], MAX_PAYLOAD, cmd, i + 1, total, chunk);
    out->count = i + 1;
  }
}

}  // namespace rc
}  // namespace evil
