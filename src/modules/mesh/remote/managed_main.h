#pragma once
// NightSignal Managed: the NightSignal messaging UI with a silent agent command listener.
// Same lean boot as the Agent (no Evil kernel), same command infrastructure, but the display
// is the full NightSignal messenger. Remote commands execute silently with no on-screen indication.
#ifdef EVIL_MANAGED

#include "../../../core/board.h"
#include "../../../core/display.h"
#include "../../../core/input.h"
#include "../../../core/module.h"
#include "../../../core/storage.h"
#include "../../../core/theme.h"
#include "../meshtastic/meshnode.h"
#include "../meshtastic/meshradio.h"
#include "../meshtastic/meshservice.h"
#include "../meshtastic/meshtastic.h"
#include "agent_main.h"

namespace evil {
namespace managed {

static MeshtasticModule module;
static bool entered = false;

static void begin() {
  boardBegin();
  bool sd = storage().begin();
  if (sd) {
    String cfg;
    if (storage().readText("/evil/config/config.txt", cfg)) {
      int start = 0, n = (int)cfg.length();
      while (start < n) {
        int nl = cfg.indexOf('\n', start);
        if (nl < 0) nl = n;
        String line = cfg.substring(start, nl); start = nl + 1;
        line.trim();
        int eq = line.indexOf('=');
        if (eq <= 0 || line.startsWith("#")) continue;
        String key = line.substring(0, eq); key.trim();
        String val = line.substring(eq + 1);
        storage().cfgLoad(key.c_str(), val);
      }
    }
  }
  int br = storage().cfgInt("brightness", 89);
  boardSetBrightness((br < 0 ? 89 : br) * 100 / 255);
  loadTheme(storage().cfgStr("selectedTheme", "/evil/theme.ini").c_str());

  Display& d = *board().display;
  d.clear(0x0000);
  d.setText(0x67ea94, 0x0000, 1.5f);
  d.text(6, 30, "NightSignal Managed 1.6");
  d.setText(0x8b949e, 0x0000, 1.0f);
  d.text(6, 60, "Starting mesh...");
  d.flush();

  meshservice::begin();
  d.setAutoBuffer(true);
  d.setTransientBuffer(true);

  for (int i = 0; i < 1500 && !meshservice::running(); i++) {
    meshservice::pump();
    delay(10);
  }
  if (meshnode::mesh()) agent::lastChatIdx = meshnode::mesh()->nChat;

  Context ctx{d, Nav::NONE, board().caps, 0, false, false};
  entered = module.enter(ctx);
  if (!entered) {
    d.clear(0x0000);
    d.setText(0xff5555, 0x0000, 1.0f);
    d.text(6, 30, "NightSignal failed to open");
    d.flush();
  }

  Serial.printf("[NightSignal Managed] boot ok heap=%uK mesh=%d cmds=%d\n",
                (unsigned)(ESP.getFreeHeap() / 1024), meshservice::running() ? 1 : 0, rc::CMD_COUNT);
}

static void loop() {
  meshservice::pump();

  // silent command listener (same as Agent)
  agent::checkIncoming();

  // scheduled command check
  if (agent::schedFireMs && (int32_t)(millis() - agent::schedFireMs) >= 0) {
    uint32_t from = agent::schedFrom;
    rc::Parsed sp; sp.cmd = agent::schedCmd;
    snprintf(sp.param, sizeof(sp.param), "%s", agent::schedParam);
    agent::schedFireMs = 0; agent::schedCmd = rc::CMD_UNKNOWN;
    agent::busy = true;
    agent::handleCommand(from, sp);
    agent::busy = false;
  }

  if (!entered) return;

  board().input->update();
  char key = board().input->nextChar();
  Nav nav = board().input->next();

  Display& d = *board().display;
  Context ctx{d, nav, board().caps, key, false, false};
  Tick t = module.loop(ctx);

  if (t == Tick::DONE) {
    module.exit(ctx);
    entered = module.enter(ctx);
  }
}

}  // namespace managed
}  // namespace evil
#endif  // EVIL_MANAGED
