// Remote command protocol test: parsing, formatting, splitting, security invariants,
// new 1.6 commands (WiFi/BLE/Recon/Network/System), timed-command properties,
// schedule format, and network-not-connected error format.
// Pure host-side — no Arduino, no radio. Run by run.sh.
#include <cstdio>
#include <cstring>
#include <cstdlib>

#include "../../../src/modules/mesh/remote/remote_proto.h"

static int checks = 0, bad = 0;
#define CHECK(expr, ...) do { checks++; if (!(expr)) { bad++; printf("FAIL %s:%d: " #expr " ", __FILE__, __LINE__); printf("" __VA_ARGS__); printf("\n"); } } while(0)

using namespace evil::rc;

static void testParsing() {
  Parsed p;
  CHECK(parseCommand("!RC|PING", &p));
  CHECK(p.cmd == CMD_PING, "got %d", p.cmd);
  CHECK(p.param[0] == 0);

  CHECK(parseCommand("!RC|WIFI_FLOOD|AA:BB:CC:DD:EE:FF", &p));
  CHECK(p.cmd == CMD_WIFI_FLOOD, "got %d", p.cmd);
  CHECK(strcmp(p.param, "AA:BB:CC:DD:EE:FF") == 0, "got '%s'", p.param);

  CHECK(parseCommand("!RC|STATUS", &p));
  CHECK(p.cmd == CMD_STATUS);

  CHECK(parseCommand("!RC|RESTART", &p));
  CHECK(p.cmd == CMD_RESTART);

  CHECK(parseCommand("!RC|BLE_SCAN", &p));
  CHECK(p.cmd == CMD_BLE_SCAN);

  CHECK(parseCommand("!RC|WIFI_SCAN", &p));
  CHECK(p.cmd == CMD_WIFI_SCAN);

  CHECK(parseCommand("!RC|WIFI_STATUS", &p));
  CHECK(p.cmd == CMD_WIFI_STATUS);

  CHECK(parseCommand("!RC|BLE_STATUS", &p));
  CHECK(p.cmd == CMD_BLE_STATUS);
}

