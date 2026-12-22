// The whole module (screens, node, core) run on the computer: its keys pressed, its screen read, its files on a card that is
// a folder, and in place of the radio a pipe to a second node (the core alone). Not covered: meshradio.cpp, the real card,
// the real memory. Run by run.sh.
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

#include <deque>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <vector>

#include "../../../src/core/board.h"
#include "../../../src/core/storage.h"
#include "core/meshlink.h"
#include "core/mtstore.h"
#include "core/x25519.h"
#include "esp_random.h"
#include "meshnode.h"
#include "meshradio.h"
#include "meshservice.h"
#include "WiFi.h"
#include "esp_system.h"
#include "meshtastic.h"

uint32_t simMs = 5000;
std::string serialLog, nvsKey, root;
SerialShim Serial;
EspShim ESP;
long cardRoom = -1;
bool cardLies = false;
int wifiMode = 0, taskNow = 1;
size_t stackSpare = 6000;
esp_reset_reason_t resetReason = ESP_RST_POWERON;
static int serviceOn = 0;                           // the switch in Settings (key mesh_service)
static std::string wontOpen;                        // a file that is there but does not open for reading
static uint32_t rnd = 12345;
uint32_t esp_random() { rnd ^= rnd << 13; rnd ^= rnd >> 17; rnd ^= rnd << 5; return rnd; }

static int bad = 0, checks = 0;
#define CHECK(c, ...) do { checks++; if (!(c)) { bad++; printf("FAILED line %d: %s  ", __LINE__, #c); printf("" __VA_ARGS__); printf("\n"); } } while (0)

