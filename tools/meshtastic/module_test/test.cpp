// The whole module (screens, node, core) run on the computer: its keys pressed, its screen read, its files on a card that is
// a folder, and in place of the radio a pipe to a second node (the core alone). Not covered: meshradio.cpp, the real card,
// the real memory. Run by run.sh.
#include "host.h"
#include "core/scratch.h"

namespace evil {
// ---- the air: what each side sent, and when it arrives at the other
struct Frame { std::vector<uint8_t> b; uint32_t at; };
static std::deque<Frame> toUs, toPeer;
static bool capThere = true, isUp = false;
static bool rising = false;
static uint32_t endsAt = 0, seq = 0;
// Two relays between the nodes, as Meshtastic's are: the second passes a packet on once, so a repeat under the same id ends
// there. Of the packets to one node, the first `lose` are lost after it. Ours are written down: id, and when.
static bool twoRelays = false;
struct Way { std::set<uint32_t> passed; int lose = 0; bool cut = false; } wayOut, wayIn;
static std::vector<std::pair<uint32_t, uint32_t>> tries;   // id, ms since the card was last written
static std::vector<uint8_t> lastOut;               // our last frame, as it went out
static uint32_t le32(const uint8_t* b) { return b[0] | b[1] << 8 | b[2] << 16 | (uint32_t)b[3] << 24; }
static bool arrives(Way& w, const uint8_t* f) {
  if (!twoRelays || le32(f) == MT_BROADCAST) return true;
  if (w.cut || !w.passed.insert(le32(f + 8)).second) return false;
  if (w.lose > 0) { w.lose--; return false; }
  return true;
}
namespace meshradio {
static MtRadioPlan pl;
void begin(const MtRadioPlan& p, bool) { pl = p; isUp = false; rising = true; }
Bring bring() { rising = false; return (isUp = capThere) ? Bring::UP : Bring::FAILED; }
bool bringing() { return rising; }
void end() { isUp = rising = false; }
bool up() { return isUp; }
const char* why() { return isUp ? "" : "LoRa cap not found"; }
bool busy() { return isUp && (int32_t)(endsAt - millis()) > 0; }
bool send(const uint8_t* f, int n) { CHECK(!busy()); lastOut.assign(f, f + n); endsAt = millis() + mtFrameAirMs(n, pl.sf, pl.bwKhz, pl.cr); if (le32(f) != MT_BROADCAST) tries.push_back({le32(f + 8), simMs - wroteMs}); if (arrives(wayOut, f)) toPeer.push_back({{f, f + n}, endsAt}); seq++; return true; }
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
Sent lastSent() { return {seq, 0, 0, nullptr}; }
const char* takeNote() { return nullptr; }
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
  if (n > 0) { const uint32_t air = mtFrameAirMs(n, 11, 250, 5); peerFree = simMs + air + 100; if (arrives(wayIn, b)) toUs.push_back({{b, b + n}, simMs + air}); }
  mtmTick(&P, simMs);
}

static MeshtasticModule* mod = nullptr;
static bool openIt() { mod = new MeshtasticModule(); Context c{scr, Nav::NONE, 0, 0}; const bool ok = mod->enter(c); if (!ok) { delete mod; mod = nullptr; } for (int i = 0; ok && i < 3000 && !meshservice::running(); i++) { meshservice::pump(); simMs++; } return ok; }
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
  step(Nav::NONE, 'i'); CHECK(scr.has("NIGHTSIGNAL 1.6") && scr.has("on, 0 keys") && scr.has("US LongFast 906.875"));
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
  meshservice::begin(); background(300); CHECK(meshservice::running() && HardwareSerial::open == 1); background(60000);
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
  // little stack (5000: less than a turn can need), an address that is not on the stack at all, another task: the node waits
  for (long spare : {4000l, 5000l, -4000l}) { stackSpare = spare; background(3000, true); background(1000); CHECK(meshnode::mesh()->heardFrames == heard, "with %ld", spare); }
  stackSpare = 6000; taskNow = 2; background(6000, true); taskNow = 1; CHECK(meshnode::mesh()->heardFrames == heard);
  meshservice::toolEnds(); CHECK(HardwareSerial::open == 1); background(60000); CHECK(stateOf("not now") == MTC_DELIVERED);
  // 13. a tool that needs the memory: the node goes, everything saved, and is back at the menu; the sender's tries bridge it
  const int un = meshservice::unread(); CHECK(un == 3);
  ESP.freeNow = 60000; CHECK(!meshservice::toolStarts("Fits", CAP_WIFI, 55)); meshservice::toolEnds();
  CHECK(meshservice::toolStarts("Big", 0, 60) && !meshservice::running() && HardwareSerial::open == 0);
  mtmSendText(&P, "while away", us, simMs, 0, 0); background(20000); CHECK(!meshservice::running() && stateOf("while away") != MTC_DELIVERED);
  meshservice::toolEnds(); background(12000); CHECK(!meshservice::running(), "started with too little memory");
  ESP.freeNow = 100000; for (int i = 0; i < 600 && !meshservice::running(); i++) background(10);
  CHECK(meshservice::running());
  { uint32_t s = 0; bool q; CHECK(mtmLastHeard(meshnode::mesh(), PEER, simMs, 0, &s, &q) && s >= 20 && s < 600, "last heard lost in a pause (%u s)", s); }
  background(240000); CHECK(stateOf("while away") == MTC_DELIVERED && onCard("while away"));
  CHECK(meshservice::unread() == un + 1, "unread marks lost: %d", meshservice::unread());
  ESP.freeNow = 45000; CHECK(meshservice::toolStarts("WiFi tool", CAP_WIFI, 16)); meshservice::toolEnds(); ESP.freeNow = 100000; background(6000);
  ESP.freeNow = 45000; wifiMode = 1; CHECK(!meshservice::toolStarts("WiFi tool", CAP_WIFI, 16)); meshservice::toolEnds(); wifiMode = 0;
  ESP.freeNow = 15000; background(2000); CHECK(!meshservice::running() && meshservice::banner() && strstr(meshservice::banner(), "paused")); ESP.freeNow = 57000; background(12000); CHECK(!meshservice::running()); ESP.freeNow = 100000; background(6000); CHECK(meshservice::running());
  // 14. the screens are a view: the same node, the texts already there, and it goes on when they close
  { const MtMesh* m = meshnode::mesh(); CHECK(!meshservice::toolStarts("NightSignal", 0, 8) && HardwareSerial::open == 1); CHECK(openIt() && meshnode::mesh() == m); run(100);
    CHECK(scr.has(" new")); step(Nav::DOWN); step(Nav::SELECT); step(); CHECK(scr.has("while away") && meshservice::unread() == 0);
    closeIt(); meshservice::toolEnds(); CHECK(meshservice::running() && meshnode::mesh() == m); }
  // 14b. past a second relay (NightGlass 1.47.1): a later try under a new packet id gets there, is shown once, and is confirmed
  { MtMesh* m = meshnode::mesh(); const char* why = "";
    const auto ours = [&](const char* t) { int n = 0; for (int i = 0; i < m->nChat; i++) n += !strcmp(m->chat[i].text, t); return n; };
    const auto theirs = [&](const char* t) { int n = 0; for (int i = 0; i < P.nChat; i++) n += !strcmp(P.chat[i].text, t); return n; };
    const auto rec = [&]() -> MtNodeRec* { for (int i = 0; i < m->nNodes; i++) if (m->nodes[i].num == PEER) return &m->nodes[i]; return nullptr; };
    CHECK(rec() && rec()->again, "forgotten in a pause: it does not know that the other node understands");
    twoRelays = true; tries.clear(); wayOut.lose = 1;
    CHECK(meshnode::sendText("over two relays", PEER, 0, 0, false, &why)); background(90000);
    CHECK(theirs("over two relays") == 1 && ours("over two relays") == 1 && m->chat[m->nChat - 1].state == MTC_DELIVERED, "%d there, state %d", theirs("over two relays"), m->chat[m->nChat - 1].state);
    CHECK(tries.size() >= 2 && tries[0].first != tries[1].first, "%d tries", (int)tries.size());
    CHECK(slurp("/meshtastic/log.txt").find(", as id ") != std::string::npos);
    const int un = meshservice::unread();            // the other way: our acknowledgement is lost, theirs comes again
    wayOut.lose = 1; mtmSendText(&P, "back over two", us, simMs, 0, 0); background(90000);
    CHECK(ours("back over two") == 1 && meshservice::unread() == un + 1 && stateOf("back over two") == MTC_DELIVERED, "shown %d times, state %d", ours("back over two"), stateOf("back over two"));
    // to any other node every try keeps the text's id; and no file is written by itself in the second before a try
    wayIn.cut = wayOut.cut = true; int late = 0, close = 0; uint32_t wrote0 = wroteMs; int writes = 0;
    for (int k = 0; k < 6; k++) {
      tries.clear(); rec()->again = false;
      CHECK(meshnode::sendText("to a stock node", PEER, 0, 0, false, &why));
      for (int i = 0; i < 3000 && mtmTextWaits(m, false); i++) { if (i % 3 == k % 3) mtmSendText(&P, "chatter", MT_BROADCAST, simMs, 0, 0); background(1000 + 70 * (uint32_t)k); writes += wroteMs != wrote0; wrote0 = wroteMs; }
      std::set<uint32_t> ids; for (auto& t : tries) ids.insert(t.first);
      CHECK(ids.size() == 1 && tries.size() == (size_t)MT_TRIES_ALL, "%d ids in %d tries", (int)ids.size(), (int)tries.size());
      for (size_t i = 1; i < tries.size(); i++) { late++; close += tries[i].second < 1000; }
    }
    CHECK(close == 0 && writes > 100, "%d of %d tries right after a write to the card (%d writes)", close, late, writes);
    twoRelays = false; wayIn = wayOut = Way(); background(60000); }
  // 14c. is the other one on the air (NightGlass 1.49)? Last heard, and the path test
  { MtMesh* m = meshnode::mesh(); const char* why = "";
    const auto logHas = [&](const char* t) { return (slurp("/meshtastic/log_old.txt") + slurp("/meshtastic/log.txt")).find(t) != std::string::npos; };
    meshservice::toolStarts("NightSignal", 0, 8); CHECK(openIt());
    mtmSendText(&P, "are you there", us, simMs, 0, 0); run(20000); step(Nav::NONE, '\t'); step();
    CHECK(scr.has("PRIVATE: Peer node") && scr.has("heard ") && scr.has(" s ago") && scr.has("h=path test"));
    step(Nav::BACK); step(); CHECK(scr.has("heard <1m ago")); step(Nav::SELECT);
    step(Nav::NONE, 'h'); step(); CHECK(scr.has("PATH TO Peer node") && scr.has("asking"));
    run(20000); CHECK(scr.has("It is on the air") && scr.has("There: you > PEER 8.0") && scr.has("Back: PEER > you 8.0"));
    CHECK(P.traceAnswered == 1 && !(lastOut.empty()));
    step(Nav::SELECT); step(); CHECK(scr.has("again in") && P.traceAnswered == 1);
    step(Nav::BACK); step(); CHECK(scr.has("PRIVATE: Peer node")); step(Nav::NONE, 'h'); step(); CHECK(scr.has("answered") && m->path.state == MTPA_ANSWERED);   // the result is still there
    run(31000); CHECK(logHas("PATH TEST id ") && logHas("there: you > !9abc0001 8.0"));
    // nobody answers: first nobody is heard passing it on, then one relay is
    twoRelays = true; wayIn.cut = wayOut.cut = true; tries.clear();
    step(Nav::SELECT); run(3000); CHECK(scr.has("No relay heard passing it on yet") && tries.size() == 1, "%d sent", (int)tries.size());
    run(60000); CHECK(scr.has("no answer") && scr.has("No relay was heard") && tries.size() == 1, "asked %d times", (int)tries.size());
    CHECK(logHas("nobody heard passing it on"));
    step(Nav::SELECT); run(3000); CHECK(tries.size() == 2);
    { static MtAir a; static MtData d; MtKey k; mtDefaultKey(&k); MtRoute rt; uint8_t f[MT_FRAME_MAX];
      CHECK(mtAirDecode(lastOut.data(), (int)lastOut.size(), &a) && mtOpen(&k, a.chHash, &a, &d) && d.portnum == MT_PORT_TRACEROUTE && d.wantResponse && !a.wantAck && d.len == 0);
      a.hopLimit--; a.relay = 0x78; memset(&rt, 0, sizeof(rt)); mtRouteStep(&rt, true, 0, -5.25f, 0x4a11d278);
      d.len = mtRouteEncode(&rt, d.payload, sizeof(d.payload)); CHECK(mtSeal(&k, &a, &d)); const int n = mtAirEncode(&a, f, sizeof(f)); toUs.push_back({{f, f + n}, simMs + 500}); }
    run(3000); CHECK(scr.has("Got so far: you > !4a11d278 -5.2")); run(60000); CHECK(scr.has("Last seen at: you > !4a11d278 -5.2"));
    CHECK(logHas("last heard passed on: you > !4a11d278 -5.2"));
    // the radio off: not asked, and it says so; and never a channel
    isUp = capThere = false; run(500); step(Nav::SELECT); step(); CHECK(scr.has("the radio is not on") && m->path.state == MTPA_NO_ANSWER); capThere = true; run(31000); CHECK(isUp);
    step(Nav::BACK); CHECK(meshnode::sendText("no one there", PEER, 0, 0, false, &why)); run(100);
    for (int i = 0; i < 2000 && mtmTextWaits(m, false); i++) run(1000);
    run(1000); CHECK(scr.has("[no answer; heard "), "state %d", m->chat[m->nChat - 1].state); CHECK(logHas(" tries; it was heard "));
    CHECK(meshnode::sendText("halfway", PEER, 0, 0, false, &why)); run(3000);
    { std::vector<uint8_t> f = lastOut; f[12]--; f[15] = 0x78; toUs.push_back({f, simMs + 500}); }
    for (int i = 0; i < 2000 && mtmTextWaits(m, false); i++) run(1000);
    run(1000); CHECK(scr.has("[no answer]: no one there") && scr.has("[relayed, no answer yet; not"), "the newest without an answer, state %d", m->chat[m->nChat - 1].state);
    CHECK(logHas("stays relayed (a late ack still counts); it was "));
    twoRelays = false; wayIn = wayOut = Way();
    // on the page of older texts it stands without those words (what is drawn there is a copy)
    for (int i = 0; i < 20; i++) { char t[24]; snprintf(t, sizeof(t), "filler %02d", i); mtmSendText(&P, t, us, simMs, 0, 0); run(9000); }
    bool old = false; for (int i = 0; i < 60 && !old; i++) { step(Nav::UP); step(); old = scr.has("OLDER MESSAGES") && scr.has("halfway"); }
    CHECK(old && scr.has("[relayed, no answer yet]:") && !scr.has("; heard") && !scr.has("; not heard")); CHECK(logHas("HEARD !9abc0001: "));
    for (int i = 0; i < 60 && !scr.has("PRIVATE:"); i++) { step(Nav::DOWN); step(); }
    step(Nav::BACK); step(Nav::UP); while (!scr.has("CHANNEL 0")) { step(Nav::BACK); step(Nav::UP); step(Nav::SELECT); step(); }
    const uint32_t asked = m->path.id; step(Nav::NONE, 'h'); step(); CHECK(scr.has("CHANNEL 0") && m->path.id == asked && !scr.has("path test"));
    closeIt(); meshservice::toolEnds(); background(60000); }
  // 14d. the beep: how loud, and which messages make none (NightGlass 1.48); at both places it comes from
  { const char* const BELL = "help\a";
    const auto cfg = [](const char* k, int v) { storage().cfgSetInt(k, v); };
    const auto one = [&](bool open, uint32_t to, const char* t) {   // a message comes: how loud was its beep (0: none)?
      if (open) run(8000); else background(8000);
      const int b = beeps, un = meshservice::unread(); lastBeep = {};
      mtmSendText(&P, t, to, simMs, 0, 0);
      bool told = false;
      for (int i = 0; i < 2000; i++) { if (open) { step(); told |= scr.has("new from Peer"); } else { background(10, i % 2); if (const char* s = meshservice::banner()) told |= strstr(s, "new from Peer") != nullptr; } }
      CHECK(told && meshservice::unread() == un + 1, "a message without its banner or its count (%d, %d)", told, meshservice::unread() - un);
      CHECK(speaker == storage().cfgInt("volume", 180), "Evil's volume was not given back: %d", speaker);
      if (beeps == b) { CHECK(open || meshservice::bannerMuted()); return 0; }
      CHECK(beeps == b + 1 && lastBeep.hz == (strchr(t, 7) ? 2700 : 1900) && lastBeep.ms == (strchr(t, 7) ? 700 : 100) && (open || !meshservice::bannerMuted()));
      return lastBeep.vol; };
    const struct { int evil, vol, all, pub, priv, atPublic, atPrivate; } T[] = {
      {1, 4, 0, 0, 0, 180, 180}, {1, 2, 0, 0, 0, 90, 90}, {1, 0, 0, 0, 0, 0, 0}, {1, 4, 1, 0, 0, 0, 0}, {1, 4, 0, 1, 0, 0, 180}, {1, 4, 0, 0, 1, 180, 0},
      {1, 1, 0, 1, 1, 0, 0}, {0, 4, 0, 0, 0, 0, 0}, {1, 9, 0, 0, 0, 180, 180}};
    for (int open = 0; open < 2; open++) {
      if (open) { meshservice::toolStarts("NightSignal", 0, 8); CHECK(openIt()); step(Nav::NONE, 'i'); }   // (a page where nothing is read)
      for (auto& t : T) {
        cfg("soundOn", t.evil); cfg("mesh_volume", t.vol); cfg("mesh_mute_all", t.all); cfg("mesh_mute_public", t.pub); cfg("mesh_mute_private", t.priv);
        const int a = one(open, MT_BROADCAST, "to all"), b = one(open, us, "to you"), c = one(open, MT_BROADCAST, BELL), d = one(open, us, BELL);
        CHECK(a == t.atPublic && b == t.atPrivate, "row %d, open %d: %d and %d", (int)(&t - T), open, a, b);
        CHECK(c == 255 && d == 255, "an urgent one was not at full volume: row %d, open %d: %d and %d", (int)(&t - T), open, c, d);
        for (int i = 0; i < meshnode::mesh()->nChat; i++) meshnode::mesh()->chat[i].unread = false;
      }
      if (open) { closeIt(); meshservice::toolEnds(); }
    }
    // two before the sound is due: neither an urgent nor a sounding one is lost behind a later one that is muted
    cfg("mesh_volume", 4); cfg("mesh_mute_public", 1); cfg("mesh_mute_private", 0);
    for (const char* first : {BELL, "sounds"}) {
      background(20000); lastBeep = {}; const int b = beeps;
      std::vector<Frame> f;
      for (int k = 0; k < 2; k++) { mtmSendText(&P, k ? "muted" : first, k ? MT_BROADCAST : us, simMs, 0, 0); uint8_t x[256]; int n = 0; for (int i = 0; i < 900 && n <= 0; i++) { simMs += 10; n = mtmNextTx(&P, simMs, 0, x, sizeof(x)); } CHECK(n > 0); f.push_back({{x, x + n}, 0}); }
      for (auto& x : f) { x.at = simMs; toUs.push_back(x); }
      background(8000); CHECK(beeps == b + 1 && lastBeep.vol == (*first == 'h' ? 255 : 180) && lastBeep.hz == (*first == 'h' ? 2700 : 1900), "%d beeps, volume %d", beeps - b, lastBeep.vol); }
    // the page: what its keys change is on the card, among Evil's other settings, and is there after a restart
    for (const char* k : {"mesh_mute_all", "mesh_mute_public", "mesh_mute_private"}) cfg(k, 0);
    spill(CONFIG, "# mine\nvolume=100\nsoundOn=1\nmesh_service=1\nstartupImage=/a=b.jpg\n"); cfgRestart();
    meshservice::toolStarts("NightSignal", 0, 8); CHECK(openIt()); step(); CHECK(!scr.icons && !scr.has("no sound"));
    step(Nav::NONE, 'v'); step(); CHECK(scr.has("SOUND") && scr.has("4 of 4") && !scr.has("Evil's own sound is off"));
    int b = beeps; step(Nav::RIGHT); CHECK(beeps == b); step(Nav::LEFT); CHECK(beeps == b + 1 && lastBeep.vol == 70); step(Nav::LEFT); CHECK(lastBeep.vol == 50);
    run(300); CHECK(speaker == 100); step(Nav::SELECT); step(); CHECK(beeps == b + 3 && scr.has("2 of 4"));
    step(Nav::DOWN); step(Nav::DOWN); step(Nav::SELECT); step(); CHECK(scr.has("ON") && scr.has("Muted messages still show"));
    step(Nav::BACK); step(); CHECK(scr.icons == 1 && scr.has("no sound") && scr.has("v=sound"));
    CHECK(slurp(CONFIG) == "# mine\nvolume=100\nsoundOn=1\nmesh_service=1\nstartupImage=/a=b.jpg\nmesh_volume=2\nmesh_mute_public=1\n", "%s", slurp(CONFIG).c_str());
    closeIt(); meshservice::toolEnds(); meshnode::stop();
    cfgRestart(); meshservice::begin(); background(60000); CHECK(meshservice::running());
    CHECK(one(false, MT_BROADCAST, "to all") == 0 && one(false, us, "to you") == 50 && one(false, MT_BROADCAST, BELL) == 255);
    meshservice::toolStarts("NightSignal", 0, 8); CHECK(openIt()); step(Nav::NONE, 'i'); step(Nav::NONE, 'v'); step(); CHECK(scr.has("2 of 4") && scr.has("ON"));
    step(Nav::DOWN); step(Nav::SELECT); CHECK(slurp(CONFIG).find("mesh_mute_all=1\n") != std::string::npos); b = beeps; step(Nav::LEFT); CHECK(beeps == b);   // muted: not heard here either
    step(Nav::BACK); step(); CHECK(scr.has("NIGHTSIGNAL 1.6")); step(Nav::BACK); step(); CHECK(scr.has("Enter=open"));   // back the way it came
    cfg("mesh_mute_all", 0); step(Nav::DOWN); step(Nav::UP); while (!scr.has("CHANNEL 0")) { step(Nav::UP); step(Nav::SELECT); step(); if (!scr.has("CHANNEL 0")) step(Nav::BACK); } CHECK(scr.icons == 1);
    step(Nav::NONE, 'v'); cfg("soundOn", 0); step(); step(Nav::UP); step(); CHECK(scr.has("Evil's own sound is off")); step(Nav::BACK); step(); CHECK(scr.has("CHANNEL 0"));
    for (const char* k : {"mesh_mute_all", "mesh_mute_public"}) cfg(k, 0);
    cfg("soundOn", 1); cfg("mesh_volume", 4); step(Nav::NONE, 'x'); step(); CHECK(!scr.icons); closeIt(); meshservice::toolEnds();
    // a tool closes the node while the beep sounds: the speaker is given back all the same
    mtmSendText(&P, BELL, us, simMs, 0, 0); b = beeps; for (int i = 0; i < 3000 && beeps == b; i++) background(10);
    meshsound::beep(20, false); CHECK(speaker == 255, "an urgent one turned down by the next"); background(200); CHECK(speaker == 255);
    CHECK(speaker == 255); CHECK(meshservice::toolStarts("Big", 0, 200)); background(900, true); CHECK(speaker == 100, "left at %d", speaker); meshservice::toolEnds(); background(12000); CHECK(meshservice::running()); }
  const std::string logBefore = serialLog;
  // 15. a list on the card that does not open is not replaced by a shorter one
  { const std::string l = slurp("/meshtastic/nodes.txt"); CHECK(count(l, "\n") > MT_NODES + 20); wontOpen = "/meshtastic/nodes.txt"; serialLog.clear();
    mtmSendText(&P, "makes a save due", MT_BROADCAST, simMs, 0, 0); background(400000);
    CHECK(serialLog.find("NOT all written") != std::string::npos && slurp("/meshtastic/nodes.txt") == l); wontOpen.clear(); }
  // 16. switched off and on in Settings; a crash just after a start, but not one long after it, keeps it off; SD on USB
  serviceOn = 0; background(1100); CHECK(!meshservice::running());
  serviceOn = 1; meshservice::begin(); background(25000); serviceOn = 0; background(1100); serviceOn = 1; resetReason = ESP_RST_PANIC;
  meshservice::begin(); background(300); CHECK(meshservice::running(), "a crash long after the start");
  serviceOn = 0; background(1100); serviceOn = 1; meshservice::begin(); background(8000); CHECK(!meshservice::running(), "a crash at start, and started again"); CHECK(!openIt() && scr.has("crashed at start"));
  meshservice::blockUntilRestart("SD on USB"); background(20000); CHECK(!meshservice::running()); CHECK(!openIt() && scr.has("SD on USB"));
  // nothing private in the serial log
  char hex[65]; for (int i = 0; i < 32; i++) snprintf(hex + 2 * i, 3, "%02x", (uint8_t)nvs1[(size_t)i]);
  serialLog += logBefore; CHECK(serialLog.find(hex) == std::string::npos && serialLog.find("secret") == std::string::npos);
  wipe();
  printf("work space used: %u\n", (unsigned)mtWorkUsed());
  printf("module test: %d checks, %d failed\n", checks, bad);
  return bad != 0;
}
