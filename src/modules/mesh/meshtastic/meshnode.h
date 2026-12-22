#pragma once
// The Meshtastic node behind the service and the screens: owns NightSignal's core (core/mtmesh.h) while it runs and
// joins it to Evil: the settings, keys and files on the card (NightSignal's own files and formats, so the same card works
// in both), the radio's loop, the GPS for the clock and the position.
#include <stdint.h>

#include "core/mtmesh.h"

namespace evil {
namespace meshnode {

bool start(const char** why);                       // false: nothing is left allocated; *why for the screen
void stop();                                        // everything saved, everything given back
void poll(bool waitForAck);                         // once a loop; waitForAck: up to 0.25 s for an acknowledgement about to go
bool haveKey();                                     // a key for private messages exists, here or on the card (may be asked before start)
void gpsHold(bool on);                              // the GPS's serial port given back, and taken again
MtMesh* mesh();

const MtRadioPlan& plan();
const char* presetName();
const char* privateNote();                          // why private messages are off ("" when they are on)
bool sharing();                                     // this node's position is sent (POS:1 in conf.txt)
bool clockKnown();
uint32_t unixNow();                                 // 0: not known

// The files of older texts, for the pages before the ones in memory.
static const char* const CHAT_OLD_PATH = "/nightsignal/mtchat.txt";

// A text of this device; false: too many waiting, or the radio is not on (*why).
bool sendText(const char* text, uint32_t to, uint8_t ch, uint32_t replyId, bool emoji, const char** why);

// A text that came in, once its acknowledgement has gone; false: none since the last call.
struct News { bool priv, bell; uint8_t ch; uint32_t from; };
bool takeNews(News* out);
const char* takeNote();                             // something to tell on the screen, or null

void printStatus(const char* when);                 // the line for the serial log: heap, stack, radio, nodes

}  // namespace meshnode
}  // namespace evil
