#pragma once
// NightSignal as an Evil module: a Meshtastic node (texts on the channels, private messages, the node list) on the Cap
// LoRa-1262. The node runs while this module is open; closed, nothing of it stays in memory and nothing is heard.
// See docs/NIGHTSIGNAL_MODULE.md.
#include "../../../core/module.h"

// The name and version shown to the user (menu, screens, serial log, log.txt), as in NightSignal's src/version.h; here and
// nowhere else. What goes on the air is Meshtastic's and does not follow from them.
#define NS_NAME "NightSignal"
#define NS_VERSION "1.2"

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
