#include "meshtastic.h"

#ifndef EVIL_LITE
#include <Arduino.h>

#include "../../../core/board.h"
#include "../../../core/storage.h"
#include "core/mtchan.h"
#include "core/mtstore.h"
#include "core/olderlog.h"
#include "meshnode.h"
#include "meshradio.h"
#include "meshservice.h"
#include "meshsound.h"
#if defined(EVIL_COMMANDER) || defined(EVIL_AGENT) || defined(EVIL_MANAGED)
#include "../remote/remote_proto.h"
#endif

namespace evil {

#if defined(EVIL_COMMANDER) || defined(EVIL_AGENT) || defined(EVIL_MANAGED)
static bool isRcProto(const MtChat* c) { return rc::isProtocol(c->text); }
#else
static bool isRcProto(const MtChat*) { return false; }
#endif

// NightSignal's screens (its src/mtapp.cpp) drawn on Evil's Display: 240 x 135, 6 x 8 letters, 38 to a line.
static constexpr Color rgb(uint32_t c) { return (Color)((c >> 8 & 0xf800) | (c >> 5 & 0x07e0) | (c >> 3 & 0x001f)); }
static constexpr Color BG = rgb(0x0d1117), DIM = rgb(0x8b949e), WHT = rgb(0xffffff), GRID = rgb(0x273040), HL = rgb(0x1b2436),
                       YE = rgb(0xffd479), GR = rgb(0x7ee787), CY = rgb(0x8be9fd), RD = rgb(0xff5555), TITLE = rgb(0x67ea94), OR = rgb(0xffaa55);
static const int PRIV = MT_CHANNELS;                // a conversation: a channel (0 to 7), or PRIV and with whom
static const int CONVS = MT_CHANNELS + MT_CHAT;

struct Conv { int v; uint32_t who; };
struct Pages { Older o; OlderFile file; fs::File f; MtChat chat; char oldest[48]; bool first; };

struct MeshtasticModule::Screens {
  enum Page { LIST, CONV, NODES, INFO, OLDER, PATH, SOUND } page = LIST, back = LIST, soundBack = LIST;
  Conv sel = {0, 0}, cur = {0, 0};                  // the row chosen on the list; the conversation open
  int scroll = 0, topScroll = 0, nodeSel = 0;
  int soundSel = 0;
  char find[14] = "";                               // typed on the node list: only names or numbers with it are listed
  bool composing = false;
  char draft[MT_TEXT_MAX + 1] = "";
  Conv draftTo = {0, 0};
  uint32_t draftReply = 0, draftReplyTo = 0;
  char note[56] = "";
  char dmText[96];
  uint32_t noteMs = 0, drawnMs = 0;
  bool redraw = true;
  Conv newsAt = {0, 0};                             // where Tab goes: the last text announced
  bool newsSet = false;
  Pages* old = nullptr;                             // the pages before the ones in memory, while they are open
  MtMesh* M = nullptr;                              // null until the node runs
  Display& g;

  explicit Screens(Display& d) : g(d) {}
  ~Screens() { closeOlder(); }

  void say(const char* s) { snprintf(note, sizeof(note), "%s", s); noteMs = millis(); redraw = true; }

  void drawStart() {
    const char* why;
    const char* step = meshservice::progress(&why);
    redraw = false;
    drawnMs = millis();
    g.clear(BG);
    put(6, 2, TITLE, "NIGHTSIGNAL");
    char line[40];
    if (step) { snprintf(line, sizeof(line), "starting: %.24s", step); put(6, 30, DIM, line); }
    else for (int y = 30; *why && y < 70; y += 12) { snprintf(line, sizeof(line), "%.38s", why); put(6, y, RD, line); why += strlen(line); }
    put(6, 120, DIM, "Back leaves");
    g.flush();
  }

  // ---- drawing helpers
  void put(int x, int y, Color fg, const char* s, Color bg = BG) { g.setText(fg, bg, 1.0f); g.text(x, y, s); }
  void putf(int x, int y, Color fg, Color bg, const char* fmt, ...) __attribute__((format(printf, 6, 7))) {
    char b[64];
    va_list a;
    va_start(a, fmt);
    vsnprintf(b, sizeof(b), fmt, a);
    va_end(a);
    put(x, y, fg, b, bg);
  }
  void header(const char* title, const char* right, Color rightCol) {
    g.clear(BG);
    put(6, 2, TITLE, title);
    put(g.width() - 6 - 6 * (int)strlen(right), 2, rightCol, right);
    g.drawFastHLine(0, 12, g.width(), GRID);
  }
  void footer(const char* hint) {
    if (note[0] && millis() - noteMs < 4000) put(6, 126, YE, note);
    else { note[0] = 0; put(6, 126, DIM, hint); }
    g.flush();
  }
  void lock(int x, int y) { g.drawRect(x + 1, y, 4, 4, GR); g.fillRect(x, y + 3, 6, 4, GR); }
  const char* chName(int c) { return mtChName(&M->chans, c, meshnode::presetName()); }