// Parse every 1.6 command by name
static void testParseAllCommands() {
  Parsed p;
  // WiFi Recon
  CHECK(parseCommand("!RC|WIFI_CLIENTS|AA:BB:CC:DD:EE:FF", &p));
  CHECK(p.cmd == CMD_WIFI_CLIENTS);
  CHECK(strcmp(p.param, "AA:BB:CC:DD:EE:FF") == 0);

  CHECK(parseCommand("!RC|WIFI_MONITOR|6", &p));
  CHECK(p.cmd == CMD_WIFI_MONITOR);
  CHECK(strcmp(p.param, "6") == 0);

  CHECK(parseCommand("!RC|WIFI_PROBE", &p));
  CHECK(p.cmd == CMD_WIFI_PROBE);

  CHECK(parseCommand("!RC|WIFI_SIGNAL|11:22:33:44:55:66", &p));
  CHECK(p.cmd == CMD_WIFI_SIGNAL);

  CHECK(parseCommand("!RC|WIFI_CONNECT|MyNet|pass123", &p));
  CHECK(p.cmd == CMD_WIFI_CONNECT);
  CHECK(strcmp(p.param, "MyNet|pass123") == 0);

  CHECK(parseCommand("!RC|WIFI_DISCONNECT", &p));
  CHECK(p.cmd == CMD_WIFI_DISCONNECT);

  // WiFi Active
  CHECK(parseCommand("!RC|WIFI_FLOOD|AA:BB:CC:DD:EE:FF", &p));
  CHECK(p.cmd == CMD_WIFI_FLOOD);

  CHECK(parseCommand("!RC|WIFI_FLOOD_ALL|AA:BB:CC:DD:EE:FF", &p));
  CHECK(p.cmd == CMD_WIFI_FLOOD_ALL);

  CHECK(parseCommand("!RC|WIFI_BEACON|Net1,Net2,Net3", &p));
  CHECK(p.cmd == CMD_WIFI_BEACON);
  CHECK(strcmp(p.param, "Net1,Net2,Net3") == 0);

  CHECK(parseCommand("!RC|WIFI_CLONE|FreeWiFi", &p));
  CHECK(p.cmd == CMD_WIFI_CLONE);
  CHECK(strcmp(p.param, "FreeWiFi") == 0);

  CHECK(parseCommand("!RC|WIFI_RESPOND", &p));
  CHECK(p.cmd == CMD_WIFI_RESPOND);

  CHECK(parseCommand("!RC|WIFI_PORTAL|CaptiveNet", &p));
  CHECK(p.cmd == CMD_WIFI_PORTAL);

  // Bluetooth
  CHECK(parseCommand("!RC|BLE_FLOOD|TestDevice", &p));
  CHECK(p.cmd == CMD_BLE_FLOOD);
  CHECK(strcmp(p.param, "TestDevice") == 0);

  CHECK(parseCommand("!RC|BLE_APPLE", &p));
  CHECK(p.cmd == CMD_BLE_APPLE);

  CHECK(parseCommand("!RC|BLE_FINDMY|on", &p));
  CHECK(p.cmd == CMD_BLE_FINDMY);
  CHECK(strcmp(p.param, "on") == 0);

  CHECK(parseCommand("!RC|BLE_FLIPPER", &p));
  CHECK(p.cmd == CMD_BLE_FLIPPER);

  CHECK(parseCommand("!RC|BLE_TRACK|AA:BB:CC:DD:EE:FF", &p));
  CHECK(p.cmd == CMD_BLE_TRACK);

  CHECK(parseCommand("!RC|BLE_GATT|AA:BB:CC:DD:EE:FF", &p));
  CHECK(p.cmd == CMD_BLE_GATT);

  // Recon / Surveillance
  CHECK(parseCommand("!RC|SURVEY", &p));
  CHECK(p.cmd == CMD_SURVEY);

  CHECK(parseCommand("!RC|WATCH|TestAP", &p));
  CHECK(p.cmd == CMD_WATCH);
  CHECK(strcmp(p.param, "TestAP") == 0);

  CHECK(parseCommand("!RC|SWEEP", &p));
  CHECK(p.cmd == CMD_SWEEP);

  // Network
  CHECK(parseCommand("!RC|NET_SCAN", &p));
  CHECK(p.cmd == CMD_NET_SCAN);

  CHECK(parseCommand("!RC|PORT_SCAN|192.168.1.1|80,443,22", &p));
  CHECK(p.cmd == CMD_PORT_SCAN);
  CHECK(strcmp(p.param, "192.168.1.1|80,443,22") == 0);

  CHECK(parseCommand("!RC|NET_INFO", &p));
  CHECK(p.cmd == CMD_NET_INFO);

  // System
  CHECK(parseCommand("!RC|GPS", &p));
  CHECK(p.cmd == CMD_GPS);

  CHECK(parseCommand("!RC|GPS_TRACK|30", &p));
  CHECK(p.cmd == CMD_GPS_TRACK);
  CHECK(strcmp(p.param, "30") == 0);

  CHECK(parseCommand("!RC|POWER_SAVE|on", &p));
  CHECK(p.cmd == CMD_POWER_SAVE);

  CHECK(parseCommand("!RC|SLEEP|15", &p));
  CHECK(p.cmd == CMD_SLEEP);

  CHECK(parseCommand("!RC|VOLUME|128", &p));
  CHECK(p.cmd == CMD_VOLUME);

  CHECK(parseCommand("!RC|MUTE|all", &p));
  CHECK(p.cmd == CMD_MUTE);

  CHECK(parseCommand("!RC|LOG_DUMP", &p));
  CHECK(p.cmd == CMD_LOG_DUMP);

  CHECK(parseCommand("!RC|LOG_CLEAR", &p));
  CHECK(p.cmd == CMD_LOG_CLEAR);

  CHECK(parseCommand("!RC|CONFIG_GET|brightness", &p));
  CHECK(p.cmd == CMD_CONFIG_GET);
  CHECK(strcmp(p.param, "brightness") == 0);

  CHECK(parseCommand("!RC|CONFIG_SET|brightness|200", &p));
  CHECK(p.cmd == CMD_CONFIG_SET);
  CHECK(strcmp(p.param, "brightness|200") == 0);

  CHECK(parseCommand("!RC|SCHEDULE|5|PING", &p));
  CHECK(p.cmd == CMD_SCHEDULE);
  CHECK(strcmp(p.param, "5|PING") == 0);

  CHECK(parseCommand("!RC|IDENTIFY", &p));
  CHECK(p.cmd == CMD_IDENTIFY);
}

