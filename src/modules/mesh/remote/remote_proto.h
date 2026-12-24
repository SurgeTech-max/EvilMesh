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
  // WiFi Recon
  CMD_WIFI_SCAN,
  CMD_WIFI_STATUS,
  CMD_WIFI_CLIENTS,
  CMD_WIFI_MONITOR,
  CMD_WIFI_PROBE,
  CMD_WIFI_SIGNAL,
  CMD_WIFI_CONNECT,
  CMD_WIFI_DISCONNECT,
  // WiFi Active
  CMD_WIFI_FLOOD,
  CMD_WIFI_FLOOD_ALL,
  CMD_WIFI_BEACON,
  CMD_WIFI_CLONE,
  CMD_WIFI_RESPOND,
  CMD_WIFI_PORTAL,
  // Bluetooth
  CMD_BLE_SCAN,
  CMD_BLE_STATUS,
  CMD_BLE_FLOOD,
  CMD_BLE_APPLE,
  CMD_BLE_FINDMY,
  CMD_BLE_FLIPPER,
  CMD_BLE_TRACK,
  CMD_BLE_GATT,
  // Recon / Surveillance
  CMD_SURVEY,
  CMD_WATCH,
  CMD_SWEEP,
  // Network
  CMD_NET_SCAN,
  CMD_PORT_SCAN,
  CMD_NET_INFO,
  // System
  CMD_STATUS,
  CMD_RESTART,
  CMD_PING,
  CMD_GPS,
  CMD_GPS_TRACK,
  CMD_POWER_SAVE,
  CMD_SLEEP,
  CMD_VOLUME,
  CMD_MUTE,
  CMD_LOG_DUMP,
  CMD_LOG_CLEAR,
  CMD_CONFIG_GET,
  CMD_CONFIG_SET,
  CMD_SCHEDULE,
  CMD_IDENTIFY,
  CMD_UNKNOWN,
  CMD_COUNT = CMD_UNKNOWN
};

enum CmdCategory : uint8_t {
  CCAT_WIFI_RECON, CCAT_WIFI_ACTIVE, CCAT_BLE, CCAT_RECON, CCAT_NET, CCAT_SYS
};

struct CmdInfo {
  const char* name;
  const char* desc;
  bool hasParam;
  CmdCategory cat;
};