// ---- the card
static std::string at(const char* p) { return root + p; }
static std::string slurp(const char* p) { std::ifstream f(at(p), std::ios::binary); std::stringstream s; s << f.rdbuf(); return s.str(); }
static void spill(const char* p, const std::string& s) { std::ofstream(at(p), std::ios::binary) << s; }
static bool there(const char* p) { struct stat st; return stat(at(p).c_str(), &st) == 0; }
static void wipe() {
  for (const char* d : {"/meshtastic", "/nightsignal"}) {
    if (DIR* o = opendir(at(d).c_str())) { while (dirent* e = readdir(o)) if (e->d_name[0] != '.') unlink((at(d) + "/" + e->d_name).c_str()); closedir(o); }
    mkdir(at(d).c_str(), 0700);
  }
}
namespace evil {
static Storage st;
Storage& storage() { return st; }
void Storage::ensureMounted() { sd_ = true; }
bool Storage::exists(const char* p) { return there(p); }
bool Storage::remove(const char* p) { return unlink(at(p).c_str()) == 0; }
bool Storage::rename(const char* a, const char* b) { return !there(b) && ::rename(at(a).c_str(), at(b).c_str()) == 0; }   // (as FAT: not over a file)
fs::File Storage::open(const char* p, const char* mode, bool) { if (wontOpen == p && !strcmp(mode, "r")) return fs::File(); return fs::File(fopen(at(p).c_str(), !strcmp(mode, "r") ? "rb" : !strcmp(mode, "a") ? "ab" : "wb")); }
int Storage::cfgInt(const char* k, int def) { return !strcmp(k, "mesh_service") ? serviceOn : def; }
int boardBattery() { return 80; }
int boardGpsDefaultMode() { return 1; }
static int beeps = 0;
void boardBeep(uint16_t, uint16_t) { beeps++; }

// ---- the screen: what is written on it, by position; anything outside 240 x 135 is an error
struct Screen : Display {
  std::map<std::pair<int, int>, std::string> txt;
  int16_t width() const override { return 240; }
  int16_t height() const override { return 135; }
  void clear(Color) override { txt.clear(); }
  void in(int x, int y, int w, int h) { CHECK(x >= 0 && y >= 0 && x + w <= 240 && y + h <= 135, "drawn at %d,%d %dx%d", x, y, w, h); }
  void fillRect(int x, int y, int w, int h, Color) override { in(x, y, w, h); }
  void drawRect(int x, int y, int w, int h, Color) override { in(x, y, w, h); }
  void drawLine(int a, int b, int c, int d, Color) override { in(a, b, 1, 1); in(c, d, 1, 1); }
  void drawPixel(int, int, Color) override {}
  void drawFastHLine(int x, int y, int w, Color) override { in(x, y, w, 1); }
  void drawFastVLine(int, int, int, Color) override {}
  void drawRoundRect(int, int, int, int, int, Color) override {}
  void fillRoundRect(int, int, int, int, int, Color) override {}
  void drawCircle(int, int, int, Color) override {}
  void fillCircle(int, int, int, Color) override {}
  void drawTriangle(int, int, int, int, int, int, Color) override {}
  void fillTriangle(int, int, int, int, int, int, Color) override {}
  void setText(Color, Color, float) override {}
  void text(int x, int y, const char* s) override { in(x, y, 6 * (int)strlen(s), 8); std::string& t = txt[{y, x}]; t = s + (t.size() > strlen(s) ? t.substr(strlen(s)) : ""); }   // (over what was there)
  int textWidth(const char* s) override { return 6 * (int)strlen(s); }
  int fontHeight() override { return 8; }
  bool has(const char* s) { for (auto& t : txt) if (t.second.find(s) != std::string::npos) return true; return false; }
  void show() { for (auto& t : txt) printf("  %3d,%3d %s\n", t.first.first, t.first.second, t.second.c_str()); }
} scr;
struct Keys : Input {
  bool tm = false;
  void update() override {}
  Nav next() override { return Nav::NONE; }
  void setTextMode(bool on) override { tm = on; }
  bool textMode() const override { return tm; }
} kb;
static Board brd;
Board& board() { brd.caps = CAP_LORA | CAP_SD | CAP_KEYBOARD; brd.input = &kb; brd.display = &scr; return brd; }

// ---- the air: what each side sent, and when it arrives at the other
struct Frame { std::vector<uint8_t> b; uint32_t at; };
static std::deque<Frame> toUs, toPeer;
static bool capThere = true, isUp = false;
static uint32_t endsAt = 0, seq = 0;
namespace meshradio {
static MtRadioPlan pl;
bool begin(const MtRadioPlan& p, bool) { pl = p; return isUp = capThere; }
void end() { isUp = false; }
bool up() { return isUp; }
const char* why() { return isUp ? "" : "LoRa cap not found"; }
bool busy() { return isUp && (int32_t)(endsAt - millis()) > 0; }
bool send(const uint8_t* f, int n) { CHECK(!busy()); endsAt = millis() + mtFrameAirMs(n, pl.sf, pl.bwKhz, pl.cr); toPeer.push_back({{f, f + n}, endsAt}); seq++; return true; }
int receive(uint8_t* b, int cap, int* rssi, float* snr) {
  if (!isUp || busy() || toUs.empty() || (int32_t)(toUs.front().at - millis()) > 0) return 0;
  const Frame f = toUs.front(); toUs.pop_front();
  if ((int)f.b.size() > cap) return -1;
  memcpy(b, f.b.data(), f.b.size()); *rssi = -60; *snr = 8; return (int)f.b.size();
}
bool channelBusy(bool) { return false; }
int noise(uint8_t* o, int n) { for (int i = 0; i < n; i++) o[i] = (uint8_t)esp_random(); return n; }
bool dutyLimited() { return false; }
bool dutyAllows(int, bool) { return true; }
uint32_t dutyUsedMs() { return 0; }
Sent lastSent() { return {seq, 0, 0, true}; }
uint32_t sentCount() { return seq; }
uint32_t damaged() { return 0; }
uint32_t scans() { return 0; }
uint32_t scansBusy() { return 0; }
}  // namespace meshradio
}  // namespace evil
using namespace evil;

