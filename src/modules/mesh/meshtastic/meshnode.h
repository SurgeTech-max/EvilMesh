#pragma once
// The Meshtastic node behind the service and the screens: owns NightSignal's core (core/mtmesh.h) while it runs and
// joins it to Evil: the settings, keys and files on the card (NightSignal's own files and formats, so the same card works
// in both), the radio's loop, the GPS for the clock and the position.
#include <stdint.h>

#include "core/mtmesh.h"

namespace evil {
namespace meshnode {

// Up in small steps, so that nothing on the way can hold the main loop: start() takes the memory, then startStep() once a
// loop until it is not MORE. Until then mesh() is null and there is nothing to save.
bool start(const char** why);                       // false: nothing is left allocated; *why for the screen
enum class Start { MORE, READY };
Start startStep();                                  // READY: it runs; with or without its radio (meshradio::up())
const char* stepName();                             // what the next step does
bool on();                                          // started, or on the way
void stop();                                        // everything saved (once it ran), everything given back
void logNow(const char* fmt, ...) __attribute__((format(printf, 1, 2)));   // log.txt and the serial port at once; also without a node
void poll(bool waitForAck);                         // once a loop; waitForAck: up to 0.25 s for an acknowledgement about to go
bool haveKey();                                     // a key for private messages exists, here or on the card (may be asked before start)
void gpsHold(bool on);                              // the GPS's serial port given back, and taken again
MtMesh* mesh();                                     // null until READY

const MtRadioPlan& plan();
const char* presetName();
const char* privateNote();                          // why private messages are off ("" when they are on)
bool sharing();                                     // this node's position is sent (POS:1 in conf.txt)
bool clockKnown();
uint32_t unixNow();                                 // 0: not known
const char* heardWords(uint32_t num, bool* lately = nullptr);   // "heard 6 min ago", "not heard for 1 h 4 min": by any packet
// One way of a path test: "you > HT 6.0 > HC -5.0", each with how well it heard (dB). to 0: as far as it was heard. numbers: for
// the log, node numbers only.
void pathWay(char* out, int cap, uint32_t from, const uint32_t* hop, int n, const int8_t* snr, int ns, uint32_t to, bool numbers);

// The files of older texts, for the pages before the ones in memory.
static const char* const CHAT_OLD_PATH = "/nightsignal/mtchat.txt";

// A text of this device; false: too many waiting, or the radio is not on (*why).
bool sendText(const char* text, uint32_t to, uint8_t ch, uint32_t replyId, bool emoji, const char** why);

// A text that came in, once its acknowledgement has gone; false: none since the last call.
struct News { bool priv, bell; uint8_t ch; uint32_t from; uint8_t level; };   // level: how loud (meshsound), 0: without a sound
bool takeNews(News* out);
const char* takeNote();                             // something to tell on the screen, or null

// Something that may hold the main loop, for the log of private texts: it names the slowest one before a packet and while it was
// on the air. Only while the node is there; a tool that keeps the loop has no name in it, only its gap.
struct Step { const char* name; uint32_t t0; explicit Step(const char* n); ~Step(); };

void printStatus(const char* when);                 // the line for the serial log: heap, stack, radio, nodes

}  // namespace meshnode
}  // namespace evil
