// A small Protocol Buffers writer and reader (1.34), for the Meshtastic phone link and air packets. Written for
// NightGlass from the wire format: varints, 32-bit fixed fields and length-delimited fields; no schema, no allocation.
//
// The writer leaves out fields at their default (0, false, empty) as protobuf 3 encoders do, unless told to keep them
// (fields marked optional in a schema). A writer that runs out of room sets ok = false and writes nothing more.
#pragma once
#include <stddef.h>
#include <stdint.h>

enum { PB_VARINT = 0, PB_I64 = 1, PB_LEN = 2, PB_I32 = 5 };

struct PbW {
    uint8_t* buf;
    int cap;
    int n;
    bool ok;
};
void pbInit(PbW* w, uint8_t* buf, int cap);
void pbVarint(PbW* w, uint64_t v);                                   // raw varint (no tag)
void pbTag(PbW* w, int field, int wireType);
void pbU32(PbW* w, int field, uint32_t v, bool keepZero = false);    // uint32 / enum / bool as varint
void pbI32(PbW* w, int field, int32_t v, bool keepZero = false);     // int32 (negative: 10 bytes, as protobuf does)
void pbS32(PbW* w, int field, int32_t v, bool keepZero = false);     // sint32 (zigzag)
void pbBool(PbW* w, int field, bool v);
void pbFixed32(PbW* w, int field, uint32_t v, bool keepZero = false);
void pbSFixed32(PbW* w, int field, int32_t v, bool keepZero = false);
void pbFloat(PbW* w, int field, float v);
void pbBytes(PbW* w, int field, const void* data, int len, bool keepEmpty = false);
void pbStr(PbW* w, int field, const char* s);
// A nested message: start it, write its fields, end it. The length is patched in at the end (the message is moved to
// make room for a length of more than one byte). Nesting depth up to 4.
int pbBegin(PbW* w, int field);
void pbEnd(PbW* w, int mark);

struct PbField {
    int field;
    int wireType;
    uint64_t v;              // varint, I32, I64
    const uint8_t* data;     // LEN
    int len;
};
struct PbR {
    const uint8_t* p;
    int n;
    int at;
    bool bad;                // set when the input is not well formed
};
void pbReader(PbR* r, const uint8_t* p, int n);
// The next field; false at the end or on bad input (then r->bad says which).
bool pbNext(PbR* r, PbField* f);
inline int32_t pbZigzag32(uint64_t v) { return (int32_t)((uint32_t)(v >> 1) ^ (uint32_t)-(int32_t)(v & 1)); }
