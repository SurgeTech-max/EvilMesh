#pragma once
// Commander Remote module: send commands to EvilAgent devices over NightSignal DMs.
// Registered under CAT_MESH when EVIL_COMMANDER is defined.
#ifdef EVIL_COMMANDER
#include "../../../core/module.h"
#include "../meshtastic/meshnode.h"
#include "../meshtastic/meshservice.h"
#include "remote_proto.h"

namespace evil {

class CommanderRemoteModule : public Module {
 public:
  const char* name() const override { return "Remote"; }
  uint32_t    caps() const override { return CAP_LORA | CAP_SD | CAP_KEYBOARD; }
  uint16_t    heapBudgetK() const override { return 8; }
  bool enter(Context& ctx) override;
  Tick loop(Context& ctx) override;
  void exit(Context& ctx) override;

 private:
  enum Page { NODES, COMMANDS, PARAM, WAITING, RESULTS, HELP };
  struct State {
    Page page;
    int nodeSel, cmdSel, resultScroll;
    uint32_t targetNode;
    char targetName[24];
    char param[64];
    bool paramEditing;
    // result collection
    char resultBuf[1024];
    int resultLen;
    int resultParts, resultTotal;
    uint32_t sentMs;
    bool gotResult;
    bool timedOut;
    int chatIdx;
    MtMesh* M;
  };
  State* s_ = nullptr;

