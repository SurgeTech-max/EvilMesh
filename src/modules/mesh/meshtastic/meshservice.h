#pragma once
// NightSignal in the background: starts the node at power-on, keeps it running while the menu or any other tool is on the
// screen, and gives way when it cannot stay (too little memory, or a tool that takes the card away). The screens
// (meshtastic.cpp) are a view over it. The kernel calls it; it has nothing to do with the portal's background slot.
#include <stddef.h>
#include <stdint.h>

namespace evil {
namespace meshservice {

#ifndef EVIL_LITE
void begin();                                       // at power-on, before WiFi takes memory
void pump();                                        // every frame of the menu and of any tool
void pumpFromInput();                               // from the keyboard's update(): tools with loops of their own
bool toolStarts(const char* name, uint32_t caps, uint16_t budgetK);   // true: stopped, to leave the tool its memory
void toolOpen();                                    // it is on the screen now
void toolEnds();
void gpsHold(bool on);                              // the GPS's serial port is needed by something else
void blockUntilRestart(const char* why);            // the card or the radio's bus is gone for good

bool openScreen(const char** why);                  // running, or on its way up afterwards; or why not
const char* progress(const char** why);             // while not running(): the step it is at; null: it gave up (*why)
void closeScreen();                                 // stops only if the background service is switched off

bool running();
bool on();                                          // running, or on its way up
int unread();
bool taskbar(char* out, size_t cap, bool* alert, bool* good);   // false: nothing to show
const char* banner();                               // "new from ..." for a few seconds, or null
bool bannerMuted();                                 // that message made no sound: the crossed speaker beside it
#else
inline void begin() {}
inline void pump() {}
inline void pumpFromInput() {}
inline bool toolStarts(const char*, uint32_t, uint16_t) { return false; }
inline void toolOpen() {}
inline void toolEnds() {}
inline void gpsHold(bool) {}
inline void blockUntilRestart(const char*) {}
inline bool running() { return false; }
inline bool on() { return false; }
inline bool taskbar(char*, size_t, bool*, bool*) { return false; }
inline const char* banner() { return nullptr; }
inline bool bannerMuted() { return false; }
#endif

}  // namespace meshservice
}  // namespace evil