static void testUnknownCommand() {
  Parsed p;
  CHECK(parseCommand("!RC|BOGUS", &p));
  CHECK(p.cmd == CMD_UNKNOWN, "unknown command should parse as CMD_UNKNOWN, got %d", p.cmd);

  CHECK(parseCommand("!RC|BOGUS|extra", &p));
  CHECK(p.cmd == CMD_UNKNOWN);
  CHECK(strcmp(p.param, "extra") == 0);

  // old 1.5 names must not parse after rename
  CHECK(parseCommand("!RC|WIFI_DEAUTH|AA:BB:CC:DD:EE:FF", &p));
  CHECK(p.cmd == CMD_UNKNOWN, "WIFI_DEAUTH (old name) must be unknown, got %d", p.cmd);

  CHECK(parseCommand("!RC|WIFI_DEAUTH_ALL|AA:BB:CC:DD:EE:FF", &p));
  CHECK(p.cmd == CMD_UNKNOWN, "WIFI_DEAUTH_ALL (old name) must be unknown, got %d", p.cmd);

  CHECK(parseCommand("!RC|WIFI_EVIL_TWIN|ssid", &p));
  CHECK(p.cmd == CMD_UNKNOWN, "WIFI_EVIL_TWIN (old name) must be unknown, got %d", p.cmd);

  CHECK(parseCommand("!RC|WIFI_KARMA", &p));
  CHECK(p.cmd == CMD_UNKNOWN, "WIFI_KARMA (old name) must be unknown, got %d", p.cmd);
}

static void testMalformed() {
  Parsed p;
  CHECK(!parseCommand("hello", &p), "normal text must not parse as a command");
  CHECK(!parseCommand("!RR|PING|PONG", &p), "a result must not parse as a command");
  CHECK(!parseCommand("", &p), "empty text must not parse");
  CHECK(!parseCommand("!RC", &p), "prefix without pipe delimiter must not parse");
  CHECK(!parseCommand("!rc|PING", &p), "wrong case prefix must not parse");
}

static void testIsProtocol() {
  CHECK(isProtocol("!RC|PING"));
  CHECK(isProtocol("!RR|PING|PONG"));
  CHECK(isProtocol("!RC|BOGUS"));
  CHECK(isProtocol("!RR|STATUS|data"));
  CHECK(!isProtocol("hello world"));
  CHECK(!isProtocol("!rc|PING"));
  CHECK(!isProtocol("!RR"));
  CHECK(!isProtocol(""));
}

static void testFormatCommand() {
  char buf[200];
  formatCommand(buf, sizeof(buf), CMD_PING);
  CHECK(strcmp(buf, "!RC|PING") == 0, "got '%s'", buf);

  formatCommand(buf, sizeof(buf), CMD_WIFI_FLOOD, "AA:BB:CC:DD:EE:FF");
  CHECK(strcmp(buf, "!RC|WIFI_FLOOD|AA:BB:CC:DD:EE:FF") == 0, "got '%s'", buf);

  formatCommand(buf, sizeof(buf), CMD_STATUS, nullptr);
  CHECK(strcmp(buf, "!RC|STATUS") == 0, "got '%s'", buf);

  formatCommand(buf, sizeof(buf), CMD_STATUS, "");
  CHECK(strcmp(buf, "!RC|STATUS") == 0, "got '%s'", buf);
}

