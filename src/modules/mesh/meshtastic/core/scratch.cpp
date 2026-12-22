#include "scratch.h"

#include <stdlib.h>

static const size_t WORK = 6656;          // room for every MT_WORK there is (checked by the tests: they abort if not)
static uint8_t* work = nullptr;
static size_t used = 8;                   // (0 stands for "no place yet"); the places stay the same when the block is taken again

bool mtWorkBegin() {
    if (!work) work = (uint8_t*)calloc(1, WORK);
    return work != nullptr;
}
void mtWorkEnd() {
    free(work);
    work = nullptr;
}
size_t mtWorkUsed() { return used; }
void* mtWorkAt(uint16_t* at, size_t n) {
    if (!work && !mtWorkBegin()) abort();            // (the module makes sure of it first; the tests rely on this)
    if (!*at) {
        n = (n + 7) & ~(size_t)7;
        if (used + n > WORK) abort();
        *at = (uint16_t)used;
        used += n;
    }
    return work + *at;
}