  void drawNodes(Context& ctx);
  void drawCommands(Context& ctx);
  void drawParam(Context& ctx);
  void drawWaiting(Context& ctx);
  void drawResults(Context& ctx);
  void drawHelp(Context& ctx);
  void collectResults();
  void sendCommand(rc::Cmd cmd, const char* param);
};

// ---- colors (same as NightSignal) ----
namespace cmdr {
  static constexpr Color rgb(uint32_t c) { return (Color)((c >> 8 & 0xf800) | (c >> 5 & 0x07e0) | (c >> 3 & 0x001f)); }
  static const Color BG = rgb(0x0d1117), DIM = rgb(0x8b949e), WHT = rgb(0xffffff);
  static const Color GR = rgb(0x7ee787), RD = rgb(0xff5555), YE = rgb(0xffd479);
  static const Color CY = rgb(0x8be9fd), TITLE = rgb(0x67ea94), HL = rgb(0x1b2436);
}

bool CommanderRemoteModule::enter(Context& ctx) {
  if (!meshservice::running()) return false;
  s_ = new State();
  if (!s_) return false;
  memset(s_, 0, sizeof(State));
  s_->page = NODES;
  s_->M = meshnode::mesh();
  if (!s_->M) { delete s_; s_ = nullptr; return false; }
  s_->chatIdx = s_->M->nChat;
  return true;
}

void CommanderRemoteModule::exit(Context& ctx) {
  delete s_;
  s_ = nullptr;
}

void CommanderRemoteModule::drawNodes(Context& ctx) {
  Display& d = ctx.display;
  d.clear(cmdr::BG);
  d.setText(cmdr::TITLE, cmdr::BG, 1.0f);
  d.text(6, 2, "REMOTE: Select Agent");
  int y = 16;
  int shown = 0;
  for (int i = 0; i < s_->M->nNodes && y < d.height() - 14; i++) {
    const MtNodeRec* n = &s_->M->nodes[i];
    if (n->num == s_->M->myNum) continue;
    Color bg = (shown == s_->nodeSel) ? cmdr::HL : cmdr::BG;
    Color fg = (shown == s_->nodeSel) ? cmdr::GR : cmdr::WHT;
    char line[40];
    if (n->hasUser && n->longName[0])
      snprintf(line, sizeof(line), "%.20s !%04lx", n->longName, (unsigned long)(n->num & 0xFFFF));
    else
      snprintf(line, sizeof(line), "!%08lx", (unsigned long)n->num);
    d.setText(fg, bg, 1.0f);
    d.fillRect(0, y, d.width(), 12, bg);
    d.text(6, y, line);
    y += 12;
    shown++;
  }
  if (shown == 0) {
    d.setText(cmdr::DIM, cmdr::BG, 1.0f);
    d.text(6, 30, "No other nodes seen yet");
  }
  d.setText(cmdr::DIM, cmdr::BG, 1.0f);
  d.text(6, d.height() - 12, "Enter=select  h=help  Esc=back");
  d.flush();
}

void CommanderRemoteModule::drawCommands(Context& ctx) {
  Display& d = ctx.display;
  d.clear(cmdr::BG);
  d.setText(cmdr::TITLE, cmdr::BG, 1.0f);
  char title[40]; snprintf(title, sizeof(title), "CMD -> %s", s_->targetName);
  d.text(6, 2, title);
  int y = 16;
  for (int i = 0; i < rc::CMD_COUNT && y < d.height() - 14; i++) {
    Color bg = (i == s_->cmdSel) ? cmdr::HL : cmdr::BG;
    Color fg = (i == s_->cmdSel) ? cmdr::GR : cmdr::WHT;
    d.setText(fg, bg, 1.0f);
    d.fillRect(0, y, d.width(), 12, bg);
    char line[48]; snprintf(line, sizeof(line), " %s", rc::kCmds[i].name);
    d.text(6, y, line);
    y += 12;
  }
  d.setText(cmdr::DIM, cmdr::BG, 1.0f);
  d.text(6, d.height() - 12, "Enter=send  Esc=back");
  d.flush();
}

void CommanderRemoteModule::drawParam(Context& ctx) {
  Display& d = ctx.display;
  d.clear(cmdr::BG);
  d.setText(cmdr::TITLE, cmdr::BG, 1.0f);
  rc::Cmd cmd = (rc::Cmd)s_->cmdSel;
  char title[48]; snprintf(title, sizeof(title), "%s: Enter param", rc::kCmds[cmd].name);
  d.text(6, 2, title);
  d.setText(cmdr::WHT, cmdr::BG, 1.0f);
  d.text(6, 30, rc::kCmds[cmd].desc);
  d.setText(cmdr::CY, cmdr::BG, 1.0f);
  char line[80]; snprintf(line, sizeof(line), "> %s_", s_->param);
  d.text(6, 50, line);
  d.setText(cmdr::DIM, cmdr::BG, 1.0f);
  d.text(6, d.height() - 12, "Enter=send  Esc=cancel");
  d.flush();
}

void CommanderRemoteModule::drawWaiting(Context& ctx) {
  Display& d = ctx.display;
  d.clear(cmdr::BG);
  d.setText(cmdr::TITLE, cmdr::BG, 1.0f);
  d.text(6, 2, "Waiting for result...");
  uint32_t elapsed = (millis() - s_->sentMs) / 1000;
  char line[40]; snprintf(line, sizeof(line), "%lus elapsed", (unsigned long)elapsed);
  d.setText(cmdr::DIM, cmdr::BG, 1.0f);
  d.text(6, 20, line);
  if (s_->resultLen > 0) {
    d.setText(cmdr::GR, cmdr::BG, 1.0f);
    d.text(6, 36, "Data arriving...");
  }
  d.text(6, d.height() - 12, "Esc=cancel");
  d.flush();
}

void CommanderRemoteModule::drawResults(Context& ctx) {
  Display& d = ctx.display;
  d.clear(cmdr::BG);
  d.setText(cmdr::TITLE, cmdr::BG, 1.0f);
  d.text(6, 2, s_->timedOut ? "TIMEOUT (no response)" : "Result:");
  int y = 16;
  d.setText(cmdr::WHT, cmdr::BG, 1.0f);
  // wrap result text
  const char* p = s_->resultBuf;
  int lineH = 10;
  while (*p && y < d.height() - 14) {
    char line[42];
    int n = 0;
    while (*p && *p != '\n' && n < 40) line[n++] = *p++;
    line[n] = 0;
    if (*p == '\n') p++;
    // split on ';' for readability
    d.text(6, y, line);
    y += lineH;
  }
  d.setText(cmdr::DIM, cmdr::BG, 1.0f);
  d.text(6, d.height() - 12, "Esc=back  Enter=new cmd");
  d.flush();
}

void CommanderRemoteModule::drawHelp(Context& ctx) {
  Display& d = ctx.display;
  d.clear(cmdr::BG);
  d.setText(cmdr::TITLE, cmdr::BG, 1.0f);
  d.text(6, 2, "Remote Commander Help");
  int y = 16;
  auto line = [&](Color fg, const char* s) { d.setText(fg, cmdr::BG, 1.0f); d.text(6, y, s); y += 10; };
  line(cmdr::WHT, "1. Select a target Agent node");
  line(cmdr::WHT, "2. Pick a command to send");
  line(cmdr::WHT, "3. View the result");
  line(cmdr::DIM, "");
  line(cmdr::GR, "Commands:");
  for (int i = 0; i < rc::CMD_COUNT && y < d.height() - 30; i++) {
    char l[60]; snprintf(l, sizeof(l), " %s - %s", rc::kCmds[i].name, rc::kCmds[i].desc);
    line(cmdr::CY, l);
  }
  if (y < d.height() - 20) {
    line(cmdr::DIM, "");
    line(cmdr::DIM, "Target must run EvilAgent FW");
    line(cmdr::DIM, "on the same Meshtastic channel.");
  }
  d.setText(cmdr::DIM, cmdr::BG, 1.0f);
  d.text(6, d.height() - 12, "Press any key to return");
  d.flush();
}

void CommanderRemoteModule::sendCommand(rc::Cmd cmd, const char* param) {
  char msg[200];
  rc::formatCommand(msg, sizeof(msg), cmd, param);
  const char* why = "";
  meshnode::sendText(msg, s_->targetNode, 0, 0, false, &why);
  s_->sentMs = millis();
  s_->gotResult = false;
  s_->timedOut = false;
  s_->resultBuf[0] = 0;
  s_->resultLen = 0;
  s_->resultParts = 0;
  s_->resultTotal = 0;
  s_->chatIdx = s_->M->nChat;
  s_->page = WAITING;
}

void CommanderRemoteModule::collectResults() {
  while (s_->chatIdx < s_->M->nChat) {
    MtChat* c = &s_->M->chat[s_->chatIdx];
    s_->chatIdx++;
    if (c->from != s_->targetNode) continue;
    if (!rc::isResult(c->text)) continue;
    // extract data after "!RR|"
    const char* body = c->text + rc::PREFIX_LEN;
    int room = (int)sizeof(s_->resultBuf) - s_->resultLen - 2;
    if (room > 0) {
      int n = snprintf(s_->resultBuf + s_->resultLen, (size_t)room, "%s\n", body);
      if (n > 0) s_->resultLen += n < room ? n : room;
    }
    // check for BUSY
    if (strncmp(body, "BUSY", 4) == 0) { s_->gotResult = true; }
    // check for DONE or final part or single response
    else if (strstr(body, "DONE") || !strchr(body, '/') || strncmp(body, "UNKNOWN", 7) == 0 ||
             strncmp(body, "PING", 4) == 0 || strncmp(body, "STATUS", 6) == 0 ||
             strncmp(body, "RESTART", 7) == 0 || strncmp(body, "WIFI_STATUS", 11) == 0 ||
             strncmp(body, "BLE_STATUS", 10) == 0) {
      s_->gotResult = true;
    }
    // check multi-part: last part
    const char* slash = strchr(body, '/');
    if (slash) {
      int part = 0, total = 0;
      // "CMD|N/M|data" - find the numbers
      const char* pipe1 = strchr(body, '|');
      if (pipe1) {
        sscanf(pipe1 + 1, "%d/%d", &part, &total);
        if (part > 0 && total > 0 && part >= total) s_->gotResult = true;
      }
    }
  }
  if (!s_->gotResult && millis() - s_->sentMs > 30000) {
    s_->timedOut = true;
    s_->gotResult = true;
  }
}

Tick CommanderRemoteModule::loop(Context& ctx) {
  meshservice::pumpFromInput();

  switch (s_->page) {
    case NODES: {
      drawNodes(ctx);
      if (ctx.nav == Nav::DOWN) {
        int shown = 0;
        for (int i = 0; i < s_->M->nNodes; i++) if (s_->M->nodes[i].num != s_->M->myNum) shown++;
        if (shown > 0 && s_->nodeSel < shown - 1) s_->nodeSel++;
      }
      if (ctx.nav == Nav::UP && s_->nodeSel > 0) s_->nodeSel--;
      if (ctx.nav == Nav::SELECT) {
        int shown = 0;
        for (int i = 0; i < s_->M->nNodes; i++) {
          if (s_->M->nodes[i].num == s_->M->myNum) continue;
          if (shown == s_->nodeSel) {
            s_->targetNode = s_->M->nodes[i].num;
            if (s_->M->nodes[i].hasUser && s_->M->nodes[i].longName[0])
              snprintf(s_->targetName, sizeof(s_->targetName), "%.20s", s_->M->nodes[i].longName);
            else
              snprintf(s_->targetName, sizeof(s_->targetName), "!%08lx", (unsigned long)s_->M->nodes[i].num);
            s_->page = COMMANDS;
            s_->cmdSel = 0;
            break;
          }
          shown++;
        }
      }
      if (ctx.key == 'h' || ctx.key == 'H') s_->page = HELP;
      if (ctx.nav == Nav::BACK) return Tick::DONE;
      break;
    }
    case COMMANDS: {
      drawCommands(ctx);
      if (ctx.nav == Nav::DOWN && s_->cmdSel < rc::CMD_COUNT - 1) s_->cmdSel++;
      if (ctx.nav == Nav::UP && s_->cmdSel > 0) s_->cmdSel--;
      if (ctx.nav == Nav::SELECT) {
        rc::Cmd cmd = (rc::Cmd)s_->cmdSel;
        if (rc::kCmds[cmd].hasParam) {
          s_->param[0] = 0;
          s_->paramEditing = true;
          s_->page = PARAM;
        } else {
          sendCommand(cmd, nullptr);
        }
      }
      if (ctx.nav == Nav::BACK) { s_->page = NODES; }
      break;
    }
    case PARAM: {
      drawParam(ctx);
      if (ctx.key == '\b' || ctx.key == 127) {
        int n = (int)strlen(s_->param);
        if (n > 0) s_->param[n - 1] = 0;
      } else if (ctx.key >= ' ' && ctx.key <= '~' && strlen(s_->param) < sizeof(s_->param) - 1) {
        int n = (int)strlen(s_->param);
        s_->param[n] = ctx.key;
        s_->param[n + 1] = 0;
      }
      if (ctx.nav == Nav::SELECT && strlen(s_->param) > 0) {
        sendCommand((rc::Cmd)s_->cmdSel, s_->param);
      }
      if (ctx.nav == Nav::BACK) { s_->page = COMMANDS; }
      break;
    }
    case WAITING: {
      collectResults();
      drawWaiting(ctx);
      if (s_->gotResult) s_->page = RESULTS;
      if (ctx.nav == Nav::BACK) {
        s_->timedOut = true;
        s_->page = RESULTS;
      }
      break;
    }
    case RESULTS: {
      drawResults(ctx);
      if (ctx.nav == Nav::BACK) s_->page = COMMANDS;
      if (ctx.nav == Nav::SELECT) s_->page = COMMANDS;
      break;
    }
    case HELP: {
      drawHelp(ctx);
      if (ctx.key || ctx.nav != Nav::NONE) s_->page = NODES;
      break;
    }
  }
  return Tick::CONTINUE;
}

}  // namespace evil
#endif  // EVIL_COMMANDER