// Format every new command and verify round-trip
static void testFormatAllNew() {
  char buf[200];
  Parsed p;

  formatCommand(buf, sizeof(buf), CMD_WIFI_CLIENTS, "AA:BB:CC:DD:EE:FF");
  CHECK(parseCommand(buf, &p) && p.cmd == CMD_WIFI_CLIENTS, "WIFI_CLIENTS round-trip");

  formatCommand(buf, sizeof(buf), CMD_WIFI_FLOOD_ALL, "AA:BB:CC:DD:EE:FF");
  CHECK(parseCommand(buf, &p) && p.cmd == CMD_WIFI_FLOOD_ALL, "WIFI_FLOOD_ALL round-trip");

  formatCommand(buf, sizeof(buf), CMD_WIFI_CLONE, "TestAP");
  CHECK(parseCommand(buf, &p) && p.cmd == CMD_WIFI_CLONE, "WIFI_CLONE round-trip");

  formatCommand(buf, sizeof(buf), CMD_WIFI_RESPOND);
  CHECK(parseCommand(buf, &p) && p.cmd == CMD_WIFI_RESPOND, "WIFI_RESPOND round-trip");

  formatCommand(buf, sizeof(buf), CMD_BLE_FLOOD, "Device");
  CHECK(parseCommand(buf, &p) && p.cmd == CMD_BLE_FLOOD, "BLE_FLOOD round-trip");

  formatCommand(buf, sizeof(buf), CMD_BLE_GATT, "AA:BB:CC:DD:EE:FF");
  CHECK(parseCommand(buf, &p) && p.cmd == CMD_BLE_GATT, "BLE_GATT round-trip");

  formatCommand(buf, sizeof(buf), CMD_NET_SCAN);
  CHECK(parseCommand(buf, &p) && p.cmd == CMD_NET_SCAN, "NET_SCAN round-trip");

  formatCommand(buf, sizeof(buf), CMD_PORT_SCAN, "192.168.1.1|80,443");
  CHECK(parseCommand(buf, &p) && p.cmd == CMD_PORT_SCAN, "PORT_SCAN round-trip");
  CHECK(strcmp(p.param, "192.168.1.1|80,443") == 0, "PORT_SCAN param preserved");

  formatCommand(buf, sizeof(buf), CMD_GPS);
  CHECK(parseCommand(buf, &p) && p.cmd == CMD_GPS, "GPS round-trip");

  formatCommand(buf, sizeof(buf), CMD_GPS_TRACK, "30");
  CHECK(parseCommand(buf, &p) && p.cmd == CMD_GPS_TRACK, "GPS_TRACK round-trip");

  formatCommand(buf, sizeof(buf), CMD_POWER_SAVE, "on");
  CHECK(parseCommand(buf, &p) && p.cmd == CMD_POWER_SAVE, "POWER_SAVE round-trip");

  formatCommand(buf, sizeof(buf), CMD_SLEEP, "10");
  CHECK(parseCommand(buf, &p) && p.cmd == CMD_SLEEP, "SLEEP round-trip");

  formatCommand(buf, sizeof(buf), CMD_SCHEDULE, "5|PING");
  CHECK(parseCommand(buf, &p) && p.cmd == CMD_SCHEDULE, "SCHEDULE round-trip");
  CHECK(strcmp(p.param, "5|PING") == 0, "SCHEDULE param preserved");

  formatCommand(buf, sizeof(buf), CMD_IDENTIFY);
  CHECK(parseCommand(buf, &p) && p.cmd == CMD_IDENTIFY, "IDENTIFY round-trip");

  formatCommand(buf, sizeof(buf), CMD_LOG_DUMP);
  CHECK(parseCommand(buf, &p) && p.cmd == CMD_LOG_DUMP, "LOG_DUMP round-trip");

  formatCommand(buf, sizeof(buf), CMD_CONFIG_SET, "key|value");
  CHECK(parseCommand(buf, &p) && p.cmd == CMD_CONFIG_SET, "CONFIG_SET round-trip");
  CHECK(strcmp(p.param, "key|value") == 0, "CONFIG_SET param preserved");
}

static void testFormatResult() {
  char buf[200];
  formatResult(buf, sizeof(buf), "PING", "PONG|1234");
  CHECK(strcmp(buf, "!RR|PING|PONG|1234") == 0, "got '%s'", buf);
  CHECK(isResult(buf));
  CHECK(!isCommand(buf));
}

static void testSplitShort() {
  ResultParts rp;
  splitResult("STATUS", "batt=100|heap=200K", &rp);
  CHECK(rp.count == 1, "short result should be 1 part, got %d", rp.count);
  CHECK(strncmp(rp.parts[0], "!RR|STATUS|", 11) == 0, "got '%s'", rp.parts[0]);
  CHECK(strstr(rp.parts[0], "batt=100|heap=200K") != nullptr);
}

static void testSplitEmpty() {
  ResultParts rp;
  splitResult("STATUS", "", &rp);
  CHECK(rp.count == 1, "empty data should produce 1 OK part, got %d", rp.count);
  CHECK(strstr(rp.parts[0], "OK") != nullptr, "got '%s'", rp.parts[0]);
}