  // ---- conversations
  uint32_t otherOf(const MtChat* c) { return c->from == M->myNum ? c->to : c->from; }
  bool inConv(const MtChat* c, const Conv& v) { return v.v == PRIV ? c->to != MT_BROADCAST && otherOf(c) == v.who : c->to == MT_BROADCAST && c->ch == v.v; }
  Conv convOf(const MtChat* c) { return c->to == MT_BROADCAST ? Conv{c->ch, 0} : Conv{PRIV, otherOf(c)}; }
  int convs(Conv* out) {                            // the channels that are on, by number; then the private ones, newest first
    int n = 0;
    for (int i = 0; i < MT_CHANNELS; i++) if (i == 0 || M->chans.ch[i].role != MT_CH_OFF) out[n++] = {i, 0};
    const int chans = n;
    for (int i = M->nChat - 1; i >= 0; i--) {
      const Conv c = convOf(&M->chat[i]);
      bool have = c.v != PRIV;
      for (int j = chans; j < n; j++) have |= out[j].who == c.who;
      if (!have) out[n++] = c;
    }
    return n;
  }
  static int rowOf(const Conv* c, int n, const Conv& s) {
    for (int i = 0; i < n; i++) if (c[i].v == s.v && c[i].who == s.who) return i;
    return 0;
  }
  void openConv(const Conv& c) {
    closeOlder();
    cur = sel = c;
    scroll = 0;
    page = CONV;
    if (c.v == PRIV && c.who) mtmAskName(M, c.who, millis(), MT_ASK_OPENED);
  }

  void drawList() {
    char right[40];
    Color col = GR;
    if (!meshradio::up()) { snprintf(right, sizeof(right), "%s", meshradio::why()); col = RD; }
    else snprintf(right, sizeof(right), "%d node%s heard", M->nNodes, M->nNodes == 1 ? "" : "s");
    header("NIGHTSIGNAL", right, col);
    if (meshsound::silenced()) meshsound::icon(g, 78, 1, OR);   // why nothing beeped
    Conv c[CONVS];
    const int n = convs(c), at = rowOf(c, n, sel), rows = 5, rh = 22, y0 = 15, top = at < rows ? 0 : at - rows + 1;
    sel = c[at];
    for (int i = 0; i < rows && top + i < n; i++) {
      const Conv& v = c[top + i];
      const bool priv = v.v == PRIV, key = priv && mtmPkiFor(M, v.who);
      const int y = y0 + i * rh;
      const Color bg = top + i == at ? HL : BG;
      if (bg == HL) g.fillRect(2, y - 1, g.width() - 4, rh - 1, HL);
      const MtChat* last = nullptr;
      int unread = 0;
      for (int k = 0; k < M->nChat; k++) if (inConv(&M->chat[k], v) && !isRcProto(&M->chat[k])) { last = &M->chat[k]; unread += last->unread; }
      // the right end first: who can read it, muted, new texts
      int x = g.width() - 6;
      const auto tag = [&](const char* t, Color tc) { x -= (int)strlen(t) * 6; put(x, y, tc, t, bg); x -= 6; };
      if (key) { x -= 6; lock(x, y); x -= 3; }
      tag(priv ? (key ? "private" : "no key yet") : mtChOpen(&M->chans, v.v) ? "public" : "own key", key ? GR : DIM);
      const MtNodeRec* r = priv ? mtmNode(M, v.who) : nullptr;
      if (priv ? r && (r->flags & MT_NF_MUTED) : M->chans.ch[v.v].muted) tag("muted", DIM);
      else if (!meshsound::level(priv, false)) tag("no sound", DIM);   // by the Sound page
      if (unread) { char t[12]; snprintf(t, sizeof(t), "%d new", unread); tag(t, OR); }
      char nm[48];
      if (priv) mtmNodeName(M, v.who, nm, sizeof(nm)); else snprintf(nm, sizeof(nm), "%d %s", v.v, chName(v.v));
      const int room = (x - 6) / 6;
      if (priv) {                                   // last heard, where the whole name leaves room for it
        char h[12], ago[24];
        uint32_t secs;
        bool mqtt;
        mtHeardShort(h, sizeof(h), mtmLastHeard(M, v.who, millis(), meshnode::unixNow(), &secs, &mqtt), secs);
        if (h[0] && snprintf(ago, sizeof(ago), "heard %s ago", h) + (int)strlen(nm) + 1 <= room) tag(ago, DIM);
      }
      if ((int)strlen(nm) > room) strcpy(nm + room - 2, "..");
      put(6, y, priv ? YE : CY, nm, bg);
      char t[40], who[20] = "";
      if (!last) snprintf(t, sizeof(t), "no texts yet");
      else {
        if (last->from == M->myNum) snprintf(who, sizeof(who), "you: ");
        else if (!priv) { mtmNodeName(M, last->from, nm, sizeof(nm)); snprintf(who, sizeof(who), "%.12s: ", nm); }
        const int left = 38 - (int)strlen(who);
        const bool cut = (int)strlen(last->text) > left;
        snprintf(t, sizeof(t), "%s%.*s%s", who, cut ? left - 3 : left, last->text, cut ? "..." : "");
      }
      put(6, y + 10, unread ? WHT : DIM, t, bg);
    }
    if (top > 0) g.fillTriangle(235, 18, 239, 18, 237, 15, DIM);
    if (top + rows < n) g.fillTriangle(235, 121, 239, 121, 237, 124, DIM);
    if (n < rows) put(6, y0 + n * rh + 4, DIM, "n = write to one person");
    footer("Enter=open n=new i=info v=sound ESC");
  }