// ---- the other node: the core alone, with a key of its own
static MtMesh P;
static uint32_t peerFree = 0;
static const uint32_t PEER = 0x9abc0001;
static void peerPoll() {
  uint8_t b[256];
  while (!isUp && !toUs.empty() && (int32_t)(toUs.front().at - simMs) <= 0) toUs.pop_front();   // nobody listens: gone
  while (!toPeer.empty() && (int32_t)(toPeer.front().at - simMs) <= 0) { const Frame f = toPeer.front(); toPeer.pop_front(); mtmOnFrame(&P, f.b.data(), (int)f.b.size(), -60, 8, simMs, 0); }
  if ((int32_t)(peerFree - simMs) > 0) return;
  const int n = mtmNextTx(&P, simMs, 0, b, sizeof(b));
  if (n > 0) { const uint32_t air = mtFrameAirMs(n, 11, 250, 5); peerFree = simMs + air + 100; toUs.push_back({{b, b + n}, simMs + air}); }
  mtmTick(&P, simMs);
}

static MeshtasticModule* mod = nullptr;
static bool openIt() { mod = new MeshtasticModule(); Context c{scr, Nav::NONE, 0, 0}; const bool ok = mod->enter(c); if (!ok) { delete mod; mod = nullptr; } return ok; }
static Tick step(Nav n = Nav::NONE, char k = 0) { Context c{scr, n, 0, k}; meshservice::pump(); const Tick t = mod->loop(c); peerPoll(); simMs += 10; return t; }
static void run(uint32_t ms) { const uint32_t t0 = simMs; while (simMs - t0 < ms) step(); }
static void closeIt() { Context c{scr, Nav::NONE, 0, 0}; mod->exit(c); delete mod; mod = nullptr; CHECK(!kb.tm); }
static void type(const char* s) { for (; *s; s++) step(Nav::NONE, *s); }
static int count(const std::string& s, const std::string& w) { int n = 0; for (size_t p = 0; (p = s.find(w, p)) != std::string::npos; p += w.size()) n++; return n; }
static std::vector<std::string> texts(const char* path) {
  std::vector<std::string> v; std::istringstream f(slurp(path)); std::string l; MtChat c;
  while (std::getline(f, l)) if (mtsChatParse(l.c_str(), &c)) v.push_back(c.text);
  return v;
}
static const MtChat* peerHas(const char* t) { for (int i = 0; i < P.nChat; i++) if (!strcmp(P.chat[i].text, t)) return &P.chat[i]; return nullptr; }

// Frames of Evil without the module: the menu, or a tool whose own loop only asks the keyboard.
static bool stoodStill = true;
static void background(uint32_t ms, bool tool = false) {
  const uint32_t t0 = simMs;
  while (simMs - t0 < ms) { const uint32_t a = simMs; if (tool) meshservice::pumpFromInput(); else meshservice::pump(); if (simMs != a) stoodStill = false; peerPoll(); simMs += 10; }
}
static int stateOf(const char* t) { const MtChat* c = peerHas(t); return c ? c->state : -1; }
static bool onCard(const char* t) { for (auto& x : texts("/meshtastic/chat.txt")) if (x == t) return true; return false; }
static std::string bar(bool* alert, bool* good) { char b[8] = ""; return meshservice::taskbar(b, sizeof(b), alert, good) ? b : ""; }