static void testSplitLong() {
  char longData[600];
  memset(longData, 'A', sizeof(longData) - 1);
  longData[sizeof(longData) - 1] = 0;

  ResultParts rp;
  splitResult("WIFI_SCAN", longData, &rp);
  CHECK(rp.count > 1, "600-byte result should split into multiple parts, got %d", rp.count);

  for (int i = 0; i < rp.count; i++) {
    CHECK((int)strlen(rp.parts[i]) < MAX_PAYLOAD, "part %d is %d bytes", i, (int)strlen(rp.parts[i]));
  }

  char tag[16];
  snprintf(tag, sizeof(tag), "1/%d", rp.count);
  CHECK(strstr(rp.parts[0], tag) != nullptr, "first part should contain %s, got '%s'", tag, rp.parts[0]);
  snprintf(tag, sizeof(tag), "%d/%d", rp.count, rp.count);
  CHECK(strstr(rp.parts[rp.count - 1], tag) != nullptr, "last part should contain %s", tag);
}

static void testBusyFormat() {
  char buf[200];
  formatBusy(buf, sizeof(buf));
  CHECK(strcmp(buf, "!RR|BUSY") == 0, "got '%s'", buf);
  CHECK(isResult(buf));
}

static void testUnknownFormat() {
  char buf[200];
  formatUnknown(buf, sizeof(buf), "BOGUS");
  CHECK(strcmp(buf, "!RR|UNKNOWN|BOGUS") == 0, "got '%s'", buf);
  CHECK(isResult(buf));
}

static void testRoundTrip() {
  char cmd[200];
  formatCommand(cmd, sizeof(cmd), CMD_WIFI_FLOOD, "11:22:33:44:55:66");

  Parsed p;
  CHECK(parseCommand(cmd, &p));
  CHECK(p.cmd == CMD_WIFI_FLOOD);
  CHECK(strcmp(p.param, "11:22:33:44:55:66") == 0);
}

static void testFilterInvariants() {
  char buf[200];
  for (int i = 0; i < CMD_COUNT; i++) {
    formatCommand(buf, sizeof(buf), (Cmd)i);
    CHECK(isProtocol(buf), "command %d (%s) not caught by isProtocol", i, kCmds[i].name);
  }
  for (int i = 0; i < CMD_COUNT; i++) {
    formatResult(buf, sizeof(buf), kCmds[i].name, "test");
    CHECK(isProtocol(buf), "result for %s not caught by isProtocol", kCmds[i].name);
  }
  formatBusy(buf, sizeof(buf));
  CHECK(isProtocol(buf));
  formatUnknown(buf, sizeof(buf), "X");
  CHECK(isProtocol(buf));
}

static void testPublicChannelRejection() {
  Parsed p;
  CHECK(parseCommand("!RC|RESTART", &p), "parseCommand is channel-agnostic (agent checks channel)");
  CHECK(p.cmd == CMD_RESTART);
}

