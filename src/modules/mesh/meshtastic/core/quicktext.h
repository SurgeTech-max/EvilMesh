// Quick messages (1.29): nine short texts on the keys 1 to 9, shared by Messages and Mesh, kept in /quick.txt.
// 1 is always "Need help": it sounds the alarm on the other devices in a party and asks for Enter first.
// 2 to 9 can be changed (on the device, or in the file). Pure logic: src/quickpage.cpp shows and sends them.
#pragma once
#include <stddef.h>

static const int QUICK_N = 9;
static const int QUICK_MAX = 40;                     // fits a party text and a Mesh note with room to spare

struct QuickSet { char text[QUICK_N][QUICK_MAX + 1]; };

void quickDefaults(QuickSet* q);
const char* quickText(const QuickSet* q, int slot);  // slot 1..9; NULL otherwise
bool quickUrgent(int slot);                           // 1
bool quickEditable(int slot);                         // 2..9
// 1 to 40 printable characters, not only spaces, and not starting with "PLACE" (that is how a shared place is sent).
bool quickTextOk(const char* t);
bool quickSet(QuickSet* q, int slot, const char* t);  // false (unchanged) for slot 1 or a text that is not ok
// /quick.txt: "# ..." comment lines, then "2:text" .. "9:text". Lines that do not fit are skipped (the default
// stays); returns how many were taken.
int quickParse(QuickSet* q, const char* file);
// (1.46) 2 to 9 as one text with | between them, as Meshtastic's canned messages; setting them: those given, from 2 on
// (the others stay). Returns how many were taken.
bool quickJoin(const QuickSet* q, char* out, size_t cap);
int quickSplit(QuickSet* q, const char* joined);
bool quickFormat(const QuickSet* q, char* out, size_t cap);
