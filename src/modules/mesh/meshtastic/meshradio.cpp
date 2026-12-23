#include "meshradio.h"

#ifndef EVIL_LITE
#include <Arduino.h>
#include <math.h>
#if defined(BOARD_CARDPUTER)
#include <M5Unified.h>
#endif

#include "../../lora/poison_radio.h"
#include "core/meshlink.h"

namespace evil {
namespace meshradio {

// Everything here goes with the radio, except the hour's sending: closing the module must not clear it (a region's duty
// cycle is counted over the hour, not over a session). 248 bytes.
static MtDuty s_duty;

struct Radio {
  MtRadioPlan plan;
  uint8_t step = 0;                           // of the way up (bring); UP_STEP: it is up
  bool rxBoost = false;
  uint32_t stepMs = 0;
  bool sending = false;
  uint32_t sendStart = 0, sendAir = 0;
  Sent last = {};
  uint32_t seq = 0, damaged = 0, scans = 0, scansBusy = 0;
  // the chip did not take "listen": tried again, at growing distances
  bool needRx = false, rxFailed = false;
  uint32_t rxRetryMs = 0, rxRetryGap = 0;
  // a frame read just before a send (the chip sends from the same buffer); heldLen -1: a damaged one
  uint8_t held[256];
  int heldLen = 0, heldRssi = 0;
  float heldSnr = 0;
  MlSense sense = {};
  bool scanBusy = false;
  uint32_t scanBusyMs = 0;
#if defined(BOARD_CARDPUTER)
  uint8_t ioe[3] = {0, 0, 0};                 // the port expander's registers as they were found
#endif
};
static const uint8_t UP_STEP = 0xff;
static const uint32_t READY_MS = 1000;        // after a reset the chip is ready within some ms
static const uint32_t BEGIN_MS = 400, CALL_MS = 200;   // RadioLib's whole start (some 50 ms if all is well); any one use after it
static const uint32_t END_MS = 150;           // letting go of it, a frame on the air or not
static Radio* R = nullptr;
static const char* s_why = "off";

// ---- the cap's antenna switch: P0 of its port expander (PI4IOE5V6408 on the internal I2C bus, which M5Unified runs)
#if defined(BOARD_CARDPUTER)
static const uint8_t IOE = 0x43;
static const uint32_t IOE_HZ = 400000;
static const uint8_t IOE_REG[3] = {0x05, 0x07, 0x03};   // level, high impedance, direction
static bool ioeRead(uint8_t reg, uint8_t* v) { return M5.In_I2C.readRegister(IOE, reg, v, 1, IOE_HZ); }
static bool ioeWrite(uint8_t reg, uint8_t v) { return M5.In_I2C.writeRegister8(IOE, reg, v, IOE_HZ); }
static bool capAttached() { uint8_t id = 0; return ioeRead(0x01, &id) && id != 0; }
static bool antennaOn() {
  for (int i = 0; i < 3; i++) if (!ioeRead(IOE_REG[i], &R->ioe[i])) return false;
  // level first, then out of high impedance, then output: no glitch
  return ioeWrite(0x05, R->ioe[0] | 1) && ioeWrite(0x07, R->ioe[1] & ~1) && ioeWrite(0x03, R->ioe[2] | 1);
}
// As found, not "off": Evil's other LoRa modules never touch this switch and must find it as they always do.
static void antennaBack() {
  uint8_t v;
  for (int i = 2; i >= 0; i--)
    if (ioeRead(IOE_REG[i], &v)) ioeWrite(IOE_REG[i], (uint8_t)((v & ~1) | (R->ioe[i] & 1)));
}
#else
static bool capAttached() { return true; }    // (a board with its own SX1262 has no such switch)
static bool antennaOn() { return true; }
static void antennaBack() {}
#endif

static bool dio1() { return digitalRead(plora::IRQ) == HIGH; }

// ---- listening
static void arm(uint32_t ms = CALL_MS) { plora::hal().arm(ms); }   // no call into the chip outlasts this (poison_radio.h)
static int16_t startRx() {
  arm();
  R->sense.seen = false;
  return plora::s_sx->startReceive(RADIOLIB_SX126X_RX_TIMEOUT_INF, RADIOLIB_IRQ_RX_DEFAULT_FLAGS | (1UL << RADIOLIB_IRQ_PREAMBLE_DETECTED),
                                   RADIOLIB_IRQ_RX_DEFAULT_MASK, 0);
}
static void listen() {
  const int16_t r = startRx();
  if (r != RADIOLIB_ERR_NONE && !R->needRx) Serial.printf("[NightSignal] the radio did not start listening (%d): trying again\n", (int)r);
  R->needRx = r != RADIOLIB_ERR_NONE;
  if (R->needRx) {                            // once at once, then 2 s, 4 s ... a minute apart: a hung chip costs a second a try
    R->rxRetryGap = !R->rxFailed ? 0 : R->rxRetryGap == 0 ? 2000 : R->rxRetryGap >= 30000 ? 60000 : R->rxRetryGap * 2;
    R->rxFailed = true;
    R->rxRetryMs = millis();
  } else { R->rxRetryGap = 0; R->rxFailed = false; }
}

// ---- up and down
bool up() { return R && R->step == UP_STEP; }
bool bringing() { return R && R->step != UP_STEP; }
// A chip that stopped answering is let go (and tried again later, in small steps): asked on, it would cost time at every turn.
static bool lost() {
  if (!plora::hal().dead()) return false;
  Serial.println("[NightSignal] the radio stopped answering");
  end();
  s_why = "radio stopped answering";
  return true;
}
const char* why() { return s_why; }

void begin(const MtRadioPlan& plan, bool rxBoost) {
  end();
  s_why = "not enough memory";
  R = new (std::nothrow) Radio();
  if (!R) return;
  R->plan = plan;
  R->rxBoost = rxBoost;
  s_why = "radio starting";
}

static Bring failed(const char* why, int16_t st = 0) {
  Serial.printf("[NightSignal] %s (driver code %d)\n", why, (int)st);
  end();
  s_why = why;
  return Bring::FAILED;
}
Bring bring() {
  if (!R) return Bring::FAILED;
  switch (R->step) {
    case 0:                                         // the cap, its antenna switch, and the chip's reset
      if (!capAttached()) return failed("LoRa cap not found");
      if (!antennaOn()) return failed("antenna switch failed");
      evilpins::loadLora(plora::NSS, plora::IRQ, plora::RST, plora::BUSY);
      pinMode(plora::NSS, OUTPUT); digitalWrite(plora::NSS, HIGH);
      pinMode(plora::BUSY, INPUT);
      pinMode(plora::RST, OUTPUT); digitalWrite(plora::RST, LOW);
      delay(1);
      digitalWrite(plora::RST, HIGH);
      R->stepMs = millis();
      R->step = 1;
      return Bring::MORE;
    case 1:                                         // ready when BUSY goes low: looked at once a loop, not waited for
      if (millis() - R->stepMs < 5) return Bring::MORE;
      if (digitalRead(plora::BUSY) == HIGH) return millis() - R->stepMs < READY_MS ? Bring::MORE : failed("radio not ready (BUSY stays high)");
      R->step = 2;
      return Bring::MORE;
    case 2: case 3: {                               // (twice, as before: a loop apart)
      const MtRadioPlan& p = R->plan;
      arm(BEGIN_MS);
      if (plora::begin(p.freqMhz, p.bwKhz, (uint8_t)p.sf, (uint8_t)p.cr, ML_SYNC, (int8_t)p.powerDbm, ML_PREAMBLE)) { R->step = 4; return Bring::MORE; }
      return ++R->step < 4 ? Bring::MORE : failed("radio not answering");
    }
    case 4: {
      arm();
      SX1262* sx = plora::s_sx;
      int16_t st = sx->standby();
      if (st == RADIOLIB_ERR_NONE) st = sx->setRegulatorLDO();   // as NightSignal runs it (the wrapper asks for the DC-DC)
      if (st == RADIOLIB_ERR_NONE) {
        sx->setRxBoostedGainMode(R->rxBoost);
        st = startRx();
      }
      if (st != RADIOLIB_ERR_NONE) return failed("radio not answering", st);
      const MtRadioPlan& p = R->plan;
      Serial.printf("[NightSignal] radio up: %.3f MHz, %.0f kHz, SF%d, 4/%d, sync 0x%02x, %d dBm\n", (double)p.freqMhz, (double)p.bwKhz, p.sf,
                    p.cr, ML_SYNC, p.powerDbm);
      R->step = UP_STEP;
      s_why = "";
      return Bring::UP;
    }
  }
  return Bring::UP;
}

void end() {
  if (!R) return;
  // Nothing waits for a frame on the air: it is cut off. A chip that does not take "standby" in time is stopped by its reset
  // pin, which asks nothing of it: else it would go on sending.
  arm(END_MS);
  const bool off = !plora::s_sx || plora::s_sx->finishTransmit() == RADIOLIB_ERR_NONE;
  plora::end();
  if (R->step > 0 && (!off || plora::hal().dead())) {
    digitalWrite(plora::NSS, HIGH);
    digitalWrite(plora::RST, LOW);
    delay(1);
    digitalWrite(plora::RST, HIGH);
  }
  antennaBack();
  delete R;
  R = nullptr;
}

// ---- the hour's sending
bool dutyLimited() { return R && mtRegionLimited(R->plan.region); }
bool dutyAllows(int len, bool background) {
  if (!dutyLimited()) return true;
  return mtDutyAllows(&s_duty, mtRegion(R->plan.region), millis(), mtFrameAirMs(len, R->plan.sf, R->plan.bwKhz, R->plan.cr), background);
}
uint32_t dutyUsedMs() { return mtDutyUsedMs(&s_duty, millis()); }

// ---- sending
Sent lastSent() { return R ? R->last : Sent{}; }
uint32_t sentCount() { return R ? R->seq : 0; }
uint32_t damaged() { return R ? R->damaged : 0; }
uint32_t scans() { return R ? R->scans : 0; }
uint32_t scansBusy() { return R ? R->scansBusy : 0; }

bool busy() {
  if (!up() || !R->sending) return false;
  const bool done = dio1();
  if (!done && millis() - R->sendStart < 15000) return true;
  arm();
  const int16_t st = plora::s_sx->finishTransmit();
  R->sending = false;
  listen();
  if (lost()) return false;
  R->last = {R->seq, R->sendAir, (int)(int32_t)(millis() - (R->sendStart + R->sendAir)), done && st == RADIOLIB_ERR_NONE};
  if (!R->last.ok) Serial.printf("[NightSignal] send failed (driver code %d)\n", done ? (int)st : RADIOLIB_ERR_TX_TIMEOUT);
  return false;
}

// A frame that arrived since the last receive() would be lost by a send: it is read first, and given next.
static void holdWaiting() {
  if (R->heldLen != 0 || !dio1()) return;
  arm();
  const size_t len = plora::s_sx->getPacketLength();
  const int16_t st = plora::s_sx->readData(R->held, len > sizeof(R->held) ? sizeof(R->held) : len);
  R->heldRssi = (int)lroundf(plora::s_sx->getRSSI());
  R->heldSnr = plora::s_sx->getSNR();
  R->heldLen = (st != RADIOLIB_ERR_NONE || len == 0 || len > sizeof(R->held)) ? -1 : (int)len;
}

bool send(const uint8_t* frame, int len) {
  if (!up() || len <= 0 || busy() || !up()) return false;   // (busy() may find the chip gone)
  const uint32_t air = mtFrameAirMs(len, R->plan.sf, R->plan.bwKhz, R->plan.cr);
  if (dutyLimited()) {
    if (!mtDutyAllows(&s_duty, mtRegion(R->plan.region), millis(), air, false)) return false;
    mtDutyAdd(&s_duty, millis(), air);
  }
  holdWaiting();
  arm();
  const int16_t st = plora::s_sx->startTransmit(frame, (size_t)len);
  if (lost()) return false;
  if (st != RADIOLIB_ERR_NONE) {
    Serial.printf("[NightSignal] send failed (driver code %d)\n", (int)st);
    listen();
    return false;
  }
  R->sending = true;
  R->sendStart = millis();
  R->sendAir = air;
  R->seq++;
  return true;
}

int receive(uint8_t* buf, int cap, int* rssi, float* snr) {
  if (!up()) return 0;
  if (R->needRx && !busy() && up() && millis() - R->rxRetryMs >= R->rxRetryGap) {
    listen();
    if (lost()) return 0;
  }
  if (!up()) return 0;                              // (busy() lets a chip go that stopped answering)
  if (R->heldLen == 0) {
    if (busy() || !up() || !dio1()) return 0;
    holdWaiting();
    listen();
    if (lost()) return 0;
  }
  const int n = R->heldLen;
  R->heldLen = 0;
  *rssi = R->heldRssi;
  *snr = R->heldSnr;
  if (n <= 0 || n > cap) { R->damaged++; return -1; }
  memcpy(buf, R->held, (size_t)n);
  return n;
}

// ---- listening before talking, as NightSignal 1.2: the receive flags (preamble, header), then a scan by the chip itself
static bool scanFinds() {
  const uint32_t t0 = millis(), limit = (uint32_t)(8.0f * (float)(1u << R->plan.sf) / R->plan.bwKhz) + 20u;
  bool found = false;
  arm();
  if (plora::s_sx->startChannelScan() == RADIOLIB_ERR_NONE) {
    while (!dio1() && millis() - t0 < limit) delay(1);
    arm();
    found = dio1() && plora::s_sx->getChannelScanResult() == RADIOLIB_LORA_DETECTED;
  }
  R->scans++;
  if (found) R->scansBusy++;
  listen();
  return found;
}

bool channelBusy(bool scan) {
  if (!up() || R->sending || R->needRx) return false;
  const float symMs = (float)(1u << R->plan.sf) / R->plan.bwKhz;
  arm();
  const uint32_t f = plora::s_sx->getIrqFlags();
  if (lost()) return true;
  if (f & RADIOLIB_SX126X_IRQ_RX_DONE) return scan;           // ended just now: read it first
  if (mlSenseBusy(&R->sense, f & RADIOLIB_SX126X_IRQ_HEADER_VALID, f & RADIOLIB_SX126X_IRQ_PREAMBLE_DETECTED,
                  (uint32_t)(((float)ML_PREAMBLE + 20.0f) * symMs), millis())) return true;
  if (R->scanBusy && millis() - R->scanBusyMs < (uint32_t)((float)ML_PREAMBLE * symMs)) return true;   // (the flags take over)
  R->scanBusy = false;
  if (!scan) return false;
  const bool found = scanFinds();
  if (lost()) return true;
  R->scanBusy = found;
  R->scanBusyMs = millis();
  return R->scanBusy;
}

int noise(uint8_t* out, int n) {
  if (!up() || busy() || !up()) return 0;
  holdWaiting();
  int got = 0;
  for (; got < n && !plora::hal().dead(); got++) { arm(); out[got] = plora::s_sx->randomByte(); }
  if (!plora::hal().dead()) listen();
  return lost() ? 0 : got;
}

}  // namespace meshradio
}  // namespace evil
#endif  // EVIL_LITE