  // ---- one conversation
  static char mark(const MtChat* c) {
    switch (c->state) {
      case MTC_SENDING: return '>';
      case MTC_SENT: return '-';
      case MTC_HEARD: return '~';
      case MTC_DELIVERED: return '+';
      case MTC_FAILED: return '!';
      default: return ' ';
    }
  }
  const char* dmState(const MtChat* c) {            // a direct message's state in words
    if (c->to == MT_BROADCAST) return "";
    if (c->state == MTC_FAILED)
      return c->why == MTW_OLD_KEY ? " [refused: old key]" : c->why == MTW_WANTS_PRIVATE ? " [refused: needs key]"
             : c->why == MTW_NO_ACK ? " [no answer]" : c->why == MTW_NONE ? " [not delivered]" : " [refused]";
    for (int i = 0; i < MT_TXQ; i++) if (M->tx[i].used && M->tx[i].keyWait && M->tx[i].id == c->id) return " [waiting for key]";
    if (c->state == MTC_HEARD) return c->unlocked ? " [relayed, no answer; unlocked]" : " [relayed, no answer yet]";
    return c->unlocked ? " [unlocked]" : "";
  }
  static bool unanswered(const MtChat* c) { return c->state == MTC_HEARD || (c->state == MTC_FAILED && c->why == MTW_NO_ACK); }
  const char* dmNote(const MtChat* c) {             // beside the newest text without an answer also: when the other was last heard
    const char* n = dmState(c);
    if (c->to == MT_BROADCAST || !unanswered(c)) return n;
    const uintptr_t at = (uintptr_t)c, from = (uintptr_t)M->chat;
    if (at < from || at >= from + sizeof(M->chat)) return n;   // (the page of older texts gives a copy, not one of these)
    for (const MtChat* x = &M->chat[M->nChat - 1]; x > c; x--) if (x->to == c->to && x->from == M->myNum && unanswered(x)) return n;
    snprintf(dmText, sizeof(dmText), "%.*s; %s]", (int)strlen(n) - 1, n, meshnode::heardWords(c->to));
    return dmText;
  }
  void chatText(const MtChat* c, char* buf, size_t cap) {
    const char* reply = c->replyId && !c->reaction ? "> " : "";
    if (c->from == M->myNum) snprintf(buf, cap, "%c you%s: %s%s", mark(c), dmNote(c), reply, c->text);
    else { char who[40]; mtmNodeName(M, c->from, who, sizeof(who)); snprintf(buf, cap, "%s: %s%s", who, reply, c->text); }
  }
  Color chatCol(const MtChat* c) { return c->from == M->myNum ? (c->state == MTC_FAILED ? RD : GR) : c->to == M->myNum ? YE : WHT; }
  static int lineOf(const char* s, int cols) {      // how much of a text the next line takes: to its last space, a long word is cut
    const int len = (int)strlen(s);
    if (len <= cols) return len;
    for (int i = cols; i > cols / 2; i--) if (s[i] == ' ') return i;
    return cols;
  }
  static int linesOf(const char* s, int cols) {
    int n = 0;
    while (*s) { s += lineOf(s, cols); while (*s == ' ') s++; n++; }
    return n;
  }

  void drawConv() {
    const bool priv = cur.v == PRIV, key = priv && mtmPkiFor(M, cur.who);
    char title[48], nm[40] = "", buf[MT_TEXT_MAX + 128];
    const char* right = priv ? (key ? "only you two" : "no key yet") : mtChOpen(&M->chans, cur.v) ? "anyone can read" : "own key";
    Color col = key ? GR : DIM;
    if (!meshradio::up()) { right = meshradio::why(); col = RD; }
    if (priv) { mtmNodeName(M, cur.who, nm, sizeof(nm)); snprintf(title, sizeof(title), "%s: %s", key ? "PRIVATE" : "DIRECT", nm); }
    else snprintf(title, sizeof(title), "CHANNEL %d %s", cur.v, chName(cur.v));
    const bool quiet = !meshsound::level(priv, false);
    title[37 - (int)strlen(right) - 2 * quiet] = 0;
    header(title, right, col);
    if (quiet) meshsound::icon(g, g.width() - 6 - 6 * (int)strlen(right) - 14, 1, OR);
    const int wide = 36, rows = (composing ? 9 : 13) - priv, top = 16 + 8 * priv;   // (the last two columns are the padlock's and the tick's)
    if (priv) {                                     // is it on the air?
      bool lately;
      const char* w = meshnode::heardWords(cur.who, &lately);
      put(6, 15, lately ? GR : DIM, w);
      if (strlen(w) <= 26) put(g.width() - 6 - 11 * 6, 15, DIM, "h=path test");
    }
    int nl = 0;
    for (int i = 0; i < M->nChat; i++) if (inConv(&M->chat[i], cur) && !isRcProto(&M->chat[i])) { chatText(&M->chat[i], buf, sizeof(buf)); nl += linesOf(buf, wide); }
    topScroll = nl > rows ? nl - rows : 0;
    scroll = constrain(scroll, 0, topScroll);
    const int first = nl > rows + scroll ? nl - rows - scroll : 0;
    int at = 0;
    for (int i = 0; i < M->nChat; i++) {
      MtChat* c = &M->chat[i];
      if (!inConv(c, cur) || isRcProto(c)) continue;
      const bool mine = c->from == M->myNum;
      chatText(c, buf, sizeof(buf));
      for (const char* s = buf; *s; at++) {
        const int part = lineOf(s, wide), y = top + (at - first) * 8;
        const bool head = s == buf, shown = at >= first && at < first + rows;
        if (shown) {
          char t[40];
          snprintf(t, sizeof(t), "%.*s", part, s);
          put(6, y, !head && mine ? GR : chatCol(c), t);
          if (head && mine) {                       // its mark in a colour of its own
            t[1] = 0;
            put(6, y, c->state == MTC_FAILED ? RD : c->state == MTC_DELIVERED ? GR : c->state == MTC_HEARD ? OR : DIM, t);
          }
          if (head && c->pki) lock(g.width() - 7, y);
          if (head && c->sigOk) {                   // a small tick: its signature was checked
            const int x = g.width() - (c->pki ? 15 : 8);
            g.drawLine(x, y + 3, x + 2, y + 5, GR);
            g.drawLine(x + 2, y + 5, x + 6, y + 1, GR);
          }
        }
        s += part;
        while (*s == ' ') s++;
      }
      if (scroll == 0) c->unread = false;           // shown now; scrolled up, a new one is below the screen
    }
    if (nl == 0) {
      put(6, 30, DIM, priv ? "Nothing yet with this node." : "Nothing yet on this channel.");
      put(6, 42, DIM, !priv ? "Enter = write to everyone on it" : key ? "Enter = write; only you two can read it" : "Enter = write; its key is asked first");
      put(6, 52, DIM, !priv ? (mtChOpen(&M->chans, cur.v) ? "Anyone near can read this channel." : "Only those with its key can read it.")
                            : key ? "" : "Without it others here can read it.");
    }
    if (composing) {
      g.drawFastHLine(0, 90, g.width(), GRID);
      const int len = (int)strlen(draft), left = MT_TEXT_MAX - len, cols = 38, start = len > 2 * cols - 1 ? len - (2 * cols - 1) : 0;
      if (draftReply) { mtmNodeName(M, draftReplyTo, nm, sizeof(nm)); putf(6, 93, DIM, BG, "reply to %.14s (%d left):", nm, left); }
      else if (priv) putf(6, 93, DIM, BG, "to %.12s, %s (%d left):", nm, key ? "private" : "channel key", left);
      else putf(6, 93, DIM, BG, "to all on %d %s (%d left):", cur.v, chName(cur.v), left);
      const bool two = len - start >= cols;
      putf(6, 103, WHT, BG, "%.*s%s", cols, draft + start, two ? "" : "_");
      if (two) putf(6, 112, WHT, BG, "%s_", draft + start + cols);
      footer("Enter = send   ESC = leave it for later");
    } else footer("Enter=write r=reply +=ok n=nodes ESC");
  }

