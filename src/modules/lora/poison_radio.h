#pragma once
// The SX1262 layer of the Cap LoRa-1262: probe, begin/end and the chip object. It came with V1's PoisonMesh /
// PoisonCore launchers (hence the name); those are gone from this fork and NightSignal (mesh/meshtastic/meshradio.cpp)
// is the only user. It rides the global SPI bus that storage().begin() already brought up on the Cardputer HAT pins
// (SCK=40 MISO=39 MOSI=14) and never re-begins it. One owner at a time: begin() ends the previous one.
//
// NEEDS: RadioLib.
#include <Arduino.h>
#include <SPI.h>
#include <RadioLib.h>
#include "../../core/evilpins.h"   // optional /evil/evilpins.conf LoRa pin override

namespace evil {
namespace plora {

// Cap LoRa-1262 control pins. The SPI data
// pins (SCK/MISO/MOSI) are owned by the global SPI bus (board sd_* pins == HAT
// bus on the Cardputer ADV), already begun by storage().begin().
// Runtime (not constexpr) so /evil/evilpins.conf "LoRa_Pins" can remap them; defaults
// are the Cardputer-ADV HAT values, so a board without the file is unchanged.
// Boards with an onboard SX1262 (LilyGo T-Deck) override via -DEVIL_LORA_* (build.sh).
#ifndef EVIL_LORA_NSS
#define EVIL_LORA_NSS 5
#endif
#ifndef EVIL_LORA_IRQ
#define EVIL_LORA_IRQ 4
#endif
#ifndef EVIL_LORA_RST
#define EVIL_LORA_RST 3
#endif
#ifndef EVIL_LORA_BUSY
#define EVIL_LORA_BUSY 6
#endif
static int   NSS = EVIL_LORA_NSS, IRQ = EVIL_LORA_IRQ, RST = EVIL_LORA_RST, BUSY = EVIL_LORA_BUSY;
// TCXO control voltage: 3.0V is the value Evil validated on this exact HAT (V1 used 1.6f).
constexpr float TCXO = 3.0f;

// RadioLib's hardware wrapper is the global ::Module (distinct from evil::Module).
static SX1262*       s_sx  = nullptr;
static ::Module*     s_mod = nullptr;
static volatile bool s_irq = false;
static bool          s_on  = false;
static bool          s_rx  = false;
static void IRAM_ATTR isr() { s_irq = true; }

// RadioLib waits for the BUSY line up to a second a transfer, up to ten times over in its search for the chip, and after
// "send" without any limit. The main loop has no watchdog, so a chip that keeps BUSY high would stop the whole device. This
// is RadioLib's own Arduino layer with a deadline: past it, or once BUSY stays high too long, the calls below give up: the
// line reads low, the chip "answers" zeros (RadioLib: chip not found) and RadioLib's own time limits are over at once.
class BoundedHal : public ArduinoHal {
 public:
  static constexpr uint32_t BUSY_MAX_MS = 100;      // the chip's longest: some 10 ms (start of the oscillator, calibration)
  BoundedHal() : ArduinoHal(SPI) {}
  void arm(uint32_t ms) { from_ = ::millis(); limit_ = ms; dead_ = high_ = false; skew_ = 0; }   // before each use of the chip
  bool dead() const { return dead_; }
  void watch(uint32_t busyPin) { busy_ = busyPin; }

  uint32_t digitalRead(uint32_t pin) override {
    if (pin != busy_) return ArduinoHal::digitalRead(pin);
    if (gone() || !ArduinoHal::digitalRead(pin)) { high_ = false; return LOW; }
    if (!high_) { high_ = true; highMs_ = ::millis(); }
    if (::millis() - highMs_ >= BUSY_MAX_MS) { dead_ = true; return LOW; }
    return HIGH;
  }
  void delay(RadioLibTime_t ms) override { if (!gone()) ArduinoHal::delay(ms); }
  RadioLibTime_t millis() override { if (gone()) skew_ += 5000; return ::millis() + skew_; }
  RadioLibTime_t micros() override { return ::micros() + skew_ * 1000u; }
  void spiBeginTransaction() override { if ((open_ = !gone())) ArduinoHal::spiBeginTransaction(); }
  void spiTransfer(uint8_t* out, size_t len, uint8_t* in) override { if (open_) ArduinoHal::spiTransfer(out, len, in); else memset(in, 0, len); }
  void spiEndTransaction() override { if (open_) ArduinoHal::spiEndTransaction(); open_ = false; }

