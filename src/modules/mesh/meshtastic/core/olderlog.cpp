#include "olderlog.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const uint32_t FIND_BACK = 65536;           // how far back the oldest message in memory is looked for
static const uint32_t AHEAD = 8192;                // how far after a page the outcomes of its messages are looked for

bool olderIsMsg(const char* line) { return (line[0] == 'M' && line[1] == '\t') || (line[0] == 'C' && line[1] == ','); }
static bool isTail(const char* line) {
    return ((line[0] == 'S' || line[0] == 'X') && line[1] == '\t') || (line[0] == 'Y' && line[1] == ',');
}
// field k of a line, as a number; false when it is not there
static bool num(const char* line, char sep, int k, int base, uint32_t* out) {
    for (; k > 0; k--) {
        line = strchr(line, sep);
        if (!line) return false;
        line++;
    }
    char* end = nullptr;
    *out = (uint32_t)strtoul(line, &end, base);
    return end != line && (*end == sep || *end == 0);
}
bool olderBelongs(const char* tail, const char* msg) {
    uint32_t a = 0, b = 0, c = 0, d = 0;
    if (msg[0] == 'M') {                           // M time dir from id ...
        if (!num(msg, '\t', 4, 10, &b)) return false;
        if (tail[0] == 'S') return num(tail, '\t', 1, 10, &a) && a == b && (strstr(msg, "\tO\t") == strchr(msg + 2, '\t'));
        if (tail[0] == 'X') return num(tail, '\t', 1, 10, &a) && a == b && num(tail, '\t', 2, 16, &c) && num(msg, '\t', 3, 16, &d) && c == d;
        return false;
    }
    if (msg[0] == 'C' && tail[0] == 'Y')           // C,from,to,id,...  Y,from,id,channel
        return num(msg, ',', 1, 16, &a) && num(tail, ',', 1, 16, &b) && a == b && num(msg, ',', 3, 16, &c) && num(tail, ',', 2, 16, &d) && c == d;
    return false;
}

bool olderSame(const char* a, const char* b) {
    uint32_t x = 0, y = 0;
    if (a[0] != b[0] || !olderIsMsg(a) || !olderIsMsg(b)) return false;
    if (a[0] == 'C') {
        for (int k = 1; k <= 3; k++) if (!num(a, ',', k, 16, &x) || !num(b, ',', k, 16, &y) || x != y) return false;
        return true;
    }
    const char *p = strchr(a + 2, '\t'), *q = strchr(b + 2, '\t');        // (the direction, after the time)
    if (!p || !q || p[1] != q[1]) return false;
    if (!num(a, '\t', 3, 16, &x) || !num(b, '\t', 3, 16, &y) || x != y) return false;
    return num(a, '\t', 4, 10, &x) && num(b, '\t', 4, 10, &y) && x == y;
}

int olderWrap(const char* text, uint16_t col, OlderRow* out, int cap) {
    const int total = (int)strlen(text);
    int at = 0, n = 0;
    while (at < total && n < cap) {
        const int room = n ? OLDER_COLS - 2 : OLDER_COLS;
        int take = total - at <= room ? total - at : room;
        if (at + take < total) {
            int cut = take;
            while (cut > room / 2 && text[at + cut] != ' ') cut--;
            if (text[at + cut] == ' ') take = cut;
        }
        snprintf(out[n].t, sizeof(out[n].t), "%s%.*s", n ? "  " : "", take, text + at);
        out[n].col = col;
        out[n].mark = 0;
        n++;
        at += take;
        while (text[at] == ' ') at++;
    }
    return n;
}

// ---- backwards through the file ----
static int byteAt(Older* o, const OlderFile* f, uint32_t i) {
    if (i < o->bufAt || i >= o->bufAt + (uint32_t)o->bufN) {
        const uint32_t from = i + 1 > sizeof(o->buf) ? i + 1 - (uint32_t)sizeof(o->buf) : 0;
        const int want = (int)(i + 1 - from);
        o->bufN = 0;
        if (f->read(f->ctx, from, o->buf, want) != want) { o->failed = true; return -1; }
        o->bufAt = from;
        o->bufN = want;
    }
    return o->buf[i - o->bufAt];
}
static void seekTo(Older* o, uint32_t pos) { o->pos = pos; o->bufN = 0; o->bufAt = 0; }
// The line before o->pos, without its end ("" when it is too long); o->pos is then its start. false: none, or failed.
static bool prevLine(Older* o, const OlderFile* f) {
    if (o->pos == 0) return false;
    uint32_t e = o->pos;
    int c = byteAt(o, f, e - 1);
    if (c < 0) return false;
    if (c == '\n') e--;
    uint32_t s = e;
    while (s > 0) {
        c = byteAt(o, f, s - 1);
        if (c < 0) return false;
        if (c == '\n') break;
        s--;
    }
    o->pos = s;
    int n = (int)(e - s);
    if (e - s >= (uint32_t)OLDER_LINE) n = 0;
    if (n && s >= o->bufAt && e <= o->bufAt + (uint32_t)o->bufN) memcpy(o->line, o->buf + (s - o->bufAt), (size_t)n);
    else if (n && f->read(f->ctx, s, (uint8_t*)o->line, n) != n) { o->failed = true; return false; }
    if (n && o->line[n - 1] == '\r') n--;
    o->line[n] = 0;
    return true;
}