  // ---- the texts before the ones in memory, from the card (core/olderlog)
  static int pagesRead(void* ctx, uint32_t off, uint8_t* buf, int n) {
    fs::File& f = ((Screens*)ctx)->old->f;
    return f.seek(off) ? (int)f.read(buf, (size_t)n) : -1;
  }
  static bool pagesOldest(void* ctx, const char* line) { return olderSame(line, ((Screens*)ctx)->old->oldest); }
  static int pagesRows(void* ctx, const char* msg, const char* const* tails, int nTails, OlderRow* out, int cap, double* jd) {
    Screens* s = (Screens*)ctx;
    MtChat& c = s->old->chat;
    if (!mtsChatParse(msg, &c)) return 0;
    for (int i = 0; i < nTails; i++) {
      char kind;
      uint32_t a, b;
      uint8_t ch;
      if (mtsChParse(tails[i], &kind, &a, &b, &ch) && kind == 'Y') c.ch = ch;
    }
    if (!s->inConv(&c, s->cur)) return 0;
    *jd = c.unixT ? c.unixT / 86400.0 + 2440587.5 : 0;
    char buf[MT_TEXT_MAX + 128];
    s->chatText(&c, buf, sizeof(buf));
    return olderWrap(buf[0] == ' ' ? buf + 1 : buf, s->chatCol(&c), out, cap);
  }
  // The file is open only while a page is read: the node goes on writing to it.
  bool pagesStep(bool (*step)(Older*, const OlderFile*)) {
    old->o.failed = false;
    old->f = storage().exists(meshnode::CHAT_OLD_PATH) ? storage().open(meshnode::CHAT_OLD_PATH, FILE_READ, false) : fs::File();
    if (!old->f) return false;
    old->file = {(uint32_t)old->f.size(), pagesRead, pagesRows, this};
    const bool ok = step ? step(&old->o, &old->file) : olderOpen(&old->o, &old->file, pagesOldest);
    old->f.close();
    return ok;
  }
  void openOlder() {
    if (M->nChat == 0) { say("nothing older on the card"); return; }
    if (!(old = new (std::nothrow) Pages())) { say("not enough memory"); return; }
    const MtChat* c = &M->chat[0];
    snprintf(old->oldest, sizeof(old->oldest), "C,%08lx,%08lx,%08lx,", (unsigned long)c->from, (unsigned long)c->to, (unsigned long)c->id);
    if (!pagesStep(nullptr)) {
      say(old->o.failed ? "the card could not be read" : "nothing older on the card");
      closeOlder();
      return;
    }
    old->first = old->o.start == 0;
    page = OLDER;
  }
  void closeOlder() { delete old; old = nullptr; if (page == OLDER) page = CONV; }
  void drawOlder() {
    char right[24] = "";
    if (old->o.jd > 2451545.0) {                    // the day of the page's first message (UTC)
      const time_t t = (time_t)((old->o.jd - 2440587.5) * 86400.0);
      struct tm tm;
      gmtime_r(&t, &tm);
      strftime(right, sizeof(right), "from %Y-%m-%d", &tm);
    }
    header("OLDER MESSAGES", right, DIM);
    for (int i = 0; i < old->o.n; i++) put(6, 16 + i * 10, old->o.row[i].col, old->o.row[i].t);
    footer(old->first ? "the first message  .=newer  ESC=back" : ";=older  .=newer  ESC=back");
  }

