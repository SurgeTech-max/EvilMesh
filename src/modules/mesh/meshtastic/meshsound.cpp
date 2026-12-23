#include "meshsound.h"

#ifndef EVIL_LITE
#include <Arduino.h>

#include "../../../core/board.h"
#include "../../../core/storage.h"

namespace evil {
namespace meshsound {

static const char* const VOLUME = "mesh_volume";
static const char* const MUTE[] = {"mesh_mute_all", "mesh_mute_public", "mesh_mute_private"};
// Each step has half the sound of the one above, as in NightSignal (the speaker gives the square of these).
static const uint8_t PERCENT[STEPS + 1] = {0, 36, 50, 70, 100};

static bool s_ours = false, s_urgent = false;       // the speaker's volume is ours until s_endMs; for an urgent one
static uint32_t s_endMs = 0;

static int evilVolume() {                           // as the kernel reads it at power-on
  const int v = storage().cfgInt("volume", 180);
  return v < 0 || v > 255 ? 180 : v;
}
int volume() {
  const int v = storage().cfgInt(VOLUME, STEPS);
  return v < 0 || v > STEPS ? STEPS : v;            // (written by hand: heard rather than silent)
}
void setVolume(int step) { storage().cfgSetInt(VOLUME, step); }
bool muted(Mute m) { return storage().cfgInt(MUTE[m], 0) == 1; }
void setMuted(Mute m, bool on) { storage().cfgSetInt(MUTE[m], on); }
bool evilOff() { return storage().cfgInt("soundOn", 0) == 0 || evilVolume() == 0; }

uint8_t noticeLevel() {
  if (evilOff() || muted(ALL) || !volume()) return 0;
  const int v = evilVolume() * PERCENT[volume()] / 100;
  return (uint8_t)(v ? v : 1);
}
uint8_t level(bool priv, bool urgent) { return urgent ? 255 : muted(priv ? PRIVATE : PUBLIC) ? 0 : noticeLevel(); }
bool silenced() { return !level(false, false) || !level(true, false); }

// There is one volume for everything the speaker plays, and it is read while it plays: it is ours for as long as the beep lasts.
void beep(uint8_t lvl, bool urgent) {
  if (!lvl) return;
  const uint16_t ms = urgent ? 700 : 100;
  const uint32_t end = millis() + ms + 60;
  if (!s_ours || (int32_t)(end - s_endMs) > 0) s_endMs = end;
  s_urgent = urgent || (s_ours && s_urgent);        // (a second beep does not turn down an urgent one that still sounds)
  s_ours = true;
  boardSetVolume(s_urgent ? 255 : lvl);
  boardBeep(urgent ? 2700 : 1900, ms);
}
void tick() {
  if (!s_ours || (int32_t)(millis() - s_endMs) < 0) return;
  s_ours = false;
  boardSetVolume(evilVolume());
}

void icon(Display& d, int x, int y, Color c) {
  d.fillRect(x, y + 3, 2, 3, c);
  for (int i = 0; i < 4; i++) d.drawFastVLine(x + 2 + i, y + 3 - i, 3 + 2 * i, c);
  d.drawLine(x + 7, y + 3, x + 10, y + 6, c);
  d.drawLine(x + 10, y + 3, x + 7, y + 6, c);
}

}  // namespace meshsound
}  // namespace evil
#endif  // EVIL_LITE
