// Meshtastic's radio settings (1.42): its regions, its modem presets, which frequency slot a channel lands on, the
// transmit power a region allows, and airtime / duty-cycle accounting. Pure logic.
//
// The tables and the slot formula are Meshtastic's, as published in its firmware release v2.7.26.54e0d8d
// (src/mesh/RadioInterface.cpp: regions, applyModemConfig; src/mesh/MeshRadio.h: modemPresetToParams;
// src/DisplayFormatters.cpp: the preset names; src/airtime.cpp: the duty cycle) and protobufs 6b1ded43
// (config.proto: the numbers). Written for NightGlass from those values; no Meshtastic code is used.
//
// The slot: numChannels = floor((end - start) / (spacing + bw/1000)); slot = (channel_num ? channel_num - 1 :
// djb2(primary channel name, or the preset's name when it has none)) % numChannels; frequency = start + bw/2000 +
// slot * bw/1000. In float, as Meshtastic computes it, so the same name gives the same frequency.
#pragma once
#include <stdint.h>

enum MtRegionCode : uint32_t {
    MT_REGION_UNSET = 0, MT_REGION_US = 1, MT_REGION_EU_433 = 2, MT_REGION_EU_868 = 3, MT_REGION_CN = 4, MT_REGION_JP = 5,
    MT_REGION_ANZ = 6, MT_REGION_KR = 7, MT_REGION_TW = 8, MT_REGION_RU = 9, MT_REGION_IN = 10, MT_REGION_NZ_865 = 11,
    MT_REGION_TH = 12, MT_REGION_LORA_24 = 13, MT_REGION_UA_433 = 14, MT_REGION_UA_868 = 15, MT_REGION_MY_433 = 16,
    MT_REGION_MY_919 = 17, MT_REGION_SG_923 = 18, MT_REGION_PH_433 = 19, MT_REGION_PH_868 = 20, MT_REGION_PH_915 = 21,
    MT_REGION_ANZ_433 = 22, MT_REGION_KZ_433 = 23, MT_REGION_KZ_863 = 24, MT_REGION_NP_865 = 25, MT_REGION_BR_902 = 26,
};
static const uint32_t MT_REGION_MAX = 26;

struct MtRegion {
    uint32_t code;
    float start, end;             // MHz
    float dutyCycle;              // percent of the time this device may send (100: no limit)
    float spacing;                // MHz between slots
    uint8_t powerLimit;           // dBm
    bool wideLora;                // the 2.4 GHz band's wide bandwidths
    const char* name;             // as Meshtastic names it ("EU_868")
};
// A region by its number; null for a number Meshtastic does not have.
const MtRegion* mtRegion(uint32_t code);
// Whether the Cap LoRa-1262 (its SX1262 and antenna are for 862 to 928 MHz) can serve the region: its whole band in
// that range. The 433 MHz, 470 MHz and 2.4 GHz regions are not offered.
bool mtRegionFitsCap(uint32_t code);
// Whether sends are limited to a share of the time there (EU_868 10 %, TH 10 %, UA_868 1 %, ...).
bool mtRegionLimited(uint32_t code);

enum MtPreset : uint32_t {
    MT_PRESET_LONG_FAST = 0, MT_PRESET_LONG_SLOW = 1, MT_PRESET_VERY_LONG_SLOW = 2, MT_PRESET_MEDIUM_SLOW = 3,
    MT_PRESET_MEDIUM_FAST = 4, MT_PRESET_SHORT_SLOW = 5, MT_PRESET_SHORT_FAST = 6, MT_PRESET_LONG_MODERATE = 7,
    MT_PRESET_SHORT_TURBO = 8, MT_PRESET_LONG_TURBO = 9,
};
// bandwidth (kHz), spreading factor and coding rate (4/cr) of a preset, as Meshtastic's modemPresetToParams: a number it
// has no case for gives LongFast's.
void mtPresetParams(uint32_t preset, bool wideLora, float* bwKhz, int* sf, int* cr);
// The preset's name as Meshtastic shows it ("LongFast", "MediumSlow", "LongMod"); "Invalid" for one it has no name for.
const char* mtPresetName(uint32_t preset);
// The presets offered here: the ones Meshtastic names and does not mark deprecated (LongFast, MediumSlow, MediumFast,
// ShortSlow, ShortFast, LongMod, ShortTurbo, LongTurbo). The deprecated LongSlow is understood but not offered.
bool mtPresetOffered(uint32_t preset);

uint32_t mtDjb2(const char* s);                       // Meshtastic's hash() of a channel name

struct MtRadioPlan {
    uint32_t region, preset;      // preset: the one used (LongFast when the region is too narrow for the one asked)
    bool fellBack;                // the region was too narrow for the preset asked
    float freqMhz, bwKhz;
    int sf, cr, powerDbm;
    uint32_t slot, slots;         // the slot used (0-based) and how many there are
    bool defaultSlot;             // the slot the preset's own name gives (Meshtastic's "default frequency slot")
};
// The radio settings for a region, a preset, a slot asked for (0 = from the primary channel's name, else 1..slots) and
// the primary channel's name ("" = the preset's name), with the chip's highest power. False for a region that is not
// known or has no room for a slot.
bool mtRadioPlan(uint32_t region, uint32_t preset, uint32_t channelNum, const char* primaryName, int chipMaxDbm,
                 MtRadioPlan* out);

// Airtime of one frame of `bytes` (explicit header, CRC on, 16-symbol preamble, low data rate optimisation as the
// SX1262 needs it at SF11/SF12 with 125 kHz or less), in ms.
uint32_t mtFrameAirMs(int bytes, int sf, float bwKhz, int cr);
uint32_t mtSlotMs(int sf, float bwKhz);              // (1.46) Meshtastic's slot time on an SX126x

// Duty cycle: the time this device sent, in 60 one-minute shares of the last hour (as Meshtastic's airtime counter).
struct MtDuty {
    uint32_t minute[60];          // ms sent in each minute
    uint32_t minuteStartMs;       // when the current minute began
    uint8_t at;                   // its index
    bool started;
};
void mtDutyReset(MtDuty* d);
void mtDutyAdd(MtDuty* d, uint32_t nowMs, uint32_t airMs);
uint32_t mtDutyUsedMs(MtDuty* d, uint32_t nowMs);    // sent in the last hour
// May a frame of `airMs` go now, in a region that limits sending? Every frame: only while the hour's sending plus it
// stays within the region's share (10 % = 360 s an hour). Background frames (name cards, positions, telemetry): only
// under half of it, as Meshtastic's polite rule. Always true where the region has no limit.
bool mtDutyAllows(MtDuty* d, const MtRegion* r, uint32_t nowMs, uint32_t airMs, bool background);

// (1.42) The radio settings in /meshtastic/conf.txt: "REGION:<code>,<check, 8 hex digits>", "PRESET:<n>", "SLOT:<n>".
// A region is taken only with the check made for this device's node number (written when the region is set by hand on
// the Cardputer), so a file edited or copied from elsewhere keeps US; and only a region whose band the Cap LoRa-1262
// covers. Returns 1: taken; 0: not one of these lines; -1: one of them, refused (nothing changed).
uint32_t mtRegionCheck(uint32_t region, uint32_t nodeNum);
int mtRadioConfLine(const char* line, uint32_t nodeNum, uint32_t* region, uint32_t* preset, uint32_t* slot);