 private:
  bool gone() { if (!dead_ && ::millis() - from_ >= limit_) dead_ = true; return dead_; }
  uint32_t busy_ = RADIOLIB_NC, from_ = 0, limit_ = 0, highMs_ = 0;
  RadioLibTime_t skew_ = 0;
  bool dead_ = false, high_ = false, open_ = false;
};
inline BoundedHal& hal() { static BoundedHal h; return h; }

// Fast RadioLib-free presence probe (reg 0x0740 LoRaSyncWord triple-read) so a
// missing HAT fails instantly instead of hanging 5-10 s inside begin().
inline bool probe() {
  pinMode(NSS, OUTPUT); digitalWrite(NSS, HIGH);
  auto rd = [&]() -> uint16_t {
    SPI.beginTransaction(SPISettings(2000000, MSBFIRST, SPI_MODE0));
    digitalWrite(NSS, LOW);
    SPI.transfer(0x1D); SPI.transfer(0x07); SPI.transfer(0x40);  // ReadRegister 0x0740
    uint8_t m = SPI.transfer(0x00), l = SPI.transfer(0x00);
    digitalWrite(NSS, HIGH); SPI.endTransaction();
    return ((uint16_t)m << 8) | l;
  };
  uint16_t a = rd(), b = rd(), c = rd();
  return (a == b && b == c && a != 0x0000 && a != 0xFFFF);
}

inline void end() {
  if (s_sx) { s_sx->standby(); detachInterrupt(digitalPinToInterrupt(IRQ)); delete s_sx; s_sx = nullptr; }
  if (s_mod) { delete s_mod; s_mod = nullptr; }
  s_on = false; s_rx = false; s_irq = false;
}

// Bring the radio up; the caller arms hal() first. syncWord: 0x2B for Meshtastic, 0x12 (PRIVATE) for MeshCore.
inline bool begin(float freqMHz, float bwKHz, uint8_t sf, uint8_t cr,
                  uint8_t syncWord, int8_t txPower,
                  uint16_t preamble = 16, uint8_t crcMode = 2) {
  end();
  evilpins::loadLora(NSS, IRQ, RST, BUSY);   // apply /evil/evilpins.conf override before probe
  Serial.printf("[PLORA] pins NSS=%d IRQ=%d RST=%d BUSY=%d\n", NSS, IRQ, RST, BUSY);
  if (!probe()) return false;
  hal().watch(BUSY);
  s_mod = new (std::nothrow) ::Module(&hal(), NSS, IRQ, RST, BUSY);
  if (!s_mod) return false;
  s_sx = new (std::nothrow) SX1262(s_mod);
  if (!s_sx) { delete s_mod; s_mod = nullptr; return false; }
  if (txPower > 22) txPower = 22;
  if (txPower < -9) txPower = -9;
  int16_t st = s_sx->begin(freqMHz, bwKHz, sf, cr, syncWord, txPower, preamble, TCXO, false);
  if (st != RADIOLIB_ERR_NONE) { end(); return false; }
  s_sx->setDio2AsRfSwitch(true);
  s_sx->setCurrentLimit(140.0f);
  s_sx->setCRC(crcMode);
  s_sx->setDio1Action(isr);
  s_on = true; s_irq = false;
  return true;
}

inline bool on() { return s_on; }

inline bool startRx() {
  if (!s_on || !s_sx) return false;
  s_irq = false;
  if (s_sx->startReceive() != RADIOLIB_ERR_NONE) return false;
  s_rx = true;
  return true;
}

// Blocking single-packet transmit (V1 poisonRadioTx semantics). Returns 0 on
// success, else the RadioLib error code. One LoRa frame blocks the caller for
// the packet airtime; the Poison runners rate-limit so this never fires every
// frame. After TX we return to RX if we were receiving, so the catalog keeps
// discovering nodes in the background.
inline int tx(const uint8_t* data, size_t len) {
  if (!s_on || !s_sx || len == 0) return -100;
  bool wasRx = s_rx;
  int16_t st = s_sx->transmit(const_cast<uint8_t*>(data), len);
  if (wasRx) startRx(); else s_rx = false;
  return (st == RADIOLIB_ERR_NONE) ? 0 : st;
}

inline bool available() { return s_on && s_irq; }

// Read a pending RX packet. Returns length (>0) or <=0 if none / error.
inline int read(uint8_t* buf, size_t maxLen, int* rssi) {
  if (!s_on || !s_sx || !s_irq) return -1;
  s_irq = false;
  size_t n = s_sx->getPacketLength();
  if (n == 0 || n > maxLen) { s_sx->startReceive(); return -1; }
  int16_t st = s_sx->readData(buf, n);
  if (rssi) *rssi = (int)s_sx->getRSSI();
  s_sx->startReceive();
  if (st == RADIOLIB_ERR_NONE || st == RADIOLIB_ERR_CRC_MISMATCH) return (int)n;
  return -1;
}

}  // namespace plora
}  // namespace evil
