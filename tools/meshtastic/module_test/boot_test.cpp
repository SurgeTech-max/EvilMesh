// The start of the service with a radio that does not behave: the real service, node, meshradio.cpp and RadioLib, on an
// SX1262 that is simulated at its pins (chip select, reset, BUSY, DIO1, the SPI bytes). Every wait inside a call moves the
// clock, so what a call costs the main loop can be read off it. Run by run.sh.
#include "host.h"

#include "esp_timer.h"

using namespace evil;

struct Frozen {};                                   // one call kept the loop for over 5 minutes: on the device, for good
static uint32_t callFrom = 0, us = 0;
static void tick() {
  if (simTimerAt && (int32_t)(simMs - simTimerAt) >= 0) { simTimerAt = 0; simTimerCb(nullptr); }
  if (simMs - callFrom > 300000) throw Frozen{};
}
static void spend(uint32_t u) { us += u; if (us >= 1000) { simMs += us / 1000; us %= 1000; tick(); } }

// ---- the chip
enum Mode { GOOD, BUSY_STUCK, BUSY_IN_INIT, BUSY_AFTER_TX, SILENT, SLOW, BUS_LOCKED };
static Mode mode = GOOD;
static const int NSS = 5, DIO1 = 4, RST = 3, BUSY = 6;
static uint32_t resetMs = 0, irqs = 0, irqAt = 0, irqNext = 0, busyReads = 0;
static bool sent = false;
static int sends = 0, resets = 0;
static std::vector<uint8_t> cmd, simRx;             // simRx: a frame it heard
static std::map<int, uint8_t> regs;
static void irqNow() { if (irqNext && (int32_t)(simMs - irqAt) >= 0) { irqs |= irqNext; irqNext = 0; } }
void pinMode(int, int) {}
void digitalWrite(int pin, int level) {
  if (pin == RST && !level) { resets++; resetMs = simMs; irqs = irqNext = 0; sent = false; }
  if (pin != NSS) return;
  if (!level) { cmd.clear(); return; }
  if (cmd.empty() || mode == SILENT || mode == BUSY_STUCK) return;
  if (cmd[0] == 0x83) { sent = true; busyReads = 0; sends++; irqNext = 1; irqAt = simMs + 400; }
  if (cmd[0] == 0xC5) { irqNext = 0x80; irqAt = simMs + 20; }
  if (cmd[0] == 0x02) irqs = 0;
}
int digitalRead(int pin) {
  spend(2);
  irqNow();
  if (pin == DIO1) return irqs != 0;
  if (pin != BUSY) return 0;
  if (mode == BUSY_STUCK) return 1;
  if (mode == BUSY_IN_INIT) return regs.count(0x740) != 0;   // (from the first setting RadioLib writes)
  if (mode == SLOW) return simMs < 5700;            // (from power-on)
  if (mode == BUSY_AFTER_TX && sent) return ++busyReads > 1;   // (low right after the command, then high: RadioLib's launchMode() waits for it without a limit)
  return 0;
}
uint8_t simSpi(uint8_t out) {
  spend(5);
  irqNow();
  cmd.push_back(out);
  const size_t n = cmd.size() - 1;
  if (mode == SILENT) return 0;
  if (n == 0) return 0x22;
  if (cmd[0] == 0x0D && n >= 3) regs[cmd[1] * 256 + cmd[2] + (int)n - 3] = out;
  if (cmd[0] == 0x1D && n >= 4) { const int a = cmd[1] * 256 + cmd[2] + (int)n - 4; return a >= 0x320 && a < 0x326 ? (uint8_t)"SX1261"[a - 0x320] : regs.count(a) ? regs[a] : 0x14; }
  if (cmd[0] == 0x11 && n == 2) return 1;
  if (cmd[0] == 0x12 && n >= 2) return (uint8_t)(n == 2 ? irqs >> 8 : irqs);
  if (cmd[0] == 0x13 && n >= 2 && !simRx.empty()) return n == 2 ? (uint8_t)simRx.size() : 0;
  if (cmd[0] == 0x1E && n >= 3 && n - 3 < simRx.size()) return simRx[n - 3];
  if (cmd[0] == 0x17 && n >= 2) return 0;
  return n == 1 ? 0x22 : 0;
}
void simSpiLock() { while (mode == BUS_LOCKED) delay(1); }     // a lock nobody gives back

