// (NightSignal 1.1) Older messages read back from the card, a page at a time, newest page first. Pure logic: the file is
// read through a function, so it is tested without a card. src/older.cpp shows the pages.
//
// The files are the logs the conversations have always been written to: a message a line ("M" for LoRa and Mesh, "C" for
// Meshtastic), and after it, sooner or later, lines that add to it: S its outcome, X when and where (Mesh), Y its channel
// (Meshtastic). Reading backwards those come first: they are kept until their message is reached.
#pragma once
#include <stdint.h>

static const int OLDER_ROWS = 11;                  // screen lines of a page
static const int OLDER_COLS = 38;
static const int OLDER_LINE = 520;                 // the longest line of a log (Meshtastic's: 512)
static const int OLDER_TAILS = 12;
static const int OLDER_TAIL_LEN = 100;             // (an S line with eight members' numbers: 90)
static const int OLDER_BACK = 100;                 // pages remembered for going forward again

struct OlderRow { char t[OLDER_COLS + 2]; uint16_t col; uint8_t mark; };       // mark: 1 a tick, 2 "..."

struct OlderFile {
    uint32_t size;
    int (*read)(void* ctx, uint32_t off, uint8_t* buf, int n);                 // bytes read; fewer than n: failed
    // The screen lines of a message, from its line and the ones that add to it (oldest first). 0: not to be shown.
    int (*rows)(void* ctx, const char* msg, const char* const* tails, int nTails, OlderRow* out, int cap, double* jd);
    void* ctx;
};

struct Older {
    // the page
    OlderRow row[OLDER_ROWS];
    int n;                                         // its lines
    uint32_t start, end;                           // the part of the file it shows
    double jd;                                     // when its first message was (0: not known)
    bool failed;                                   // the card could not be read
    // the way back to newer pages
    uint32_t back[OLDER_BACK];
    int nBack;
    // working space
    uint8_t buf[2048];
    uint32_t bufAt;
    int bufN;
    uint32_t pos;
    char line[OLDER_LINE];
    char tail[OLDER_TAILS][OLDER_TAIL_LEN];
    int nTail;
    OlderRow msg[OLDER_ROWS];
};

// Starts just before the message `oldest` says yes to (the oldest one still in memory), looked for in the last 64 KB;
// at the end of the file when it is not there. false: nothing older, or the card failed (o->failed).
bool olderOpen(Older* o, const OlderFile* f, bool (*oldest)(void* ctx, const char* line));
bool olderUp(Older* o, const OlderFile* f);        // the page before; false: there is none, the page stays
bool olderDown(Older* o, const OlderFile* f);      // the page after; false: that is the conversation in memory

bool olderIsMsg(const char* line);
bool olderBelongs(const char* tail, const char* msg);      // the line adds to that message
bool olderSame(const char* a, const char* b);               // the same message: its number, who and which way
// Wraps at spaces where it can, 38 to a line, continuation lines indented by two. Returns the lines used.
int olderWrap(const char* text, uint16_t col, OlderRow* out, int cap);

// Where the last `msgs` messages of a file begin (for reading its end back into memory).
uint32_t olderTailStart(Older* o, const OlderFile* f, int msgs);
