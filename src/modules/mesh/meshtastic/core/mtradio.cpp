#include "mtradio.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

// Meshtastic's region table (firmware v2.7.26.54e0d8d, RadioInterface.cpp), in its order:
// name, start, end, duty cycle, spacing, power limit, wide LoRa.
static const MtRegion REGIONS[] = {
    {MT_REGION_US, 902.0f, 928.0f, 100, 0, 30, false, "US"},
    {MT_REGION_EU_433, 433.0f, 434.0f, 10, 0, 10, false, "EU_433"},
    {MT_REGION_EU_868, 869.4f, 869.65f, 10, 0, 27, false, "EU_868"},
    {MT_REGION_CN, 470.0f, 510.0f, 100, 0, 19, false, "CN"},
    {MT_REGION_JP, 920.5f, 923.5f, 100, 0, 13, false, "JP"},
    {MT_REGION_ANZ, 915.0f, 928.0f, 100, 0, 30, false, "ANZ"},
    {MT_REGION_ANZ_433, 433.05f, 434.79f, 100, 0, 14, false, "ANZ_433"},
    {MT_REGION_RU, 868.7f, 869.2f, 100, 0, 20, false, "RU"},
    {MT_REGION_KR, 920.0f, 923.0f, 100, 0, 23, false, "KR"},
    {MT_REGION_TW, 920.0f, 925.0f, 100, 0, 27, false, "TW"},
    {MT_REGION_IN, 865.0f, 867.0f, 100, 0, 30, false, "IN"},
    {MT_REGION_NZ_865, 864.0f, 868.0f, 100, 0, 36, false, "NZ_865"},
    {MT_REGION_TH, 920.0f, 925.0f, 10, 0, 27, false, "TH"},
    {MT_REGION_UA_433, 433.0f, 434.7f, 10, 0, 10, false, "UA_433"},
    {MT_REGION_UA_868, 868.0f, 868.6f, 1, 0, 14, false, "UA_868"},
    {MT_REGION_MY_433, 433.0f, 435.0f, 100, 0, 20, false, "MY_433"},
    {MT_REGION_MY_919, 919.0f, 924.0f, 100, 0, 27, false, "MY_919"},
    {MT_REGION_SG_923, 917.0f, 925.0f, 100, 0, 20, false, "SG_923"},
    {MT_REGION_PH_433, 433.0f, 434.7f, 100, 0, 10, false, "PH_433"},
    {MT_REGION_PH_868, 868.0f, 869.4f, 100, 0, 14, false, "PH_868"},
    {MT_REGION_PH_915, 915.0f, 918.0f, 100, 0, 24, false, "PH_915"},
    {MT_REGION_KZ_433, 433.075f, 434.775f, 100, 0, 10, false, "KZ_433"},
    {MT_REGION_KZ_863, 863.0f, 868.0f, 100, 0, 30, false, "KZ_863"},
    {MT_REGION_NP_865, 865.0f, 868.0f, 100, 0, 30, false, "NP_865"},
    {MT_REGION_BR_902, 902.0f, 907.5f, 100, 0, 30, false, "BR_902"},
    {MT_REGION_LORA_24, 2400.0f, 2483.5f, 100, 0, 10, true, "LORA_24"},
    {MT_REGION_UNSET, 902.0f, 928.0f, 100, 0, 30, false, "UNSET"},
};

const MtRegion* mtRegion(uint32_t code) {
    for (const MtRegion& r : REGIONS)
        if (r.code == code) return &r;
    return nullptr;
}

bool mtRegionFitsCap(uint32_t code) {
    const MtRegion* r = mtRegion(code);
    return r && code != MT_REGION_UNSET && r->start >= 862.0f && r->end <= 928.0f;
}

bool mtRegionLimited(uint32_t code) {
    const MtRegion* r = mtRegion(code);
    return r && r->dutyCycle < 100.0f;
}

