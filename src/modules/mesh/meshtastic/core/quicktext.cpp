#include "quicktext.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

static const char* const DEFAULTS[QUICK_N] = {
    "Need help", "Where are you?", "Wait for me", "OK", "Coming back", "At the car", "Heading back now", "On my way", "The FEDS found us",
};

void quickDefaults(QuickSet* q) {
    memset(q, 0, sizeof(*q));
    for (int i = 0; i < QUICK_N; i++) snprintf(q->text[i], sizeof(q->text[i]), "%s", DEFAULTS[i]);
}

const char* quickText(const QuickSet* q, int slot) { return slot >= 1 && slot <= QUICK_N ? q->text[slot - 1] : nullptr; }
bool quickUrgent(int slot) { return slot == 1; }
bool quickEditable(int slot) { return slot >= 2 && slot <= QUICK_N; }

bool quickTextOk(const char* t) {
    if (!t) return false;
    const size_t n = strlen(t);
    if (n == 0 || n > (size_t)QUICK_MAX) return false;
    bool any = false;
    for (size_t i = 0; i < n; i++) {
        const unsigned char c = (unsigned char)t[i];
        if (c < 32 || c > 126) return false;
        if (c != ' ') any = true;
    }
    return any && strncasecmp(t, "PLACE", 5) != 0;
}

// spaces at either end are trimmed first (1.29.3): kept as it is read back, and " PLACE ..." is refused like "PLACE ..."
bool quickSet(QuickSet* q, int slot, const char* t) {
    if (!quickEditable(slot) || !t) return false;
    while (*t == ' ') t++;
    char buf[QUICK_MAX + 2];
    size_t n = strlen(t);
    while (n && t[n - 1] == ' ') n--;
    if (n == 0 || n > (size_t)QUICK_MAX) return false;
    memcpy(buf, t, n);
    buf[n] = 0;
    if (!quickTextOk(buf)) return false;
    memcpy(q->text[slot - 1], buf, n + 1);                  // (n <= QUICK_MAX: it fits with its terminator)
    return true;
}

int quickParse(QuickSet* q, const char* file) {
    int taken = 0;
    const char* p = file;
    while (p && *p) {
        const char* end = strchr(p, '\n');
        const size_t len = end ? (size_t)(end - p) : strlen(p);
        char line[96];
        if (len < sizeof(line)) {
            memcpy(line, p, len);
            line[len] = 0;
            size_t n = len;
            while (n && (line[n - 1] == '\r' || line[n - 1] == ' ')) line[--n] = 0;
            // "N:text", N a single digit
            if (n >= 3 && isdigit((unsigned char)line[0]) && line[1] == ':') {
                const char* t = line + 2;
                while (*t == ' ') t++;
                if (quickSet(q, line[0] - '0', t)) taken++;
            }
        }
        p = end ? end + 1 : nullptr;
    }
    return taken;
}

bool quickFormat(const QuickSet* q, char* out, size_t cap) {
    size_t used = 0;
    auto put = [&](const char* s) {
        const size_t n = strlen(s);
        if (used + n + 1 > cap) return false;
        memcpy(out + used, s, n + 1);
        used += n;
        return true;
    };
    if (cap) out[0] = 0;
    if (!put("# NightGlass quick messages, keys 2 to 9 (1 is always Need help). Up to 40 characters each.\n")) { if (cap) out[0] = 0; return false; }
    for (int slot = 2; slot <= QUICK_N; slot++) {
        char line[QUICK_MAX + 8];
        snprintf(line, sizeof(line), "%d:%s\n", slot, q->text[slot - 1]);
        if (!put(line)) { out[0] = 0; return false; }
    }
    return true;
}

bool quickJoin(const QuickSet* q, char* out, size_t cap) {   // (as many whole texts as fit)
    size_t n = 0;
    if (!cap) return false;
    out[0] = 0;
    for (int slot = 2; slot <= QUICK_N; slot++) {
        const char* t = quickText(q, slot);
        const size_t l = strlen(t) + (n ? 1 : 0);
        if (n + l + 1 > cap) return false;
        if (n) out[n++] = '|';
        strcpy(out + n, t);
        n += strlen(t);
    }
    return true;
}
int quickSplit(QuickSet* q, const char* joined) {
    int slot = 2, taken = 0;
    char one[QUICK_MAX + 2];
    size_t len = 0;
    for (const char* c = joined; slot <= QUICK_N; c++) {
        if (*c && *c != '|') { if (len < sizeof(one) - 1) one[len++] = *c; continue; }
        one[len] = 0;
        len = 0;
        taken += quickSet(q, slot++, one);
        if (!*c) break;
    }
    return taken;
}