// Timed commands: verify isTimed() marks the right commands as cancellable
static void testTimedCommands() {
  CHECK(isTimed(CMD_WIFI_CLIENTS), "WIFI_CLIENTS should be timed");
  CHECK(isTimed(CMD_WIFI_MONITOR), "WIFI_MONITOR should be timed");
  CHECK(isTimed(CMD_WIFI_PROBE), "WIFI_PROBE should be timed");
  CHECK(isTimed(CMD_WIFI_SIGNAL), "WIFI_SIGNAL should be timed");
  CHECK(isTimed(CMD_WIFI_FLOOD), "WIFI_FLOOD should be timed");
  CHECK(isTimed(CMD_WIFI_FLOOD_ALL), "WIFI_FLOOD_ALL should be timed");
  CHECK(isTimed(CMD_WIFI_BEACON), "WIFI_BEACON should be timed");
  CHECK(isTimed(CMD_WIFI_CLONE), "WIFI_CLONE should be timed");
  CHECK(isTimed(CMD_WIFI_RESPOND), "WIFI_RESPOND should be timed");
  CHECK(isTimed(CMD_WIFI_PORTAL), "WIFI_PORTAL should be timed");
  CHECK(isTimed(CMD_BLE_FLOOD), "BLE_FLOOD should be timed");
  CHECK(isTimed(CMD_BLE_APPLE), "BLE_APPLE should be timed");
  CHECK(isTimed(CMD_BLE_FLIPPER), "BLE_FLIPPER should be timed");
  CHECK(isTimed(CMD_BLE_TRACK), "BLE_TRACK should be timed");
  CHECK(isTimed(CMD_WATCH), "WATCH should be timed");
  CHECK(isTimed(CMD_SWEEP), "SWEEP should be timed");
  CHECK(isTimed(CMD_GPS_TRACK), "GPS_TRACK should be timed");

  // instant commands must NOT be timed
  CHECK(!isTimed(CMD_PING), "PING should not be timed");
  CHECK(!isTimed(CMD_STATUS), "STATUS should not be timed");
  CHECK(!isTimed(CMD_RESTART), "RESTART should not be timed");
  CHECK(!isTimed(CMD_WIFI_SCAN), "WIFI_SCAN should not be timed");
  CHECK(!isTimed(CMD_BLE_SCAN), "BLE_SCAN should not be timed");
  CHECK(!isTimed(CMD_GPS), "GPS should not be timed");
  CHECK(!isTimed(CMD_NET_SCAN), "NET_SCAN should not be timed");
  CHECK(!isTimed(CMD_PORT_SCAN), "PORT_SCAN should not be timed");
  CHECK(!isTimed(CMD_IDENTIFY), "IDENTIFY should not be timed");
  CHECK(!isTimed(CMD_SLEEP), "SLEEP should not be timed");
  CHECK(!isTimed(CMD_LOG_DUMP), "LOG_DUMP should not be timed");
}

// Schedule format: "minutes|CMD" with param preserved
static void testScheduleFormat() {
  Parsed p;
  CHECK(parseCommand("!RC|SCHEDULE|5|PING", &p));
  CHECK(p.cmd == CMD_SCHEDULE);
  CHECK(strcmp(p.param, "5|PING") == 0, "got '%s'", p.param);

  CHECK(parseCommand("!RC|SCHEDULE|60|WIFI_FLOOD|AA:BB:CC:DD:EE:FF", &p));
  CHECK(p.cmd == CMD_SCHEDULE);
  CHECK(strcmp(p.param, "60|WIFI_FLOOD|AA:BB:CC:DD:EE:FF") == 0, "got '%s'", p.param);

  // schedule replaces: second schedule overwrites first (tested by agent at runtime; here: format only)
  char buf[200];
  formatCommand(buf, sizeof(buf), CMD_SCHEDULE, "10|STATUS");
  CHECK(parseCommand(buf, &p) && p.cmd == CMD_SCHEDULE);
  CHECK(strcmp(p.param, "10|STATUS") == 0);
}

// Network error format: commands that need WiFi connection return ERROR|not connected
static void testNetworkErrorFormat() {
  char rsp[MAX_PAYLOAD];
  formatResult(rsp, sizeof(rsp), "NET_SCAN", "ERROR|not connected");
  CHECK(strstr(rsp, "ERROR|not connected") != nullptr, "got '%s'", rsp);
  CHECK(isResult(rsp));

  formatResult(rsp, sizeof(rsp), "PORT_SCAN", "ERROR|not connected");
  CHECK(strstr(rsp, "ERROR|not connected") != nullptr);

  formatResult(rsp, sizeof(rsp), "NET_INFO", "ERROR|not connected");
  CHECK(strstr(rsp, "ERROR|not connected") != nullptr);
}

// Identify format: simple OK response
static void testIdentifyFormat() {
  char rsp[MAX_PAYLOAD];
  formatResult(rsp, sizeof(rsp), "IDENTIFY", "OK");
  CHECK(strcmp(rsp, "!RR|IDENTIFY|OK") == 0, "got '%s'", rsp);
}

// CmdInfo table completeness: every enum before CMD_UNKNOWN has an entry
static void testCmdInfoComplete() {
  CHECK(CMD_COUNT > 0, "should have at least one command");
  for (int i = 0; i < CMD_COUNT; i++) {
    CHECK(kCmds[i].name != nullptr, "kCmds[%d].name is null", i);
    CHECK(kCmds[i].desc != nullptr, "kCmds[%d].desc is null", i);
    CHECK(strlen(kCmds[i].name) > 0, "kCmds[%d].name is empty", i);
  }
}