void mtPresetParams(uint32_t preset, bool wide, float* bw, int* sf, int* cr) {
    switch (preset) {
    case MT_PRESET_SHORT_TURBO: *bw = wide ? 1625.0f : 500.0f; *cr = 5; *sf = 7; break;
    case MT_PRESET_SHORT_FAST: *bw = wide ? 812.5f : 250.0f; *cr = 5; *sf = 7; break;
    case MT_PRESET_SHORT_SLOW: *bw = wide ? 812.5f : 250.0f; *cr = 5; *sf = 8; break;
    case MT_PRESET_MEDIUM_FAST: *bw = wide ? 812.5f : 250.0f; *cr = 5; *sf = 9; break;
    case MT_PRESET_MEDIUM_SLOW: *bw = wide ? 812.5f : 250.0f; *cr = 5; *sf = 10; break;
    case MT_PRESET_LONG_TURBO: *bw = wide ? 1625.0f : 500.0f; *cr = 8; *sf = 11; break;
    case MT_PRESET_LONG_MODERATE: *bw = wide ? 406.25f : 125.0f; *cr = 8; *sf = 11; break;
    case MT_PRESET_LONG_SLOW: *bw = wide ? 406.25f : 125.0f; *cr = 8; *sf = 12; break;
    default: *bw = wide ? 812.5f : 250.0f; *cr = 5; *sf = 11; break;     // LongFast, or one it does not know
    }
}

const char* mtPresetName(uint32_t preset) {
    switch (preset) {
    case MT_PRESET_SHORT_TURBO: return "ShortTurbo";
    case MT_PRESET_SHORT_SLOW: return "ShortSlow";
    case MT_PRESET_SHORT_FAST: return "ShortFast";
    case MT_PRESET_MEDIUM_SLOW: return "MediumSlow";
    case MT_PRESET_MEDIUM_FAST: return "MediumFast";
    case MT_PRESET_LONG_SLOW: return "LongSlow";
    case MT_PRESET_LONG_FAST: return "LongFast";
    case MT_PRESET_LONG_TURBO: return "LongTurbo";
    case MT_PRESET_LONG_MODERATE: return "LongMod";
    default: return "Invalid";
    }
}

bool mtPresetOffered(uint32_t p) {
    return p == MT_PRESET_LONG_FAST || (p >= MT_PRESET_MEDIUM_SLOW && p <= MT_PRESET_LONG_TURBO);
}

uint32_t mtDjb2(const char* s) {
    uint32_t h = 5381;
    for (; s && *s; s++) h = ((h << 5) + h) + (uint8_t)*s;
    return h;
}

bool mtRadioPlan(uint32_t region, uint32_t preset, uint32_t channelNum, const char* primaryName, int chipMaxDbm, MtRadioPlan* out) {
    memset(out, 0, sizeof(*out));
    const MtRegion* r = mtRegion(region);
    if (!r) return false;
    float bw;
    int sf, cr;
    mtPresetParams(preset, r->wideLora, &bw, &sf, &cr);
    if ((r->end - r->start) < bw / 1000) {                   // too narrow for it: LongFast, as Meshtastic falls back
        preset = MT_PRESET_LONG_FAST;
        out->fellBack = true;
        mtPresetParams(preset, r->wideLora, &bw, &sf, &cr);
    }
    const uint32_t slots = (uint32_t)floorf((r->end - r->start) / (r->spacing + (bw / 1000)));
    if (slots == 0) return false;
    const char* name = primaryName && primaryName[0] ? primaryName : mtPresetName(preset);
    const uint32_t slot = (channelNum ? channelNum - 1 : mtDjb2(name)) % slots;
    out->region = region;
    out->preset = preset;
    out->bwKhz = bw;
    out->sf = sf;
    out->cr = cr;
    out->slots = slots;
    out->slot = slot;
    out->defaultSlot = slot == mtDjb2(mtPresetName(preset)) % slots;
    out->freqMhz = r->start + (bw / 2000) + ((float)slot * (bw / 1000));
    int power = r->powerLimit ? r->powerLimit : 17;
    if (power > chipMaxDbm) power = chipMaxDbm;
    out->powerDbm = power;
    return true;
}

// 2.5 symbols of channel activity detection, then 0.2 + 0.4 + 7 ms of propagation, turnaround and processing.
uint32_t mtSlotMs(int sf, float bw) { return (uint32_t)(2.5f * (float)(1u << sf) / bw + 0.2f + 0.4f + 7.0f); }

