// (1.41) The Meshtastic node list and conversation kept on the card across a restart (/meshtastic/nodes.txt and
// /meshtastic/chat.txt), one line each, so the screen and the phone app have them again after switching on. Pure logic:
// a line made from a record, and a record read back from a line (a damaged or foreign line is refused, never half
// taken). Names and texts are written in hex, so no character in them can break a line. Keys are not in here (they
// stay in keys.txt). Both files are private (nodes' positions, private messages): mask them when reading.
//
// Node:  N,<num hex>,<heard unix>,<flags>,<hw>,<role>,<hops>,<ch>,<snr x4>,<rssi>,<lat e7>,<lon e7>,<alt>,<pos unix>,
//        <short name hex>,<long name hex>          flags: 1 name known, 2 position known
// Chat:  C,<from hex>,<to hex>,<id hex>,<unix>,<state>,<ch>,<flags>,<reply id hex>,<text hex>,<reaction's bytes hex>
//        flags: 1 private, 2 from the phone app, 4 the app has it, 8 a reaction
#pragma once
#include <stdint.h>

#include "mtmesh.h"

static const int MTS_LINE_MAX = 512;                 // the longest line either makes (a 200-character text: about 500)

int mtsNodeLine(const MtNodeRec* r, char* out, int cap);       // characters written (no newline), 0 if it does not fit
bool mtsNodeParse(const char* line, MtNodeRec* r);
int mtsChatLine(const MtChat* c, char* out, int cap);
bool mtsChatParse(const char* line, MtChat* c);
// (1.42) A node or text on channel 2 to 7: its N / C line says channel 0 (what 1.41 can read), and this line, written
// after it, gives the channel: "X,<num hex>,<ch>" or "Y,<from hex>,<id hex>,<ch>". 0 when the channel is 0 or 1.
// (1.46) "G,node,short name,long name" and "U,from,id,text": the bytes as they came, for the app (0: the same as shown)
int mtsNodeRawLine(const MtNodeRec* r, char* out, int cap);
int mtsChatRawLine(const MtMesh* m, const MtChat* c, char* out, int cap);
bool mtsNodeRawParse(const char* line, uint32_t* num, char shortName[5], char longName[40]);
bool mtsChatRawParse(const char* line, uint32_t* from, uint32_t* id, uint8_t* raw, int cap, int* len);
// (1.46) /meshtastic/app.txt: one setting a line; a line not known or out of range is skipped
void mtsAppDefaults(MtAppSet* a);
int mtsAppFormat(const MtAppSet* a, char* out, int cap);
bool mtsAppLine(const char* line, MtAppSet* a);
int mtsNodeFlagLine(const MtNodeRec* r, char* out, int cap);   // (1.46) "F,node,flags": its marks from the phone app (0: none)
bool mtsNodeFlagParse(const char* line, uint32_t* num, uint8_t* flags);
int mtsNodeChLine(const MtNodeRec* r, char* out, int cap);
int mtsChatChLine(const MtChat* c, char* out, int cap);
// kind 'X' (a = node) or 'Y' (a = from, b = id).
bool mtsChParse(const char* line, char* kind, uint32_t* a, uint32_t* b, uint8_t* ch);
// (1.43) A waypoint, in /meshtastic/waypoints.txt (private: positions; mask it when reading):
// W,<id hex>,<from hex>,<lat e7>,<lon e7>,<expire unix>,<locked to hex>,<icon hex>,<heard unix>,<ch>,<name hex>,<description hex>
int mtsWaypointLine(const MtWpRec* r, char* out, int cap);
bool mtsWaypointParse(const char* line, MtWpRec* r);