static void keepTail(Older* o) {
    if (strlen(o->line) >= (size_t)OLDER_TAIL_LEN) return;
    if (o->nTail == OLDER_TAILS) {                 // the one met first is the least likely to be needed still
        memmove(o->tail[0], o->tail[1], sizeof(o->tail[0]) * (OLDER_TAILS - 1));
        o->nTail--;
    }
    strcpy(o->tail[o->nTail++], o->line);
}
// The tails of the message in o->line, oldest first, taken out of the list (a number used again belongs to another).
static int takeTails(Older* o, char out[][OLDER_TAIL_LEN], int cap) {
    int n = 0;
    for (int i = o->nTail - 1; i >= 0; i--) {
        if (!olderBelongs(o->tail[i], o->line)) continue;
        if (n < cap) strcpy(out[n++], o->tail[i]);
        memmove(o->tail[i], o->tail[i + 1], sizeof(o->tail[0]) * (size_t)(o->nTail - 1 - i));
        o->nTail--;
    }
    return n;
}

// The page that ends at `end`. false: no message before it (the page is left as it was), or failed.
static bool build(Older* o, const OlderFile* f, uint32_t end) {
    char mine[4][OLDER_TAIL_LEN];
    const char* t[4] = {mine[0], mine[1], mine[2], mine[3]};
    o->nTail = 0;
    // what was added after this page to messages in it
    uint32_t from = f->size - end > AHEAD ? end + AHEAD : f->size;
    seekTo(o, from);
    if (from < f->size && !prevLine(o, f)) return false;       // (in the middle of a line: up to where it starts)
    while (o->pos > end) {
        if (!prevLine(o, f)) return false;
        if (olderIsMsg(o->line)) takeTails(o, mine, 0);
        else if (isTail(o->line)) keepTail(o);
    }
    o->pos = end;
    int used = 0;
    uint32_t start = end;
    double jd = 0;
    while (prevLine(o, f)) {
        if (isTail(o->line)) { keepTail(o); continue; }
        if (!olderIsMsg(o->line)) continue;
        const int k = takeTails(o, mine, 4);
        double when = 0;
        const int r = f->rows(f->ctx, o->line, t, k, o->msg, OLDER_ROWS, &when);
        if (r <= 0) continue;
        if (used + r > OLDER_ROWS) break;
        if (used) memmove(&o->row[r], &o->row[0], sizeof(OlderRow) * (size_t)used);
        memcpy(&o->row[0], &o->msg[0], sizeof(OlderRow) * (size_t)r);
        used += r;
        start = o->pos;
        jd = when;
    }
    if (o->failed || !used) return false;
    o->n = used;
    o->start = start;
    o->end = end;
    o->jd = jd;
    return true;
}

bool olderOpen(Older* o, const OlderFile* f, bool (*oldest)(void* ctx, const char* line)) {
    memset(o, 0, sizeof(*o));
    seekTo(o, f->size);
    uint32_t end = f->size;
    while (oldest && f->size - o->pos < FIND_BACK && prevLine(o, f))
        if (olderIsMsg(o->line) && oldest(f->ctx, o->line)) { end = o->pos; break; }
    if (o->failed) return false;
    return build(o, f, end);
}
bool olderUp(Older* o, const OlderFile* f) {
    const uint32_t end = o->end;
    if (!build(o, f, o->start)) return false;
    if (o->nBack == OLDER_BACK) { memmove(&o->back[0], &o->back[1], sizeof(o->back[0]) * (OLDER_BACK - 1)); o->nBack--; }
    o->back[o->nBack++] = end;
    return true;
}
bool olderDown(Older* o, const OlderFile* f) {
    if (o->nBack == 0) return false;
    return build(o, f, o->back[--o->nBack]);
}

uint32_t olderTailStart(Older* o, const OlderFile* f, int msgs) {
    memset(o, 0, sizeof(*o));
    seekTo(o, f->size);
    uint32_t at = f->size;
    while (msgs > 0 && prevLine(o, f)) if (olderIsMsg(o->line)) { at = o->pos; msgs--; }
    return at;
}
