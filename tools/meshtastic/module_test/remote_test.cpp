// Remote command protocol test: parsing, formatting, splitting, security invariants.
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
  // basic command parsing
  CHECK(parseCommand("!RC|PING", &p));
  CHECK(p.cmd == CMD_PING, "got %d", p.cmd);
  CHECK(p.param[0] == 0);

  CHECK(parseCommand("!RC|WIFI_DEAUTH|AA:BB:CC:DD:EE:FF", &p));
  CHECK(p.cmd == CMD_WIFI_DEAUTH, "got %d", p.cmd);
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

static void testUnknownCommand() {
  Parsed p;
  CHECK(parseCommand("!RC|BOGUS", &p));
  CHECK(p.cmd == CMD_UNKNOWN, "unknown command should parse as CMD_UNKNOWN, got %d", p.cmd);

  CHECK(parseCommand("!RC|BOGUS|extra", &p));
  CHECK(p.cmd == CMD_UNKNOWN);
  CHECK(strcmp(p.param, "extra") == 0);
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

  formatCommand(buf, sizeof(buf), CMD_WIFI_DEAUTH, "AA:BB:CC:DD:EE:FF");
  CHECK(strcmp(buf, "!RC|WIFI_DEAUTH|AA:BB:CC:DD:EE:FF") == 0, "got '%s'", buf);

  formatCommand(buf, sizeof(buf), CMD_STATUS, nullptr);
  CHECK(strcmp(buf, "!RC|STATUS") == 0, "got '%s'", buf);

  formatCommand(buf, sizeof(buf), CMD_STATUS, "");
  CHECK(strcmp(buf, "!RC|STATUS") == 0, "got '%s'", buf);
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
  // Build a string longer than MAX_PAYLOAD to force multi-part splitting
  char longData[600];
  memset(longData, 'A', sizeof(longData) - 1);
  longData[sizeof(longData) - 1] = 0;

  ResultParts rp;
  splitResult("WIFI_SCAN", longData, &rp);
  CHECK(rp.count > 1, "600-byte result should split into multiple parts, got %d", rp.count);

  // each part must be under MAX_PAYLOAD
  for (int i = 0; i < rp.count; i++) {
    CHECK((int)strlen(rp.parts[i]) < MAX_PAYLOAD, "part %d is %d bytes", i, (int)strlen(rp.parts[i]));
  }

  // parts must be numbered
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
  formatCommand(cmd, sizeof(cmd), CMD_WIFI_DEAUTH, "11:22:33:44:55:66");

  Parsed p;
  CHECK(parseCommand(cmd, &p));
  CHECK(p.cmd == CMD_WIFI_DEAUTH);
  CHECK(strcmp(p.param, "11:22:33:44:55:66") == 0);
}

// Security: protocol messages must be detected and filtered from chat
static void testFilterInvariants() {
  // All command variants must be caught by isProtocol
  char buf[200];
  for (int i = 0; i < CMD_COUNT; i++) {
    formatCommand(buf, sizeof(buf), (Cmd)i);
    CHECK(isProtocol(buf), "command %d not caught by isProtocol", i);
  }
  // All result variants
  for (int i = 0; i < CMD_COUNT; i++) {
    formatResult(buf, sizeof(buf), kCmds[i].name, "test");
    CHECK(isProtocol(buf), "result for %s not caught by isProtocol", kCmds[i].name);
  }
  // BUSY and UNKNOWN
  formatBusy(buf, sizeof(buf));
  CHECK(isProtocol(buf));
  formatUnknown(buf, sizeof(buf), "X");
  CHECK(isProtocol(buf));
}

// Simulated security test: public channel messages must be rejected
static void testPublicChannelRejection() {
  // The agent code checks c->pki && c->to != MT_BROADCAST.
  // We test the protocol-level invariant: parseCommand does not check channel,
  // but the agent MUST check pki before executing. Document the contract here.
  Parsed p;
  CHECK(parseCommand("!RC|RESTART", &p), "parseCommand is channel-agnostic (agent checks channel)");
  CHECK(p.cmd == CMD_RESTART);
  // The fact that it parses is correct — the AGENT code (not the protocol) rejects public messages.
}

int main() {
  testParsing();
  testUnknownCommand();
  testMalformed();
  testIsProtocol();
  testFormatCommand();
  testFormatResult();
  testSplitShort();
  testSplitEmpty();
  testSplitLong();
  testBusyFormat();
  testUnknownFormat();
  testRoundTrip();
  testFilterInvariants();
  testPublicChannelRejection();
  printf("remote test: %d checks, %d failed\n", checks, bad);
  return bad != 0;
}