  // ---- the node list
  static bool hasText(const char* in, const char* what) {
    const size_t n = strlen(what);
    for (; *in; in++) if (!strncasecmp(in, what, n)) return true;
    return n == 0;
  }
  int nodesFound(int* idx) {
    const int n = mtmNodesByHeard(M, idx, MT_NODES);
    int k = 0;
    for (int i = 0; i < n; i++) {
      const MtNodeRec* r = &M->nodes[idx[i]];
      char nm[40], id[12];
      mtmNodeName(M, r->num, nm, sizeof(nm));
      snprintf(id, sizeof(id), "!%08lx", (unsigned long)r->num);
      if (hasText(nm, find) || (r->hasUser && hasText(r->shortName, find)) || hasText(id, find)) idx[k++] = idx[i];
    }
    return k;
  }
  void drawNodes() {
    char right[24], title[32];
    int heard = 0, before = 0;
    for (int i = 0; i < M->nNodes; i++) { heard += M->nodes[i].heard; before += !M->nodes[i].heard && M->nodes[i].restored; }
    if (before) snprintf(right, sizeof(right), "%d heard, %d before", heard, before); else snprintf(right, sizeof(right), "%d heard", heard);
    snprintf(title, sizeof(title), find[0] ? "WRITE TO: %s_" : "WRITE TO:", find);
    header(title, right, DIM);
    int idx[MT_NODES];
    const int n = nodesFound(idx), rows = 9;
    nodeSel = constrain(nodeSel, 0, n > 0 ? n - 1 : 0);
    const int top = nodeSel < rows ? 0 : nodeSel - rows + 1;
    const uint32_t now = millis(), un = meshnode::unixNow();
    for (int i = 0; i < rows && top + i < n; i++) {
      const MtNodeRec* r = &M->nodes[idx[top + i]];
      const int y = 16 + i * 10;
      const Color bg = top + i == nodeSel ? HL : BG;
      if (bg == HL) g.fillRect(2, y - 1, g.width() - 4, 10, HL);
      uint32_t secs;
      bool mqtt;
      const bool dated = mtmLastHeard(M, r->num, now, un, &secs, &mqtt);   // (the same as in the conversation)
      const unsigned long ago = secs;
      char when[12], hops[6] = "?", nm[40];
      if (!dated) snprintf(when, sizeof(when), "old");   // from the card, no clock yet
      else if (ago >= 172800) snprintf(when, sizeof(when), "%lud", ago / 86400);
      else if (ago < 90) snprintf(when, sizeof(when), "%lus", ago);
      else if (ago < 5400) snprintf(when, sizeof(when), "%lum", ago / 60);
      else snprintf(when, sizeof(when), "%luh", ago / 3600);
      if (r->hops >= 0) snprintf(hops, sizeof(hops), "%d", (int)r->hops);
      mtmNodeName(M, r->num, nm, sizeof(nm));
      put(6, y, CY, r->hasUser ? r->shortName : "--", bg);
      putf(36, y, r->heard ? WHT : DIM, bg, "%.20s", nm);
      putf(162, y, DIM, bg, "%s h%s %+d", when, hops, (int)r->snr);
    }
    if (n == 0) put(6, 30, DIM, find[0] ? "No node with that in its name." : "No nodes heard yet.");
    else {                                          // what the chosen node last said about itself
      const MtNodeTele& t = M->nodes[idx[nodeSel]].tele;
      char a[64] = "";
      int o = 0;
      const auto add = [&](const char* fmt, auto... v) { if (o < 40) o += snprintf(a + o, sizeof(a) - (size_t)o, fmt, v...); };
      if (t.devMs) {
        if (t.has & MT_TH_BAT) { if (t.battery > 100) add("%s", "powered "); else add("bat %u%% ", (unsigned)t.battery); }
        if (t.has & MT_TH_V) add("%u.%02uV ", t.mV / 1000u, t.mV % 1000u / 10u);
        if (t.has & MT_TH_UP) add("up %luh ", (unsigned long)(t.uptime / 3600));
      }
      if (t.envMs) {
        if (t.has & MT_TH_T) add("%d.%dC ", t.temp10 / 10, abs(t.temp10 % 10));
        if (t.has & MT_TH_H) add("%u%% ", t.hum10 / 10u);
      }
      a[38] = 0;
      put(6, 110, DIM, a[0] ? a : "no telemetry heard from it");
    }
    footer(n ? "type a name  Enter=write  ;.=move  ESC" : "ESC=back");
  }

  // ---- the quick status
  void drawInfo() {
#ifdef EVIL_MANAGED
    header("NIGHTSIGNAL MANAGED " NS_VERSION, "info", DIM);
#else
    header("NIGHTSIGNAL " NS_VERSION, "info", DIM);
#endif
    int y = 16;
    const auto row = [&](const char* l, Color c, const char* fmt, auto... v) {
      put(6, y, DIM, l);
      char b[40];
      snprintf(b, sizeof(b), fmt, v...);
      b[27] = 0;
      put(72, y, c, b);
      y += 10;
    };
    const uint32_t fr = ESP.getFreeHeap();
    const MtRadioPlan& p = meshnode::plan();
    row("Node", WHT, "!%08lx (%s)", (unsigned long)M->myNum, M->me.shortName);
    row("Name", WHT, "%s", M->me.longName);
    row("Memory", fr < 20 * 1024 ? RD : fr < 40 * 1024 ? YE : GR, "%u KB free, %u lowest", (unsigned)(fr / 1024), (unsigned)(ESP.getMinFreeHeap() / 1024));
    row("", DIM, "%u KB block, stack %u", (unsigned)(ESP.getMaxAllocHeap() / 1024), (unsigned)uxTaskGetStackHighWaterMark(nullptr));
    row("Radio", meshradio::up() ? GR : RD, "%s", meshradio::up() ? "on" : meshradio::why());
    row("", DIM, "%s %s %.3f", mtRegion(p.region)->name, meshnode::presetName(), (double)p.freqMhz);
    row("Packets", WHT, "%lu heard, %lu sent", (unsigned long)M->heardFrames, (unsigned long)M->sentFrames);
    if (meshradio::dutyLimited()) row("Duty cycle", M->quiet ? OR : DIM, "%lu s of %.0f s", (unsigned long)(meshradio::dutyUsedMs() / 1000), (double)(mtRegion(p.region)->dutyCycle * 36.0f));
    else row("Channels", DIM, "%d on", mtChCount(&M->chans));
    int nk = 0;
    for (int i = 0; i < M->nNodes; i++) nk += M->nodes[i].hasKey;
    if (M->pkiOn) row("Private", GR, "on, %d keys", nk); else row("Private", DIM, "%s", meshnode::privateNote());
    row("Position", meshnode::sharing() ? YE : GR, "%s", !meshnode::sharing() ? "not shared" : M->hasFix ? "shared (about 3 km)" : "shared, no fix yet");
    row("Clock", DIM, "%s", meshnode::clockKnown() ? "set" : "not known yet");
    footer("v=sound  ESC=back");
  }