// Category coverage: every command has a valid category
static void testCmdCategories() {
  for (int i = 0; i < CMD_COUNT; i++) {
    CmdCategory c = kCmds[i].cat;
    CHECK(c == CCAT_WIFI_RECON || c == CCAT_WIFI_ACTIVE || c == CCAT_BLE ||
          c == CCAT_RECON || c == CCAT_NET || c == CCAT_SYS,
          "kCmds[%d] (%s) has invalid category %d", i, kCmds[i].name, c);
  }
}

// hasParam flag consistency: parameterised commands have hasParam=true
static void testHasParamConsistency() {
  CHECK(kCmds[CMD_WIFI_FLOOD].hasParam, "WIFI_FLOOD needs BSSID");
  CHECK(kCmds[CMD_WIFI_FLOOD_ALL].hasParam, "WIFI_FLOOD_ALL needs BSSID");
  CHECK(kCmds[CMD_WIFI_BEACON].hasParam, "WIFI_BEACON needs SSID list");
  CHECK(kCmds[CMD_WIFI_CLONE].hasParam, "WIFI_CLONE needs SSID");
  CHECK(!kCmds[CMD_WIFI_RESPOND].hasParam, "WIFI_RESPOND has no param");
  CHECK(kCmds[CMD_PORT_SCAN].hasParam, "PORT_SCAN needs ip|ports");
  CHECK(kCmds[CMD_SCHEDULE].hasParam, "SCHEDULE needs minutes|CMD");
  CHECK(!kCmds[CMD_PING].hasParam, "PING has no param");
  CHECK(!kCmds[CMD_SURVEY].hasParam, "SURVEY has no param");
  CHECK(!kCmds[CMD_IDENTIFY].hasParam, "IDENTIFY has no param");
}

// Managed variant: protocol messages must be filterable from chat
static void testManagedChatFilter() {
  for (int i = 0; i < CMD_COUNT; i++) {
    char buf[256];
    formatCommand(buf, sizeof(buf), (Cmd)i);
    CHECK(isProtocol(buf), "managed: command %s not filtered from chat", kCmds[i].name);
    formatResult(buf, sizeof(buf), kCmds[i].name, "OK|data");
    CHECK(isProtocol(buf), "managed: result for %s not filtered from chat", kCmds[i].name);
  }
  CHECK(!isProtocol("hello"), "managed: normal text must not be filtered");
  CHECK(!isProtocol("!RC"), "managed: incomplete prefix must not be filtered");
  CHECK(!isProtocol("!RR"), "managed: incomplete prefix must not be filtered");
  char busy[64]; formatBusy(busy, sizeof(busy));
  CHECK(isProtocol(busy), "managed: BUSY reply must be filtered from chat");
}

// Managed variant: all commands that execute on Agent also dispatch in managed
static void testManagedCommandCoverage() {
  Parsed p;
  for (int i = 0; i < CMD_COUNT; i++) {
    char buf[256];
    if (kCmds[i].hasParam)
      formatCommand(buf, sizeof(buf), (Cmd)i, "test_param");
    else
      formatCommand(buf, sizeof(buf), (Cmd)i);
    CHECK(parseCommand(buf, &p), "managed: command %s must parse", kCmds[i].name);
    CHECK(p.cmd == (Cmd)i, "managed: %s parsed as %d, expected %d", kCmds[i].name, p.cmd, i);
  }
}

int main() {
  testParsing();
  testParseAllCommands();
  testUnknownCommand();
  testMalformed();
  testIsProtocol();
  testFormatCommand();
  testFormatAllNew();
  testFormatResult();
  testSplitShort();
  testSplitEmpty();
  testSplitLong();
  testBusyFormat();
  testUnknownFormat();
  testRoundTrip();
  testFilterInvariants();
  testPublicChannelRejection();
  testTimedCommands();
  testScheduleFormat();
  testNetworkErrorFormat();
  testIdentifyFormat();
  testCmdInfoComplete();
  testCmdCategories();
  testHasParamConsistency();
  testManagedChatFilter();
  testManagedCommandCoverage();
  printf("remote test: %d checks, %d failed\n", checks, bad);
  return bad != 0;
}
