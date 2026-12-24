#pragma once
// The Cap LoRa-1262's radio for the Meshtastic module: Evil's plora:: wrapper brings the SX1262 up and down, and what
// that wrapper has no call for is done here with the settings NightSignal uses on the air (its src/lora.cpp): sending
// without waiting, listening before talking, the receiver's gain, the signal-to-noise ratio, the cap's antenna switch
// and the hour's share of sending in regions that limit it.
#include <stdint.h>

#include "core/mtradio.h"

namespace evil {
namespace meshradio {

// A send that does not end is given up soon after its time on the air, and the chip is brought up anew: end() and begin() are
// done by the call that finds it, and bring() goes on from there (up() is false meanwhile).
// Brought up in small steps, so that no chip can stop the main loop: begin(), then bring() once a loop until it is not MORE.
enum class Bring { MORE, UP, FAILED };
void begin(const MtRadioPlan& plan, bool rxBoost);
Bring bring();                                       // FAILED: no cap, or the chip does not answer (why())
bool bringing();
void end();                                          // the chip released, the antenna switch as it was found
bool up();
const char* why();                                   // why it is not up, for the screen

bool busy();                                         // sending; finishes a send that is over
bool send(const uint8_t* frame, int len);            // started, not waited for
int receive(uint8_t* buf, int cap, int* rssi, float* snr);   // bytes; 0 nothing; -1 a damaged frame
bool channelBusy(bool scan);                         // somebody is sending (scan: ask the chip when the flags show nothing)
int noise(uint8_t* out, int n);                      // bytes from the chip's noise generator (0: not possible now)

bool dutyLimited();
bool dutyAllows(int len, bool background);
uint32_t dutyUsedMs();

// The last send that is over: how long after its end listening began again, or it was given up. fail: null, or what went wrong.
struct Sent { uint32_t seq, airMs; int lateMs; const char* fail; };
Sent lastSent();
uint32_t sentCount();
uint32_t damaged();
uint32_t scans();
uint32_t scansBusy();
const char* takeNote();                              // what became of the chip, for the log (a re-init and its end), once; or null

}  // namespace meshradio
}  // namespace evil