  // ---- how loud the beep is, and which messages make none (NightSignal's Sound page)
  void drawSound() {
    header("SOUND", "", DIM);
    static const char* const NAMES[] = {"Volume", "Mute all", "Mute public", "Mute private"};
    static const char* const WHAT[] = {"", "every message", "channels", "texts to you alone"};
    const int vol = meshsound::volume();
    const bool all = meshsound::muted(meshsound::ALL);
    for (int i = 0; i < 4; i++) {
      const int y = 20 + i * 14;
      const Color bg = i == soundSel ? HL : BG;
      if (bg == HL) g.fillRect(2, y - 3, g.width() - 4, 13, HL);
      put(6, y, i == soundSel ? WHT : DIM, NAMES[i], bg);
      if (i == 0) {
        for (int b = 0; b < meshsound::STEPS; b++) {
          const int h = 3 + 2 * b;
          if (b < vol) g.fillRect(90 + b * 7, y + 8 - h, 5, h, all ? DIM : GR); else g.drawRect(90 + b * 7, y + 8 - h, 5, h, DIM);
        }
        if (vol) putf(126, y, WHT, bg, "%d of %d", vol, meshsound::STEPS); else put(126, y, OR, "OFF", bg);
      } else {
        const bool on = meshsound::muted((meshsound::Mute)(i - 1));
        put(90, y, on ? OR : DIM, on ? "ON" : "off", bg);
        put(120, y, DIM, WHAT[i], bg);
      }
    }
    put(6, 80, GR, "Urgent: always, at full volume.");
    if (meshsound::evilOff()) { put(6, 92, OR, "Evil's own sound is off, so only urgent"); put(6, 102, OR, "ones beep. Evil's Settings: Sound."); }
    else put(6, 92, DIM, meshsound::silenced() ? "Muted messages still show and count." : "4 of 4 is Evil's own volume.");
    if (!storage().sdOk()) put(6, 114, OR, "No SD card: lost at the next restart.");
    footer(soundSel ? ";.=move ,/=vol Enter=switch ESC=back" : ";.=move ,/=volume Enter=hear ESC=back");
  }

  // ---- the path test (h in a private conversation): Meshtastic's own traceroute, asked once
  void pathAsk() {
    if (!meshradio::up()) { say("the radio is not on"); return; }
    const int r = mtmPathAsk(M, cur.who, millis());
    char t[40];
    if (r > 0) { snprintf(t, sizeof(t), "asked just now: again in %d s", r); say(t); }
    else if (r == -1) say("wait: texts are still going out");
  }
  void openPath() {                                 // asked at once, unless there is a result to look at
    page = PATH;
    const MtPath& p = M->path;
    if (p.to != cur.who || p.state == MTPA_NONE || (p.state != MTPA_ASKED && millis() - p.doneMs >= 600000)) pathAsk();
  }
  void drawPath() {
    const MtPath& p = M->path;
    const uint8_t st = p.to == cur.who ? p.state : (uint8_t)MTPA_NONE;
    const bool wait = st == MTPA_ASKED, answered = st == MTPA_ANSWERED || st == MTPA_REFUSED;
    char nm[40], title[48], b[230];
    mtmNodeName(M, cur.who, nm, sizeof(nm));
    snprintf(title, sizeof(title), "PATH TO %s", nm);
    const char* right = wait ? "asking" : answered ? "answered" : st == MTPA_NO_ANSWER ? "no answer" : "";
    Color col = answered ? GR : wait ? DIM : OR;
    if (!meshradio::up()) { right = meshradio::why(); col = RD; }
    title[37 - (int)strlen(right)] = 0;
    header(title, right, col);
    int y = 16;
    const auto para = [&](Color c, const char* s) {  // a line, or several: broken between words
      while (*s && y < 122) {
        const int k = lineOf(s, 38);
        putf(6, y, c, BG, "%.*s", k, s);
        s += k;
        while (*s == ' ') s++;
        y += 9;
      }
      y += 3;
    };
    bool lately;
    const char* h = meshnode::heardWords(cur.who, &lately);
    para(lately ? GR : DIM, h);
    const auto way = [&](const char* what) { const int n = snprintf(b, sizeof(b), "%s: ", what);
      if (p.copies && !p.r.nTowards && !answered) snprintf(b + n, sizeof(b) - (size_t)n, "you > ..%02x", p.lastRelay);
      else meshnode::pathWay(b + n, (int)sizeof(b) - n, M->myNum, p.r.towards, p.r.nTowards, p.r.snrTowards, p.r.nSnrTowards, answered ? p.to : 0, false);
      para(CY, b); };
    if (st == MTPA_ANSWERED) {
      snprintf(b, sizeof(b), "It is on the air: answered after %lu s.", (unsigned long)((p.doneMs - p.ms + 500) / 1000));
      para(WHT, b);
      way("There");
      const int n = snprintf(b, sizeof(b), "Back: ");
      meshnode::pathWay(b + n, (int)sizeof(b) - n, p.to, p.r.back, p.r.nBack, p.r.snrBack, p.r.nSnrBack, M->myNum, false);
      para(CY, b);
      if (y < 104) para(DIM, "Numbers: how well each heard it (dB).");
    } else if (st == MTPA_REFUSED) para(WHT, "It is on the air: it answered, but told no route.");
    else if (st == MTPA_NONE) para(DIM, "Enter = ask the mesh for the way to it.");
    else if (!p.sent) para(wait ? WHT : OR, wait ? "Waiting for a free channel to ask." : "Not sent: the channel was busy, or the hour's sending limit is reached.");
    else {
      if (wait) { snprintf(b, sizeof(b), "Asked %lu s ago (waits %lu s).", (unsigned long)((millis() - p.ms) / 1000), (unsigned long)(MT_PATH_WAIT_MS / 1000)); para(WHT, b); }
      if (p.copies) {
        way(wait ? "Got so far" : "Last seen at");
        if (!wait) para(DIM, "Relays further on are not heard here, so it may have got further. One question can get lost: ask again before you take it for switched off.");
      } else {
        para(wait ? DIM : OR, wait ? "No relay heard passing it on yet." : "No relay was heard passing it on: it may not have left your surroundings.");
        if (!wait) para(DIM, "One question can get lost: ask again, or from a higher place.");
      }
    }
    footer(wait ? "ESC=back (it goes on)" : "Enter=ask again  ESC=back");
  }