uint32_t mtFrameAirMs(int bytes, int sf, float bwKhz, int cr) {
    const double tsym = (double)(1u << sf) / (double)bwKhz;            // ms
    const int de = tsym >= 16.0 ? 1 : 0;                               // low data rate optimisation
    const int num = 8 * bytes - 4 * sf + 28 + 16;
    const int den = 4 * (sf - 2 * de);
    const int symb = num > 0 ? (num + den - 1) / den * cr : 0;
    return (uint32_t)lround((16 + 4.25) * tsym + (8 + symb) * tsym);
}

void mtDutyReset(MtDuty* d) { memset(d, 0, sizeof(*d)); }

// The minutes move on by the time gone since the current one began (the 49.7-day wrap of the clock changes nothing).
static void dutyMove(MtDuty* d, uint32_t nowMs) {
    if (!d->started) { mtDutyReset(d); d->started = true; d->minuteStartMs = nowMs; return; }
    int k = 0;
    while (nowMs - d->minuteStartMs >= 60000u && k < 60) {
        d->minuteStartMs += 60000u;
        d->at = (uint8_t)((d->at + 1) % 60);
        d->minute[d->at] = 0;
        k++;
    }
    if (nowMs - d->minuteStartMs >= 60000u) d->minuteStartMs = nowMs;   // gone over an hour: all cleared already
}

void mtDutyAdd(MtDuty* d, uint32_t nowMs, uint32_t airMs) {
    dutyMove(d, nowMs);
    d->minute[d->at] += airMs;
}

uint32_t mtDutyUsedMs(MtDuty* d, uint32_t nowMs) {
    dutyMove(d, nowMs);
    uint32_t s = 0;
    for (uint32_t v : d->minute) s += v;
    return s;
}

bool mtDutyAllows(MtDuty* d, const MtRegion* r, uint32_t nowMs, uint32_t airMs, bool background) {
    if (!r || r->dutyCycle >= 100.0f) return true;
    const double hourMs = 3600000.0;
    const double share = (double)r->dutyCycle / 100.0 * (background ? 0.5 : 1.0);
    const uint32_t used = mtDutyUsedMs(d, nowMs);
    if (background) return (double)used / hourMs < share;                // Meshtastic's polite rule, as it checks it
    return (double)(used + airMs) <= share * hourMs;                     // every frame: never over the region's share
}

uint32_t mtRegionCheck(uint32_t region, uint32_t nodeNum) {
    char t[48];
    snprintf(t, sizeof(t), "NightGlass region %lu !%08lx", (unsigned long)region, (unsigned long)nodeNum);
    return mtDjb2(t);
}

// Digits only, at most `maxDigits` of them, up to `end` (or the line's end).
static bool digits(const char* s, char end, int maxDigits, uint32_t* v) {
    uint32_t n = 0;
    int k = 0;
    for (; s[k] && s[k] != end; k++) {
        if (s[k] < '0' || s[k] > '9' || k >= maxDigits) return false;
        n = n * 10 + (uint32_t)(s[k] - '0');
    }
    if (k == 0 || s[k] != end) return false;
    *v = n;
    return true;
}

int mtRadioConfLine(const char* line, uint32_t nodeNum, uint32_t* region, uint32_t* preset, uint32_t* slot) {
    uint32_t v = 0;
    if (strncmp(line, "REGION:", 7) == 0) {
        const char* c = strchr(line + 7, ',');
        if (!c || !digits(line + 7, ',', 3, &v) || strlen(c + 1) != 8) return -1;
        uint32_t chk = 0;
        for (int i = 1; i <= 8; i++) {
            const char h = c[i];
            const int d = h >= '0' && h <= '9' ? h - '0' : h >= 'a' && h <= 'f' ? h - 'a' + 10 : h >= 'A' && h <= 'F' ? h - 'A' + 10 : -1;
            if (d < 0) return -1;
            chk = chk << 4 | (uint32_t)d;
        }
        if (chk != mtRegionCheck(v, nodeNum) || !mtRegionFitsCap(v)) return -1;
        *region = v;
        return 1;
    }
    if (strncmp(line, "PRESET:", 7) == 0) {
        if (!digits(line + 7, 0, 2, &v) || !mtPresetOffered(v)) return -1;
        *preset = v;
        return 1;
    }
    if (strncmp(line, "SLOT:", 5) == 0) {
        if (!digits(line + 5, 0, 3, &v) || v > 255) return -1;   // (checked again against the band's slots when used)
        *slot = v;
        return 1;
    }
    return 0;
}