static const CmdInfo kCmds[] = {
  // WiFi Recon
  {"WIFI_SCAN",       "Scan WiFi networks",              false, CCAT_WIFI_RECON},
  {"WIFI_STATUS",     "WiFi state and IP",               false, CCAT_WIFI_RECON},
  {"WIFI_CLIENTS",    "List clients on AP",              true,  CCAT_WIFI_RECON},
  {"WIFI_MONITOR",    "Monitor channel 10s",             true,  CCAT_WIFI_RECON},
  {"WIFI_PROBE",      "Sniff probe requests 10s",        false, CCAT_WIFI_RECON},
  {"WIFI_SIGNAL",     "RSSI to AP over 5s",              true,  CCAT_WIFI_RECON},
  {"WIFI_CONNECT",    "Connect to WiFi",                 true,  CCAT_WIFI_RECON},
  {"WIFI_DISCONNECT", "Disconnect WiFi",                 false, CCAT_WIFI_RECON},
  // WiFi Active
  {"WIFI_FLOOD",      "Mgmt frame flood AP 5s",          true,  CCAT_WIFI_ACTIVE},
  {"WIFI_FLOOD_ALL",  "Mgmt frame flood bcast 5s",       true,  CCAT_WIFI_ACTIVE},
  {"WIFI_BEACON",     "Beacon spam SSIDs 10s",           true,  CCAT_WIFI_ACTIVE},
  {"WIFI_CLONE",      "Clone AP as open 30s",            true,  CCAT_WIFI_ACTIVE},
  {"WIFI_RESPOND",    "Respond to all probes 30s",       false, CCAT_WIFI_ACTIVE},
  {"WIFI_PORTAL",     "Captive portal 60s",              true,  CCAT_WIFI_ACTIVE},
  // Bluetooth
  {"BLE_SCAN",        "Scan BLE devices",                false, CCAT_BLE},
  {"BLE_STATUS",      "BLE state",                       false, CCAT_BLE},
  {"BLE_FLOOD",       "BLE name flood 10s",              true,  CCAT_BLE},
  {"BLE_APPLE",       "Sniff Apple services 10s",        false, CCAT_BLE},
  {"BLE_FINDMY",      "FindMy beacon on/off",            true,  CCAT_BLE},
  {"BLE_FLIPPER",     "Detect Flipper Zero 10s",         false, CCAT_BLE},
  {"BLE_TRACK",       "Track BLE device RSSI 10s",       true,  CCAT_BLE},
  {"BLE_GATT",        "Enumerate GATT services",         true,  CCAT_BLE},
  // Recon
  {"SURVEY",          "WiFi + BLE scan combined",        false, CCAT_RECON},
  {"WATCH",           "Monitor for device 2 min",        true,  CCAT_RECON},
  {"SWEEP",           "Scan for changes 5 min",          false, CCAT_RECON},
  // Network
  {"NET_SCAN",        "ARP scan local network",          false, CCAT_NET},
  {"PORT_SCAN",       "TCP port scan",                   true,  CCAT_NET},
  {"NET_INFO",        "Network info (IP/GW/DNS)",        false, CCAT_NET},
  // System
  {"STATUS",          "Battery, heap, uptime, GPS",      false, CCAT_SYS},
  {"RESTART",         "Reboot Agent",                    false, CCAT_SYS},
  {"PING",            "Alive check (PONG)",              false, CCAT_SYS},
  {"GPS",             "GPS coordinates",                 false, CCAT_SYS},
  {"GPS_TRACK",       "GPS every N sec for 5 min",       true,  CCAT_SYS},
  {"POWER_SAVE",      "Battery saver on/off",            true,  CCAT_SYS},
  {"SLEEP",           "Deep sleep N min",                true,  CCAT_SYS},
  {"VOLUME",          "Set volume 0-255",                true,  CCAT_SYS},
  {"MUTE",            "Toggle mute category",            true,  CCAT_SYS},
  {"LOG_DUMP",        "Send last 20 log entries",        false, CCAT_SYS},
  {"LOG_CLEAR",       "Clear log file",                  false, CCAT_SYS},
  {"CONFIG_GET",      "Read config key",                 true,  CCAT_SYS},
  {"CONFIG_SET",      "Set config key=value",            true,  CCAT_SYS},
  {"SCHEDULE",        "Schedule cmd in N min",           true,  CCAT_SYS},
  {"IDENTIFY",        "Flash screen + beep",             false, CCAT_SYS},
};

static const char* catName(CmdCategory c) {
  switch (c) {
    case CCAT_WIFI_RECON:  return "WiFi Recon";
    case CCAT_WIFI_ACTIVE: return "WiFi Active";
    case CCAT_BLE:         return "Bluetooth";
    case CCAT_RECON:       return "Recon";
    case CCAT_NET:         return "Network";
    case CCAT_SYS:         return "System";
    default: return "?";
  }
}

// true for commands that run over time and can be cancelled by a new command
inline bool isTimed(Cmd c) {
  switch (c) {
    case CMD_WIFI_CLIENTS: case CMD_WIFI_MONITOR: case CMD_WIFI_PROBE: case CMD_WIFI_SIGNAL:
    case CMD_WIFI_FLOOD: case CMD_WIFI_FLOOD_ALL: case CMD_WIFI_BEACON: case CMD_WIFI_CLONE:
    case CMD_WIFI_RESPOND: case CMD_WIFI_PORTAL:
    case CMD_BLE_FLOOD: case CMD_BLE_APPLE: case CMD_BLE_FLIPPER: case CMD_BLE_TRACK:
    case CMD_WATCH: case CMD_SWEEP: case CMD_GPS_TRACK:
      return true;
    default: return false;
  }
}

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
