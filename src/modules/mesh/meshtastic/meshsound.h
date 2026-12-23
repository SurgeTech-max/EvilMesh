#pragma once
// The beep for a message: how loud, and whether at all (NightSignal's lib/cpcore/sound.h, from NightGlass 1.48, on Evil's settings
// and speaker). The settings are keys of /evil/config/config.txt: mesh_volume (0 to 4), mesh_mute_all, mesh_mute_public,
// mesh_mute_private. Evil's own Sound switch (soundOn) and volume stand above them. An urgent message asks none of them.
#include <stdint.h>

#include "../../../core/display.h"

namespace evil {
namespace meshsound {

static const int STEPS = 4;                         // 4: as loud as Evil's own volume (to start with) ... 1, and 0: off
enum Mute { ALL, PUBLIC, PRIVATE };

int volume();
void setVolume(int step);                           // kept on the card
bool muted(Mute m);
void setMuted(Mute m, bool on);                     // kept on the card
bool evilOff();                                     // Evil's Sound is off, or its volume is 0

uint8_t level(bool priv, bool urgent);              // the speaker's volume for such a message; 0: no sound
uint8_t noticeLevel();                              // for the page's own beep: the volume and Mute all
bool silenced();                                    // some messages would come without a beep: the crossed speaker
void beep(uint8_t level, bool urgent);              // does not wait
void tick();                                        // gives the speaker back Evil's volume once the beep is over
void icon(Display& d, int x, int y, Color c);       // the crossed speaker, 11 x 9

}  // namespace meshsound
}  // namespace evil
