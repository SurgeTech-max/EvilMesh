// Meshtastic channels (1.42): up to 8, each with its own name and key, as a Meshtastic radio keeps them; the channel
// link the apps share (and show as a QR code); and the line each is kept as on the card. Pure logic.
//
// As Meshtastic (firmware v2.7.26, src/mesh/Channels.cpp; protobufs channel.proto, apponly.proto): a channel's key is
// its psk: 0 bytes = no encryption (a secondary channel with none takes the primary's key), 1 byte = the public default
// family (0 = none, 1 = the default key, 2..10 = the default with its last byte moved up), 16 = AES-128, 32 = AES-256
// (other lengths padded with zeros to 16 or 32). Its hash (the byte in every frame's header) is the XOR of its name's
// bytes and its key's; a channel with no name is called by the preset's name ("LongFast"). Index 0 is the primary
// (its name picks the frequency slot, lib/cpcore/mtradio.h); 1 to 7 are secondary or off.
//
// The link: https://meshtastic.org/e/#<ChannelSet in base64url, no padding>; ".../e/?add=true#..." adds its
// channels to the ones there instead of replacing them (as Meshtastic's apps and its Python tool read it).
#pragma once
#include <stdint.h>

#include "mtnode.h"

static const int MT_CHANNELS = 8;
static const int MT_CH_NAME = 12;                    // up to 11 bytes and the end
enum MtChRole : uint8_t { MT_CH_OFF = 0, MT_CH_PRIMARY = 1, MT_CH_SECONDARY = 2 };

struct MtChannel {
    uint8_t role;
    char name[MT_CH_NAME];
    uint8_t psk[32];
    uint8_t pskLen;                                  // as given: 0, 1, 16, 32 (others are padded when used)
    uint32_t posPrecision;                           // module_settings.position_precision (0 = not set)
    bool posSet;                                     // (1.46) the app has set the precision: 0 then means "no position here"
    bool muted;                                      // module_settings.is_muted
    bool uplink, downlink;                           // MQTT: through the phone (1.46, mtmqtt.h)
};
struct MtChannels {
    MtChannel ch[MT_CHANNELS];
};

// Meshtastic's defaults: channel 0 primary, no name, the default key; the rest off.
void mtChDefaults(MtChannels* c);
// A name a channel may have: 0 to 11 bytes of printable ASCII without ',' (the primary may have none; a secondary
// needs one).
bool mtChNameOk(const char* s, bool primary);
// The key and hash a channel uses, with its name as heard (a channel without one: `presetName`). False when it is off.
bool mtChKey(const MtChannels* c, int i, const char* presetName, MtKey* k, uint8_t* hash);
bool mtChOpen(const MtChannels* c, int i);   // (1.47) anyone can read it: no key, or one of the public default ones, however written
// The name a channel goes by (its own, or the preset's for a primary without one; "" when off).
const char* mtChName(const MtChannels* c, int i, const char* presetName);
// What kind of key, for the screen: "none", "default", "default+3", "AES-128", "AES-256".
void mtChKeyKind(const MtChannel* ch, char* out, int cap);
int mtChCount(const MtChannels* c);                   // channels not off

// ChannelSettings (channel.proto) of one channel, as the app reads and writes it.
struct PbW;
void mtChSettingsWrite(PbW* w, const MtChannel* ch);     // its fields, into a message being written
int mtChSettingsEncode(const MtChannel* ch, uint8_t* out, int cap);
bool mtChSettingsDecode(const uint8_t* in, int len, MtChannel* ch);
// Channel (index, settings, role): the app's set_channel. The role is taken as given (index 0 must be the primary).
bool mtChannelDecode(const uint8_t* in, int len, int* index, MtChannel* ch);
int mtChannelEncode(const MtChannel* ch, int index, uint8_t* out, int cap);

// The radio settings a link carries (LoRaConfig, as far as this device reads it).
struct MtUrlLora {
    bool has, usePreset;
    uint32_t preset, region, channelNum, hopLimit;
};
// The link for the channels that are on (primary first) and the radio settings. Its length, or 0 if `cap` is too small.
int mtChUrl(const MtChannels* c, uint32_t region, uint32_t preset, uint32_t channelNum, uint32_t hopLimit, char* out, int cap);
// A link read: its channels (in order: the first is the primary unless `add`), how many, and its radio settings.
// False for anything that is not a channel link with at least one channel.
bool mtChUrlParse(const char* url, MtChannel out[MT_CHANNELS], int* n, bool* add, MtUrlLora* lora);
// Take a link's channels. Replace: the first becomes the primary (index 0), the others 1..n-1, the rest off. Add: each
// one whose name is not there already goes into the first channel that is off. Returns how many were taken (-1: a
// replace with a first channel that cannot be a primary, or channels with bad names).
int mtChApply(MtChannels* c, const MtChannel* in, int n, bool add);

// The card (/meshtastic/channels.txt, private: it holds the keys): one line per channel that is on,
// "K,<index>,<role>,<name in hex>,<key in hex>,<position precision>,<flags>" (flags: 1 muted, 2 uplink, 4 downlink).
int mtChLine(const MtChannel* ch, int index, char* out, int cap);
bool mtChLineParse(const char* line, int* index, MtChannel* ch);
// (1.46) "P,index" after it when the app has set the channel's position precision (1.45 skips the line). 0: not needed.
int mtChPosLine(const MtChannel* ch, int index, char* out, int cap);
bool mtChPosParse(const char* line, int* index);

// Base64url as the link uses it (no padding; '+' and '/' are read too, and padding is skipped).
int mtB64UrlEncode(const uint8_t* in, int len, char* out, int cap);
int mtB64UrlDecode(const char* in, int len, uint8_t* out, int cap);