int main(int, char** argv) {
  root = argv[1];
  wipe();
  mtmInit(&P, PEER, "Peer node", "PEER", simMs, 777);
  uint8_t pk[32]; for (auto& b : pk) b = (uint8_t)esp_random(); x25519Clamp(pk); mtmSetKeys(&P, pk, 99);

  // 1. a fresh card: a key is made once, kept in both places, and is the same next time
  CHECK(openIt());
  run(300);
  std::string keyFile; char kp[48];
  { DIR* d = opendir(at("/meshtastic").c_str()); while (dirent* e = readdir(d)) if (!strncmp(e->d_name, "key_", 4)) keyFile = e->d_name; closedir(d); }
  snprintf(kp, sizeof(kp), "/meshtastic/%s", keyFile.c_str());
  CHECK(keyFile.size() == 16 && nvsKey.size() == 32);
  const std::string key1 = slurp(kp), nvs1 = nvsKey;
  CHECK(key1.size() == 70 && key1.compare(0, 5, "PRIV:") == 0);
  step(Nav::NONE, 'i'); CHECK(scr.has("NIGHTSIGNAL 1.3") && scr.has("on, 0 keys") && scr.has("US LongFast 906.875"));
  step(Nav::BACK);
  closeIt();
  nvsKey.clear();                                   // 2. a full flash wiped the Cardputer's own copy
  CHECK(openIt()); closeIt();
  CHECK(nvsKey == nvs1 && slurp(kp) == key1);
  nvsKey.clear(); spill(kp, "PRIV:12zz\n");         // 3. an unreadable key file: left alone, private messages off
  CHECK(openIt()); run(12000); step(Nav::NONE, 'i'); CHECK(scr.has("off: key file unreadable")); closeIt();
  CHECK(slurp(kp) == "PRIV:12zz\n" && nvsKey.empty());
  spill(kp, key1); nvsKey = nvs1;

  // 4. talking with the other node
  CHECK(openIt());
  run(60000);                                       // cards and keys go round
  const uint32_t us = meshnode::mesh()->myNum;
  CHECK(mtmPkiFor(&P, us) && mtmPkiFor(meshnode::mesh(), PEER));
  mtmSendText(&P, "hello all", MT_BROADCAST, simMs, 0, 0);
  run(8000);
  CHECK(scr.has("1 new") && scr.has("Peer node: hello all")); CHECK(beeps == 1);
  step(Nav::SELECT); step(); CHECK(scr.has("hello all") && scr.has("CHANNEL 0 LongFast"));
  step(Nav::SELECT); CHECK(kb.tm); type("hi, from; us/."); step(Nav::NONE, 'x'); step(Nav::NONE, '\b'); step(Nav::SELECT); CHECK(!kb.tm);
  run(8000); CHECK(peerHas("hi, from; us/."));
  step(Nav::NONE, 'n'); step(); CHECK(scr.has("WRITE TO:") && scr.has("Peer node"));
  type("pee"); step(); CHECK(scr.has("WRITE TO: pee_")); step(Nav::SELECT); CHECK(kb.tm && scr.has("PRIVATE: Peer node"));
  type("a secret"); step(Nav::SELECT); run(20000);
  CHECK(peerHas("a secret") && peerHas("a secret")->pki); CHECK(scr.has("+ you: a secret"));
  CHECK(meshnode::mesh()->chat[meshnode::mesh()->nChat - 1].state == MTC_DELIVERED);
  mtmSendText(&P, "secret back", us, simMs, 0, 0); run(20000);
  CHECK(scr.has("secret back")); CHECK(P.chat[P.nChat - 1].state == MTC_DELIVERED);
  step(Nav::NONE, 'r'); type("an answer"); step(Nav::SELECT); run(20000); CHECK(peerHas("an answer") && peerHas("an answer")->replyId);
  step(Nav::NONE, '+'); run(20000); CHECK(P.chat[P.nChat - 1].reaction && P.chat[P.nChat - 1].from == us);
  step(Nav::BACK);

  // 5. more texts than memory holds: all of them on the card, each once in the file of older ones, and read page by page
  for (int i = 0; i < 40; i++) { char t[24]; snprintf(t, sizeof(t), "text no %02d", i); mtmSendText(&P, t, MT_BROADCAST, simMs, 0, 0); run(9000); }
  CHECK(meshnode::mesh()->nChat == MT_CHAT);
  step(Nav::DOWN); step(Nav::UP); step(Nav::UP); step(Nav::UP);
  while (!scr.has("LongFast")) step(Nav::DOWN);
  for (int i = 0; i < 3 && !scr.has("CHANNEL 0"); i++) { step(Nav::SELECT); if (!scr.has("CHANNEL 0")) { step(Nav::BACK); step(Nav::UP); } }
  CHECK(scr.has("CHANNEL 0") && scr.has("text no 39"));
  std::set<std::string> seen;
  for (int i = 0; i < 120; i++) { for (int k = 0; k < 40; k++) { char t[24]; snprintf(t, sizeof(t), "text no %02d", k); if (scr.has(t)) seen.insert(t); } step(Nav::UP); if (scr.has("the first message")) break; }
  for (int k = 0; k < 40; k++) { char t[24]; snprintf(t, sizeof(t), "text no %02d", k); if (scr.has(t)) seen.insert(t); }
  CHECK(scr.has("the first message") && seen.size() == 40, "%d of 40 seen", (int)seen.size());
  for (int i = 0; i < 40 && !scr.has("CHANNEL 0"); i++) step(Nav::DOWN);
  CHECK(scr.has("CHANNEL 0"));
  step(Nav::BACK); CHECK(step(Nav::BACK) == Tick::DONE); closeIt();
  { std::string all; std::map<std::string, int> older; for (auto& t : texts("/nightsignal/mtchat.txt")) older[t]++;
    std::set<std::string> any; for (auto& t : older) { CHECK(t.second == 1, "%s kept %d times", t.first.c_str(), t.second); any.insert(t.first); }
    for (auto& t : texts("/meshtastic/chat.txt")) any.insert(t);
    int n = 0; for (auto& t : any) n += t.compare(0, 8, "text no ") == 0;
    CHECK(n == 40, "%d of 40 on the card", n); CHECK(texts("/meshtastic/chat.txt").size() == (size_t)MT_CHAT); }
  const size_t oldN = texts("/nightsignal/mtchat.txt").size();
  CHECK(openIt()); run(2000); closeIt();
  CHECK(texts("/nightsignal/mtchat.txt").size() == oldN, "opening again kept texts twice");

  // 6. NightSignal's files: 32 texts, 64 nodes with their extra lines; a visit here loses none
  wipe(); spill(kp, key1);
  { std::string c, n; char l[MTS_LINE_MAX];
    for (int i = 0; i < 32; i++) { MtChat m; memset(&m, 0, sizeof(m)); m.from = PEER; m.to = MT_BROADCAST; m.id = 1000u + (uint32_t)i; m.unixT = 1790000000u + (uint32_t)i; snprintf(m.text, sizeof(m.text), "ns %02d", i); mtsChatLine(&m, l, sizeof(l)); c += l; c += "\n"; }
    for (int i = 0; i < 64; i++) { MtNodeRec r; memset(&r, 0, sizeof(r)); r.num = 0x1000u + (uint32_t)i; r.hasUser = true; r.restored = true; r.heardUnix = 1790000000u - (uint32_t)i; snprintf(r.longName, sizeof(r.longName), "Node %02d", i); snprintf(r.shortName, sizeof(r.shortName), "N%02d", i); r.flags = i == 63 ? MT_NF_MUTED : 0; r.ch = 0; mtsNodeLine(&r, l, sizeof(l)); n += l; n += "\n"; if (mtsNodeFlagLine(&r, l, sizeof(l)) > 0) { n += l; n += "\n"; } }
    spill("/meshtastic/chat.txt", c); spill("/meshtastic/nodes.txt", n); }
  const std::string flagsBefore = std::to_string(count(slurp("/meshtastic/nodes.txt"), "\n"));
  CHECK(openIt()); CHECK(meshnode::mesh()->nNodes == MT_NODES);
  mtmSendText(&P, "one more", MT_BROADCAST, simMs, 0, 0); run(20000); closeIt();
  { std::set<std::string> any; for (auto& t : texts("/nightsignal/mtchat.txt")) any.insert(t); for (auto& t : texts("/meshtastic/chat.txt")) any.insert(t);
    int n = 0; for (auto& t : any) n += t.compare(0, 3, "ns ") == 0; CHECK(n == 32 && any.count("one more"), "%d of 32", n);
    std::istringstream f(slurp("/meshtastic/nodes.txt")); std::string l; MtNodeRec r; std::set<uint32_t> nums; uint32_t a; uint8_t v; int flags = 0;
    while (std::getline(f, l)) { if (mtsNodeParse(l.c_str(), &r)) CHECK(nums.insert(r.num).second); else if (mtsNodeFlagParse(l.c_str(), &a, &v)) flags++; }
    CHECK(nums.size() == 64 && nums.count(PEER) && flags == 1, "%d nodes, %d marked (%s lines before)", (int)nums.size(), flags, flagsBefore.c_str()); }

  // 7. a card that takes nothing more: the old files stay whole
  const std::string n0 = slurp("/meshtastic/nodes.txt"), c0 = slurp("/meshtastic/chat.txt"), k0 = slurp("/meshtastic/keys.txt");
  CHECK(count(k0, "9abc0001 ") == 1);
  const long rooms[] = {0, 40, 700};
  for (int i = 0; i < 6; i++) {
    const long room = rooms[i % 3];
    cardLies = i > 2;
    CHECK(openIt()); mtmSendText(&P, "to a full card", MT_BROADCAST, simMs, 0, 0); cardRoom = room; run(15000); closeIt(); cardRoom = -1;
    CHECK(slurp("/meshtastic/nodes.txt") == n0 && slurp("/meshtastic/chat.txt") == c0 && slurp("/meshtastic/keys.txt") == k0 && slurp(kp) == key1, "room %ld, %s", room, cardLies ? "lying" : "honest");
    cardLies = false;
  }
  // 8. a battery lost between the two steps of a save: only the new file is there
  rename(at("/meshtastic/chat.txt").c_str(), at("/meshtastic/chat.txt.tmp").c_str());
  CHECK(openIt()); CHECK(meshnode::mesh()->nChat == MT_CHAT); closeIt();
  // 9. no cap: it opens, says so, and nothing is sent; leaving gives everything back (Linux: the sanitizer tells of a leak)
  capThere = false; CHECK(openIt()); step(); CHECK(scr.has("LoRa cap not found")); step(Nav::SELECT); step(Nav::SELECT); type("x"); step(Nav::SELECT); CHECK(scr.has("the radio is not on")); step(Nav::BACK); closeIt();
  // ---- the background service: from here on no screen is open unless it says so
  capThere = true; serviceOn = 1;
  bool alert, good;
  // 10. no key anywhere: not started, and no key is made; a crash at start is not repeated; the switch
  { const std::string nv = nvsKey; nvsKey.clear(); unlink(at(kp).c_str());
    meshservice::begin(); background(12000); CHECK(!meshservice::running() && nvsKey.empty() && !there(kp)); CHECK(bar(&alert, &good) == "M:-" && alert);
    nvsKey = nv; spill(kp, key1); }
  serviceOn = 0; meshservice::begin(); background(12000); CHECK(!meshservice::running()); CHECK(bar(&alert, &good).empty()); serviceOn = 1;
  // 11. power on: it listens, acknowledges, stores and tells, with nothing opened
  meshservice::begin(); CHECK(meshservice::running() && HardwareSerial::open == 1); background(60000);
  CHECK(meshservice::unread() == 0 && bar(&alert, &good) == "M:0" && !alert && !good);
  int b0 = beeps;
  mtmSendText(&P, "nobody looks", us, simMs, 0, 0); background(12000);
  CHECK(stateOf("nobody looks") == MTC_DELIVERED && peerHas("nobody looks")->pki); CHECK(onCard("nobody looks")); CHECK(beeps == b0 + 1);
  CHECK(meshservice::unread() == 1 && bar(&alert, &good) == "M:1" && good);
  CHECK(meshservice::banner() && strstr(meshservice::banner(), "new from Peer node"), "%s", meshservice::banner() ? meshservice::banner() : "none"); background(6000); CHECK(!meshservice::banner());
  // 12. another tool: its GPS port is free, and one that never leaves its own loop still lets the node work
  CHECK(!meshservice::toolStarts("Other", 0, 40) && HardwareSerial::open == 0);
  mtmSendText(&P, "in a tool", us, simMs, 0, 0); background(12000, true); CHECK(stateOf("in a tool") == MTC_DELIVERED && onCard("in a tool") && beeps == b0 + 2);
  CHECK(stoodStill, "the node kept the tool waiting");
  const unsigned long heard = meshnode::mesh()->heardFrames;
  mtmSendText(&P, "not now", us, simMs, 0, 0);
  stackSpare = 4000; background(6000, true); stackSpare = 6000; taskNow = 2; background(6000, true); taskNow = 1;   // little stack; another task
  CHECK(meshnode::mesh()->heardFrames == heard);
  meshservice::toolEnds(); CHECK(HardwareSerial::open == 1); background(60000); CHECK(stateOf("not now") == MTC_DELIVERED);
  // 13. a tool that needs the memory: the node goes, everything saved, and is back at the menu; the sender's tries bridge it
  const int un = meshservice::unread(); CHECK(un == 3);
  ESP.freeNow = 60000; CHECK(!meshservice::toolStarts("Fits", CAP_WIFI, 55)); meshservice::toolEnds();
  CHECK(meshservice::toolStarts("Big", 0, 60) && !meshservice::running() && HardwareSerial::open == 0);
  mtmSendText(&P, "while away", us, simMs, 0, 0); background(20000); CHECK(!meshservice::running() && stateOf("while away") != MTC_DELIVERED);
  meshservice::toolEnds(); background(12000); CHECK(!meshservice::running(), "started with too little memory");
  ESP.freeNow = 100000; background(6000); CHECK(meshservice::running()); background(240000); CHECK(stateOf("while away") == MTC_DELIVERED && onCard("while away"));
  CHECK(meshservice::unread() == un + 1, "unread marks lost: %d", meshservice::unread());
  ESP.freeNow = 45000; CHECK(meshservice::toolStarts("WiFi tool", CAP_WIFI, 16)); meshservice::toolEnds(); ESP.freeNow = 100000; background(6000);
  ESP.freeNow = 45000; wifiMode = 1; CHECK(!meshservice::toolStarts("WiFi tool", CAP_WIFI, 16)); meshservice::toolEnds(); wifiMode = 0;
  ESP.freeNow = 15000; background(2000); CHECK(!meshservice::running() && meshservice::banner() && strstr(meshservice::banner(), "paused")); ESP.freeNow = 57000; background(12000); CHECK(!meshservice::running()); ESP.freeNow = 100000; background(6000); CHECK(meshservice::running());
  // 14. the screens are a view: the same node, the texts already there, and it goes on when they close
  { const MtMesh* m = meshnode::mesh(); CHECK(!meshservice::toolStarts("NightSignal", 0, 8) && HardwareSerial::open == 1); CHECK(openIt() && meshnode::mesh() == m); run(100);
    CHECK(scr.has(" new")); step(Nav::DOWN); step(Nav::SELECT); step(); CHECK(scr.has("while away") && meshservice::unread() == 0);
    closeIt(); meshservice::toolEnds(); CHECK(meshservice::running() && meshnode::mesh() == m); }
  const std::string logBefore = serialLog;
  // 15. a list on the card that does not open is not replaced by a shorter one
  { const std::string l = slurp("/meshtastic/nodes.txt"); CHECK(count(l, "\n") > MT_NODES + 20); wontOpen = "/meshtastic/nodes.txt"; serialLog.clear();
    mtmSendText(&P, "makes a save due", MT_BROADCAST, simMs, 0, 0); background(400000);
    CHECK(serialLog.find("NOT all written") != std::string::npos && slurp("/meshtastic/nodes.txt") == l); wontOpen.clear(); }
  // 16. switched off and on in Settings; a crash just after a start, but not one long after it, keeps it off; SD on USB
  serviceOn = 0; background(1100); CHECK(!meshservice::running());
  serviceOn = 1; meshservice::begin(); background(25000); serviceOn = 0; background(1100); serviceOn = 1; resetReason = ESP_RST_PANIC;
  meshservice::begin(); CHECK(meshservice::running(), "a crash long after the start");
  serviceOn = 0; background(1100); serviceOn = 1; meshservice::begin(); background(8000); CHECK(!meshservice::running(), "a crash at start, and started again"); CHECK(!openIt() && scr.has("crashed at start"));
  meshservice::blockUntilRestart("SD on USB"); background(20000); CHECK(!meshservice::running()); CHECK(!openIt() && scr.has("SD on USB"));
  // nothing private in the serial log
  char hex[65]; for (int i = 0; i < 32; i++) snprintf(hex + 2 * i, 3, "%02x", (uint8_t)nvs1[(size_t)i]);
  serialLog += logBefore; CHECK(serialLog.find(hex) == std::string::npos && serialLog.find("secret") == std::string::npos);
  wipe();
  printf("module test: %d checks, %d failed\n", checks, bad);
  return bad != 0;
}
