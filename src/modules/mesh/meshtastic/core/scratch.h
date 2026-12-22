// (this port) The working buffers NightSignal's core keeps as `static` variables, so that they are off the stack. There
// they stay in memory for good; here they live in one block that the module takes when it opens and gives back when it
// closes. MT_WORK(Type, name) stands where `static Type name;` stood: it starts as zeros and keeps its contents, the same.
#pragma once
#include <stddef.h>
#include <stdint.h>

bool mtWorkBegin();                       // false: no memory (nothing else of the core may be called then)
void mtWorkEnd();
void* mtWorkAt(uint16_t* at, size_t n);   // used by MT_WORK
size_t mtWorkUsed();

#define MT_WORK(Type, name)      \
    static uint16_t name##At;    \
    using name##Work = Type;     \
    name##Work& name = *reinterpret_cast<name##Work*>(mtWorkAt(&name##At, sizeof(name##Work)))