  void draw() {
    drawnMs = millis();
    redraw = false;
    if (page == LIST) drawList();
    else if (page == CONV) drawConv();
    else if (page == NODES) drawNodes();
    else if (page == INFO) drawInfo();
    else if (page == PATH) drawPath();
    else if (page == SOUND) drawSound();
    else drawOlder();
  }

  // ---- keys
  void openInfo() { back = page; page = INFO; meshnode::printStatus("info"); }
  void openSound() { soundBack = page; page = SOUND; soundSel = 0; }
  void openNodes() { back = page; page = NODES; nodeSel = 0; find[0] = 0; }
  void typing(bool on) { composing = on; board().input->setTextMode(on); }   // (the arrow keys are letters while writing)
  void compose() {                                  // what was typed and not sent is still there, but only for whom it was meant
    if (draftTo.v != cur.v || draftTo.who != cur.who) {
      if (draft[0]) say("the other unsent text was dropped");
      draft[0] = 0;
    }
    if (!draft[0]) draftReply = 0;
    draftTo = cur;
    typing(true);
  }
  bool send(const char* text, uint32_t reply, bool emoji) {
    const char* why = "";
    const bool priv = cur.v == PRIV;
    if (!meshnode::sendText(text, priv ? cur.who : MT_BROADCAST, priv ? 0 : (uint8_t)cur.v, reply, emoji, &why)) { say(why); return false; }
    scroll = 0;
    return true;
  }
  const MtChat* newestFromOther() {
    for (int i = M->nChat - 1; i >= 0; i--) {
      const MtChat* c = &M->chat[i];
      if (c->from != M->myNum && !c->reaction && c->id && inConv(c, cur)) return c;
    }
    return nullptr;
  }

  void keysList(Nav nav, char k) {
    Conv c[CONVS];
    const int n = convs(c), at = rowOf(c, n, sel);
    if (nav == Nav::SELECT) openConv(c[at]);
    else if (nav == Nav::UP) sel = c[(at + n - 1) % n];
    else if (nav == Nav::DOWN) sel = c[(at + 1) % n];
    else if (k == 'n') openNodes();
    else if (k == 'i') openInfo();
    else if (k == 'v') openSound();
  }
  void keysWriting(Nav nav, char k) {
    size_t n = strlen(draft);
    if (nav == Nav::BACK) typing(false);
    else if (nav == Nav::SELECT) { if (!n || send(draft, draftReply, false)) { draft[0] = 0; draftReply = 0; typing(false); } }
    else if (k == '\b') { if (n) draft[n - 1] = 0; }
    else if (k >= 32 && k < 127 && n < (size_t)MT_TEXT_MAX) { draft[n] = k; draft[n + 1] = 0; }
  }
  void keysConv(Nav nav, char k) {
    if (nav == Nav::BACK) page = LIST;
    else if (nav == Nav::SELECT) compose();
    else if (nav == Nav::UP) { if (scroll >= topScroll) openOlder(); else scroll++; }
    else if (nav == Nav::DOWN) scroll--;
    else if (k == 'n') openNodes();
    else if (k == 'i') openInfo();
    else if (k == 'v') openSound();
    else if ((k == 'h' || k == 'H') && cur.v == PRIV) openPath();
    else if (k == 'p') {                            // the next conversation of the list
      Conv c[CONVS];
      const int n = convs(c);
      openConv(c[(rowOf(c, n, cur) + 1) % n]);
    } else if (k == 'r' || k == '+') {              // a reply to, or a thumbs up for, the newest message here
      const MtChat* c = newestFromOther();
      if (!c) say("no message from another node here");
      else if (k == '+') send("\xF0\x9F\x91\x8D", c->id, true);
      else { const uint32_t id = c->id, from = c->from; compose(); draftReply = id; draftReplyTo = from; }
    }
  }
  void keysNodes(Nav nav, char k) {
    const size_t n = strlen(find);
    int idx[MT_NODES];
    if (nav == Nav::BACK) { if (n) find[n - 1] = 0; else page = back; }   // (Del and ESC are one key here: it rubs out first)
    else if (nav == Nav::UP) nodeSel--;
    else if (nav == Nav::DOWN) nodeSel++;
    else if (nav == Nav::SELECT) {
      if (nodeSel < nodesFound(idx)) { openConv({PRIV, M->nodes[idx[nodeSel]].num}); compose(); }
    } else if (k >= 32 && k < 127 && n + 1 < sizeof(find)) { find[n] = k; find[n + 1] = 0; nodeSel = 0; }
  }
  void keysPath(Nav nav) {
    if (nav == Nav::BACK) page = CONV;
    else if (nav == Nav::SELECT && !(M->path.state == MTPA_ASKED && M->path.to == cur.who)) pathAsk();
  }
  void keysSound(Nav nav) {
    const int vol = meshsound::volume();
    if (nav == Nav::BACK) page = soundBack;
    else if (nav == Nav::UP) soundSel = (soundSel + 3) % 4;
    else if (nav == Nav::DOWN) soundSel = (soundSel + 1) % 4;
    else if ((nav == Nav::LEFT && vol > 0) || (nav == Nav::RIGHT && vol < meshsound::STEPS)) {
      soundSel = 0;
      meshsound::setVolume(vol + (nav == Nav::LEFT ? -1 : 1));
      meshsound::beep(meshsound::noticeLevel(), false);   // how loud that is
    } else if (nav == Nav::SELECT && soundSel == 0) meshsound::beep(meshsound::noticeLevel(), false);
    else if (nav == Nav::SELECT) { const meshsound::Mute m = (meshsound::Mute)(soundSel - 1); meshsound::setMuted(m, !meshsound::muted(m)); }
  }
  void keysOlder(Nav nav) {
    if (nav == Nav::BACK) closeOlder();
    else if (nav == Nav::UP && !old->first) {
      if (pagesStep(olderUp)) old->first = old->o.start == 0;
      else if (old->o.failed) { closeOlder(); say("the card could not be read"); }
      else old->first = true;                       // only lines of other conversations are left
    } else if (nav == Nav::DOWN) {
      if (pagesStep(olderDown)) old->first = false; else closeOlder();   // the newest page: back to the conversation
    }
  }