// ---- the main loop
static uint32_t longest = 0;
static bool frozen = false, restarted = false;
template <class T> static void call(T f) {
  callFrom = simMs;
  try { f(); } catch (Frozen&) { frozen = true; } catch (Restarted&) { restarted = true; simTimerAt = 0; }
  longest = std::max(longest, simMs - callFrom);
}
static int frames(uint32_t ms) {
  const uint32_t t0 = simMs;
  int n = 0;
  while (!frozen && !restarted && simMs - t0 < ms) { call([] { meshservice::pump(); }); simMs += 10; n++; }
  return n;
}
static void boot(Mode m) { mode = m; longest = 0; frozen = restarted = false; serialLog.clear(); unlink(at("/meshtastic/log.txt").c_str()); call([] { meshservice::begin(); }); }
static bool logged(const char* w) { return slurp("/meshtastic/log.txt").find(w) != std::string::npos; }
static const uint32_t HANDOFF = 300, HANDOFF_CARD = 3000;   // the most a tool may be kept waiting: a good card, a very slow one
static const uint32_t STEP = 700, UP_WITHIN = 15000;    // the service's own budgets (meshservice.cpp), and a frame's slack

static void scenario(const std::string& s) {
  if (s == "good") {
    boot(GOOD); frames(5000);
    CHECK(!frozen && meshservice::running() && meshradio::up(), "%s", serialLog.c_str());
    CHECK(longest <= STEP, "a call took %u ms", longest);
    for (const char* w : {"start:", "radio init", "radio up", "GPS", "listening"}) CHECK(logged(w), "'%s' is not in log.txt", w);
    frames(120000); CHECK(sends > 0 && meshradio::up() && longest <= STEP, "%d sends, longest %u ms", sends, longest);
  } else if (s == "slow") {
    boot(SLOW); frames(8000);
    CHECK(!frozen && meshservice::running() && meshradio::up() && longest <= STEP, "longest %u ms", longest);
  } else if (s == "stuck" || s == "silent" || s == "midway") {
    const Mode m = s == "stuck" ? BUSY_STUCK : s == "silent" ? SILENT : BUSY_IN_INIT;
    boot(m);
    const int n = frames(UP_WITHIN);
    CHECK(!frozen && n > 1000 && longest <= STEP, "a call kept the loop for %u ms; %d frames in 15 s", longest, n);
    CHECK(!meshservice::running(), "the service is still on");
    bool alert, good; char b[8]; CHECK(meshservice::taskbar(b, sizeof(b), &alert, &good) && alert && !strcmp(b, "M:-"));
    CHECK(logged("not started") && logged("radio"), "%s", slurp("/meshtastic/log.txt").c_str());
    longest = 0; mode = GOOD; frames(120000);
    CHECK(!frozen && !meshservice::running() && longest <= 50, "off until a restart: longest %u ms", longest);
    mode = m;                                       // opened by hand: the screens come, the loop goes on, BACK leaves
    MeshtasticModule mod; Context c{scr, Nav::NONE, 0, 0}; bool ok = false;
    call([&] { ok = mod.enter(c); }); CHECK(ok && longest <= STEP, "enter() took %u ms", longest);
    for (int i = 0; i < 500 && !frozen; i++) { call([&] { meshservice::pump(); mod.loop(c); }); simMs += 10; }
    CHECK(!frozen && longest <= STEP && scr.has("radio"), "longest %u ms", longest);
    c.nav = Nav::BACK; CHECK(mod.loop(c) == Tick::DONE); mod.exit(c); CHECK(!meshservice::running());
  } else if (s == "aftertx") {                      // up and well, until its first send
    boot(BUSY_AFTER_TX); const int n = frames(180000);
    CHECK(sends > 0, "it never sent"); CHECK(!frozen && longest <= STEP && n > 10000, "a call kept the loop for %u ms", longest);
  } else if (s == "diesup") {                       // up and well, then BUSY stays high
    boot(GOOD); frames(30000); CHECK(!frozen && meshradio::up()); mode = BUSY_STUCK; longest = 0; frames(180000);
    CHECK(!frozen && longest <= STEP && !meshradio::up(), "a call kept the loop for %u ms", longest);
    mode = GOOD; frames(60000); CHECK(meshradio::up(), "it did not come back");
  } else if (s == "slowcard") {                     // one step over its budget: off until a restart, the loop goes on
    slowOpens = 1000; slowMs = 900;
    call([] { meshservice::begin(); }); mode = GOOD; frames(3000); slowOpens = 0;
    CHECK(!frozen && !restarted && !meshservice::on()); CHECK(logged("off until a restart:") && logged(" took "), "%s", slurp("/meshtastic/log.txt").c_str());
    longest = 0; CHECK(frames(60000) == 6000 && !meshservice::on() && longest == 0);
    const char* why = ""; CHECK(!meshservice::openScreen(&why) && strstr(why, "off until a restart"));
  } else if (s == "longturn") {                     // up and well, then one turn of it takes over 4 s
    boot(GOOD); frames(3000); CHECK(meshservice::running()); slowOpens = 1; slowMs = 4500; const char* why; CHECK(meshnode::sendText("to all", MT_BROADCAST, 0, 0, false, &why)); for (int i = 0; i < 90 && slowOpens; i++) frames(10000);   // (it is saved once nothing is waiting)
   
    CHECK(!frozen && !restarted && !meshservice::on() && slowOpens == 0 && longest <= 4600, "%u ms", longest); CHECK(logged("a turn took"));
  } else if (s == "leave") {                        // opened by hand and left again half-way up: nothing on the card is touched
    spill("/meshtastic/nodes.txt", "as it was\n"); serviceOn = 0; boot(GOOD); CHECK(!meshservice::on());
    for (int i = 0; i < 12; i++) {
      MeshtasticModule mod; Context c{scr, Nav::NONE, 0, 0}; CHECK(mod.enter(c));
      for (int k = 0; k < i; k++) { call([&] { meshservice::pump(); mod.loop(c); }); simMs += 10; }
      CHECK(meshservice::running() || scr.has("starting:")|| i == 0);
      if (!meshservice::running()) { c.nav = Nav::BACK; CHECK(mod.loop(c) == Tick::DONE); }
      mod.exit(c); CHECK(!meshservice::on() && HardwareSerial::open == 0);
      if (!meshradio::up()) CHECK(i > 8 || slurp("/meshtastic/nodes.txt") == "as it was\n");
    }
  } else if (s == "bigfiles") {                     // long files on a slow card: read over many steps, all of it; left half-way, untouched
    std::string nodes, chat, keys; char l[MTS_LINE_MAX];
    for (int i = 0; i < 64; i++) {
      MtNodeRec r; memset(&r, 0, sizeof(r)); r.num = 0x1000u + (uint32_t)i; r.hasUser = r.restored = true; r.heardUnix = 1790000000u - (uint32_t)i;
      snprintf(r.longName, sizeof(r.longName), "Node %02d", i); snprintf(r.shortName, sizeof(r.shortName), "N%02d", i);
      if (mtsNodeLine(&r, l, sizeof(l)) > 0) nodes += std::string(l) + "\n";
      snprintf(l, sizeof(l), "%08x 0 ", 0x1000 + i); keys += l; for (int k = 0; k < 32; k++) { snprintf(l, sizeof(l), "%02x", (i * 5 + k * 3 + 1) & 255); keys += l; } keys += "\n";
    }
    for (int i = 0; i < 16; i++) { MtChat m; memset(&m, 0, sizeof(m)); m.from = 0x1001; m.to = MT_BROADCAST; m.id = 1000u + (uint32_t)i; m.unixT = 1790000000u; snprintf(m.text, sizeof(m.text), "old %02d", i); mtsChatLine(&m, l, sizeof(l)); chat += std::string(l) + "\n"; }
    const auto put = [&] { spill("/meshtastic/nodes.txt", nodes); spill("/meshtastic/chat.txt", chat); spill("/meshtastic/keys.txt", keys); };
    fs::File::cost = [](size_t n) { spend(100 * (uint32_t)n); };
    int half = 0;
    for (int stopAt = 1; stopAt < 400; stopAt++) {
      put(); boot(GOOD);
      for (int i = 0; i < stopAt && !meshservice::running(); i++) { call([] { meshservice::pump(); }); simMs += 10; }
      if (meshservice::running()) break;
      half++;
      meshservice::blockUntilRestart("left half-way");
      CHECK(slurp("/meshtastic/nodes.txt") == nodes && slurp("/meshtastic/chat.txt") == chat && slurp("/meshtastic/keys.txt") == keys, "after %d steps", stopAt);
    }
    CHECK(half > 20 && longest <= 150, "%d steps, longest %u ms", half, longest);
    const MtMesh* m = meshnode::mesh(); CHECK(m && m->nNodes == MT_NODES && m->nChat == 16 && !strcmp(m->chat[15].text, "old 15"));
    int have = 0; for (int i = 0; m && i < m->nNodes; i++) have += m->nodes[i].hasKey; CHECK(have == MT_NODES, "%d keys", have);
    meshservice::blockUntilRestart("next"); put(); unlink(at("/meshtastic/nodes.txt").c_str()); boot(GOOD); frames(8000);   // no node list: the keys are taken all the same
    have = 0; m = meshnode::mesh(); for (int i = 0; m && i < m->nNodes; i++) have += m->nodes[i].hasKey; CHECK(have >= MT_NODES - 1, "%d keys", have);
    fs::File::cost = nullptr;
  } else if (s == "handoff") {                      // a tool opens while the radio sends: every kind of chip, and the loop goes on
    for (Mode m : {GOOD, BUSY_STUCK, SILENT}) {
      boot(GOOD); frames(5000); CHECK(meshservice::running() && meshradio::up()); const char* why = "";
      CHECK(meshnode::sendText("on its way", MT_BROADCAST, 0, 0, false, &why)); for (int i = 0; i < 2000 && !meshradio::busy(); i++) frames(10);
      CHECK(meshradio::busy(), "nothing on the air"); mode = m; longest = 0; const int r0 = resets; bool paused = false;
      call([&] { paused = meshservice::toolStarts("Big", 0, 200); });
      CHECK(paused && !frozen && !restarted && !meshservice::on() && !meshradio::up() && longest <= HANDOFF, "chip %d: %u ms", (int)m, longest);
      CHECK(m != BUSY_STUCK || resets > r0, "a chip that does not listen was left sending");
      CHECK(frames(20000) == 2000, "the loop stands"); mode = GOOD; call([] { meshservice::toolEnds(); }); frames(10000);
      CHECK(!frozen && meshservice::running() && meshradio::up() && longest <= STEP, "not back, or %u ms", longest);
      meshservice::blockUntilRestart("next");
    }
  } else if (s == "handoffcard") {                  // the same with a slow card and much to save
    std::string nodes, keys; char l[MTS_LINE_MAX];
    for (int i = 0; i < 39; i++) {
      MtNodeRec r; memset(&r, 0, sizeof(r)); r.num = 0x1000u + (uint32_t)i; r.hasUser = r.restored = true; r.heardUnix = 1790000000u; snprintf(r.longName, sizeof(r.longName), "Node %02d", i); snprintf(r.shortName, sizeof(r.shortName), "N%02d", i);
      mtsNodeLine(&r, l, sizeof(l)); nodes += std::string(l) + "\n"; snprintf(l, sizeof(l), "%08x 0 ", 0x1000 + i); keys += l; for (int k = 0; k < 32; k++) { snprintf(l, sizeof(l), "%02x", (i * 5 + k * 3 + 1) & 255); keys += l; } keys += "\n"; }
    spill("/meshtastic/nodes.txt", nodes); spill("/meshtastic/keys.txt", keys);
    boot(GOOD); frames(8000); CHECK(meshservice::running()); MtMesh* m = meshnode::mesh(); const char* why = "";
    CHECK(meshnode::sendText("keep me", MT_BROADCAST, 0, 0, false, &why)); for (int i = 0; i < m->nNodes; i++) m->nodes[i].keyKept = false; m->keysLearned++;
    slowOpens = 100000; slowMs = 250; longest = 0; call([] { meshservice::toolStarts("Big", 0, 200); }); slowOpens = 0;
    CHECK(!frozen && !restarted && !meshservice::on() && longest <= HANDOFF_CARD, "%u ms, restarted %d", longest, restarted);
    CHECK(slurp("/meshtastic/chat.txt").size() > 10, "the text was not saved"); CHECK(slurp("/meshtastic/keys.txt") == keys && slurp("/meshtastic/nodes.txt").size() + 200 > nodes.size(), "a file was cut");
    CHECK(!there("/meshtastic/nodes.txt.tmp") && !there("/meshtastic/chat.txt.tmp") && !there("/meshtastic/keys.txt.tmp"));
    call([] { meshservice::toolEnds(); }); frames(10000); CHECK(meshservice::running());
  } else if (s == "bounce") {                       // in and out of tools of all sizes, at any moment, sending all the while
    boot(GOOD); frames(5000); longest = 0; const char* why = "";
    for (int i = 0; i < 300 && !frozen && !restarted; i++) {
      if (meshservice::running()) meshnode::sendText("text", MT_BROADCAST, 0, 0, false, &why);
      call([&] { meshservice::toolStarts("Tool", i % 4 == 1 ? CAP_WIFI : 0, i % 3 ? 200 : 8); });
      for (int k = 0; k < i % 7 * 40; k++) { call([&] { if (i % 2) meshservice::pump(); else meshservice::pumpFromInput(); }); simMs += 10; }
      call([] { meshservice::toolEnds(); }); frames(100 + 137 * (uint32_t)(i % 50));
    }
    frames(10000); CHECK(!frozen && !restarted && longest <= STEP && meshservice::running() && meshradio::up() && HardwareSerial::open == 1 && sends > 50, "longest %u ms, %d sends, %d ports", longest, sends, HardwareSerial::open);
  } else if (s == "hangstop" || s == "hanggps" || s == "hangback" || s == "hangbeep") {   // a wait in the handoff that nothing ends: the guard restarts
    static const auto forever = [] { for (;;) delay(1); };
    boot(GOOD); frames(5000); CHECK(meshservice::running()); longest = 0;
    if (s == "hangstop") { mode = BUS_LOCKED; call([] { meshservice::toolStarts("Big", 0, 200); }); }
    if (s == "hanggps") { HardwareSerial::wait = forever; call([] { meshservice::toolStarts("Fits", 0, 8); }); }
    if (s == "hangback") { call([] { meshservice::toolStarts("Fits", 0, 8); }); HardwareSerial::wait = forever; call([] { meshservice::toolEnds(); }); }
    if (s == "hangbeep") { beepWait = forever; static MtMesh P; mtmInit(&P, 0x9abc0001, "Peer", "PEER", simMs, 7); mtmSendText(&P, "x", MT_BROADCAST, simMs, 0, 0); simRx.resize(256); simRx.resize((size_t)mtmNextTx(&P, simMs, 0, simRx.data(), 256)); irqs |= 2; frames(20000); }
    CHECK(!frozen && restarted && longest <= 10100, "frozen %d, restarted %d, %u ms", frozen, restarted, longest);
    if (frozen || !restarted) return;
    mode = GOOD; HardwareSerial::wait = nullptr; beepWait = nullptr; meshnode::stop(); resetReason = ESP_RST_PANIC; longest = 0; restarted = false;
    call([] { meshservice::begin(); }); frames(20000); CHECK(!meshservice::running() && longest <= 50 && logged(s == "hangback" ? "responding at 'a tool ends'" : s == "hangbeep" ? "responding at 'telling" : "responding at 'a tool opens'"), "%s", slurp("/meshtastic/log.txt").c_str());
  } else if (s == "txlog") {                        // the log of a private text: what kept the loop before a packet, and while it was on the air
    boot(GOOD); frames(8000); CHECK(meshservice::running()); const char* why = "";
    CHECK(meshnode::sendText("timed", 0x9abc0001, 0, 0, false, &why) && meshnode::sendText("at once after it", 0x9abc0002, 0, 0, false, &why));
    bool was = false; int n = 0;
    for (int i = 0; i < 12000; i++) {
      const bool now = meshradio::busy();
      if (now && !was) { n++; simMs += n == 3 ? 3000 : 250; }   // another tool keeps the loop while each packet is on the air; once until the next one is due
      if (n == 4 && was && !now) { frames(300); simMs += 900; slowOpens = 100000; slowMs = 60; meshnode::mesh()->storeGen++; }   // longer after the second, and then a slow card
      was = now; frames(10);
    }
    slowOpens = 0; meshservice::blockUntilRestart("done");
    const std::string log = slurp("/meshtastic/log.txt"); int tx = 0, air = 0, both = 0, late = 0, step = 0, burst = 0, held = 0; size_t from = 0;
    for (size_t to; (to = log.find('\n', from)) != std::string::npos; from = to + 1) {
      const std::string l = log.substr(from, to - from); tx += l.find(" tx ") != std::string::npos; unsigned on = 0, pre = 0;
      if (l.find("on the air") == std::string::npos) continue;
      air++; const size_t m = l.find("meanwhile: longest loop gap "), b = l.find("before it: longest loop gap ");
      if (m == std::string::npos || b == std::string::npos) continue;
      sscanf(l.c_str() + m, "meanwhile: longest loop gap %u ms", &on); sscanf(l.c_str() + b, "before it: longest loop gap %u ms", &pre);
      both++; held += on >= 250 && l.find(" busy", b) != std::string::npos; late += pre >= 900; burst += on >= 3000;
      const size_t p = l.find("; slowest step: ", b); unsigned ms = 0; float ago = -1;
      if (p != std::string::npos && l.find("to the card, ", p) != std::string::npos) { sscanf(l.c_str() + l.find("to the card, ", p), "to the card, %u ms, ended %f s earlier", &ms, &ago); step += ms >= 60 && ms <= pre && ago >= 0 && ago < 60; }
    }
    CHECK(tx >= 3 && air == tx && both == air && held >= air - 1 && late == 1 && burst == 1 && step >= 1, "%d packets, %d timed, %d with both stretches, %d held, %d after the wait, %d with the card's step\n%s", tx, air, both, held, late, step, log.c_str());
  } else if (s == "logfull") {                      // log.txt cannot be written for long: the buffer fills up, and what is kept of it is whole lines
    boot(GOOD); frames(8000); const std::string p = at("/meshtastic/log.txt"); unlink(p.c_str()); mkdir(p.c_str(), 0755); const char* why = "";
    for (int i = 0; i < 40; i++) { meshnode::sendText("more", 0x9abc0001u + (uint32_t)(i % 7), 0, 0, false, &why); frames(20000); }
    rmdir(p.c_str()); frames(60000); meshservice::blockUntilRestart("done");
    const std::string log = slurp("/meshtastic/log.txt"); int lines = 0, whole = 0; size_t from = 0;
    for (size_t to; (to = log.find('\n', from)) != std::string::npos; from = to + 1) { lines++; whole += isdigit((unsigned char)log[from]) && to - from < 279 && log.find(' ', from) < to; }
    CHECK(!frozen && !restarted && logged("lines did not fit in the buffer") && lines > 12 && whole == lines && from == log.size() && log.find('\0') == std::string::npos, "%d lines, %d whole\n%s", lines, whole, log.c_str());
  } else if (s == "locked") {                       // a wait nothing of ours can end: the guard restarts, and then it is off
    boot(BUS_LOCKED); frames(UP_WITHIN);
    CHECK(!frozen && restarted && longest <= 10100, "frozen %d, restarted %d, %u ms", frozen, restarted, longest);
    if (!restarted) return;
    mode = GOOD; meshnode::stop(); resetReason = ESP_RST_PANIC;
    longest = 0; restarted = false; call([] { meshservice::begin(); }); frames(60000);
    CHECK(!frozen && !restarted && !meshservice::running() && longest <= 50, "%u ms", longest);
    CHECK(logged("stopped responding") && logged("radio init"), "%s", slurp("/meshtastic/log.txt").c_str());
    resetReason = ESP_RST_POWERON; boot(GOOD); frames(10000); CHECK(meshservice::running(), "the next power-on tries again");
  }
}

int main(int, char** argv) {
  root = argv[1];
  simTick = tick;
  serviceOn = 1;
  storage().ensureMounted();
  wipe();
  for (int i = 0; i < 32; i++) nvsKey += (char)(i * 7 + 1);
  scenario(argv[2]);
  printf("%s: longest stop of the main loop %u ms%s; %d checks, %d failed\n", argv[2], longest, frozen ? " (FROZEN: stopped there)" : "", checks, bad);
  fflush(stdout);
  _exit(bad != 0);                                  // (no clean-up: some of these end in the middle of a call)
}
