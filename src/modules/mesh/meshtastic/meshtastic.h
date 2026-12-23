#pragma once
// NightSignal as an Evil module: a Meshtastic node (texts on the channels, private messages, the node list) on the Cap
// LoRa-1262. These are the screens; the node behind them runs as a background service (meshservice.h).
// See docs/NIGHTSIGNAL_MODULE.md.
#include "../../../core/module.h"

// The name and version shown to the user (menu, screens, serial log, log.txt), as in NightSignal's src/version.h; here and
// nowhere else. What goes on the air is Meshtastic's and does not follow from them.
#define NS_NAME "NightSignal"
#define NS_VERSION "1.3.3"

namespace evil {

class MeshtasticModule : public Module {
 public:
  struct Screens;
  const char* name() const override { return NS_NAME; }
  uint32_t    caps() const override { return CAP_LORA | CAP_SD | CAP_KEYBOARD; }
  uint16_t    heapBudgetK() const override;
  bool enter(Context& ctx) override;
  Tick loop(Context& ctx) override;
  void exit(Context& ctx) override;

 private:
  Screens* s_ = nullptr;
};

}  // namespace evil