  void news() {
    meshnode::News w;
    if (meshnode::takeNews(&w)) {
      meshsound::beep(w.level, w.bell);
      newsAt = w.priv ? Conv{PRIV, w.from} : Conv{w.ch, 0};
      if (page != CONV || scroll || cur.v != newsAt.v || cur.who != newsAt.who) {
        char nm[40], t[56];
        mtmNodeName(M, w.from, nm, sizeof(nm));
        snprintf(t, sizeof(t), "new from %.18s (Tab=read)", nm);
        say(t);
        newsSet = true;
      }
      redraw = true;
    }
    if (const char* n = meshnode::takeNote()) say(n);
  }
};

// The screens alone: the node runs already, or openScreen() looks at the memory itself.
uint16_t MeshtasticModule::heapBudgetK() const { return 8; }

bool MeshtasticModule::enter(Context& ctx) {
  Serial.printf("[NightSignal] version " NS_VERSION " opening: heap %u free, %u largest block\n", (unsigned)ESP.getFreeHeap(), (unsigned)ESP.getMaxAllocHeap());
  const char* why = "not enough memory";
  if (meshservice::openScreen(&why)) {
    s_ = new (std::nothrow) Screens(ctx.display);
    if (s_) return true;                            // (the node may still be on its way up: loop() shows it)
    why = "not enough memory";
    meshservice::closeScreen();
  }
  Serial.printf("[NightSignal] not opened: %s\n", why);
  ctx.display.clear(BG);
  ctx.display.setText(TITLE, BG, 1.0f);
  ctx.display.text(6, 2, "NIGHTSIGNAL");
  ctx.display.setText(RD, BG, 1.0f);
  ctx.display.text(6, 30, why);
  ctx.display.flush();
  delay(2500);
  return false;
}

Tick MeshtasticModule::loop(Context& ctx) {
  Screens& s = *s_;                                 // (the node has had its turn: the kernel pumps the service)
  if (!meshservice::running()) {                    // on its way up, a step a loop; or it gave up
    if (ctx.nav == Nav::BACK) return Tick::DONE;
    if (s.M) { s.closeOlder(); s.typing(false); s.composing = false; s.M = nullptr; s.redraw = true; }
    if (s.redraw || millis() - s.drawnMs >= 250) s.drawStart();
    return Tick::CONTINUE;
  }
  if (!s.M) { s.M = meshnode::mesh(); s.redraw = true; }
  s.news();
  const Nav nav = ctx.nav;
  const char k = ctx.key;
  if (nav != Nav::NONE || k) {
    s.redraw = true;
    if (k == '\t' && s.newsSet) {
      s.newsSet = false;
      s.typing(false);
      s.openConv(s.newsAt);
    }
    else if (s.composing) s.keysWriting(nav, k);
    else if (s.page == Screens::LIST) { if (nav == Nav::BACK) return Tick::DONE; s.keysList(nav, k); }
    else if (s.page == Screens::CONV) s.keysConv(nav, k);
    else if (s.page == Screens::NODES) s.keysNodes(nav, k);
    else if (s.page == Screens::OLDER) s.keysOlder(nav);
    else if (s.page == Screens::PATH) s.keysPath(nav);
    else if (s.page == Screens::SOUND) s.keysSound(nav);
    else if (k == 'v') s.openSound();
    else if (nav == Nav::BACK || k == 'i') s.page = s.back;
  }
  if (s.redraw || millis() - s.drawnMs >= 1000) s.draw();
  return Tick::CONTINUE;
}

void MeshtasticModule::exit(Context&) {
  board().input->setTextMode(false);
  delete s_;
  s_ = nullptr;
  meshservice::closeScreen();
  Serial.printf("[NightSignal] closed: heap %u free\n", (unsigned)ESP.getFreeHeap());
}

}  // namespace evil
#endif  // EVIL_LITE
