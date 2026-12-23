// The Meshtastic phone link (1.34): what the Meshtastic app expects of a node over Bluetooth. The app writes ToRadio
// messages and reads FromRadio messages one at a time; a counter (FromNum) tells it when there is something to read.
// Pure logic: bytes in, bytes out. Written for NightGlass from the protocol's published field numbers and the order
// in which a node answers a configuration request; no Meshtastic code is used.
//
// On "want config": this device's MyNodeInfo, its own NodeInfo, DeviceMetadata, the 8 channels (0: the public
// "LongFast", the rest off), the configuration sections, the module sections (empty), the other nodes, then
// config_complete_id with the request's number. Two request numbers are special (as in Meshtastic 2.7): 69420 =
// configuration only (no other nodes), 69421 = nodes only. Then packets as they come.
//
// (1.41) Settings from the app (Meshtastic's AdminMessage), only from the connected app to this device (the app
// writes to its own node; Meshtastic asks a session passkey only of admins over the air, and so does this device:
// admin over the air is refused). What is taken: the owner's names (set_owner), the role (only as set on the Cardputer, 1.44), the name
// card's interval, the position's interval, the hop limit and "OK to MQTT" (LoRa: the preset, region and slot must
// stay LongFast, US, the default slot), the private key (1.40); a node removed; a contact added (its card or QR code).
// Answered as a Meshtastic node answers: get_owner / get_config / get_module_config / get_channel / get_device_metadata
// with the matching *_response (and a session passkey, which the app keeps). Begin / commit edit settings and the
// app's clock (set_time_only) are acknowledged. (1.46) Also taken: nodes marked favourite, ignored or muted, the node
// list cleared, restart, switch off. Every other admin message is refused (Routing NOT_AUTHORIZED): above all every
// firmware update and factory reset (ota_request, enter_dfu_mode_request, factory_reset_*).
#pragma once
#include <stdint.h>

#include "mtmesh.h"

static const uint32_t MTP_NONCE_ONLY_CONFIG = 69420, MTP_NONCE_ONLY_NODES = 69421;
static const int MTP_FRAME_MAX = 512;                 // the longest FromRadio (the Bluetooth MTU asked for)
// (1.45.1) What the app is told: the Meshtastic release this is checked against (tools/mt_phone_check, with classes of
// 2.7 and 2.8), then ".ns" and NightSignal's version (NightGlass: ".ng"). The fourth part is needed: the iOS app keeps only what comes
// before the last dot (plain "2.7.26" would read as 2.7 and keep the update notice). Was "2.6.11.ng134" up to 1.45.
static const char* const MTP_FW_VERSION = "2.7.26.ns121";
// DeviceMetadata.excluded_modules (1.46): every module and page this device does not have, so that the apps hide them:
// all of 0x0001 (MQTT) to 0x1000 (people counter) but telemetry (0x20) and canned messages (0x40, the quick messages); network (0x4000); the status message (0x8000).
static const uint32_t MTP_EXCLUDED_MODULES = 0xDD9E;   // (1.46: and MQTT 0x1, through the phone, and neighbour info 0x200)
static const uint32_t MTP_MIN_APP = 30200;            // MyNodeInfo.min_app_version (format: 1 + major, minor, patch)

enum MtpState : uint8_t {
    MTPS_IDLE, MTPS_MY_INFO, MTPS_OWN_NODE, MTPS_METADATA, MTPS_CHANNELS, MTPS_CONFIG, MTPS_MODULES, MTPS_NODES,
    MTPS_COMPLETE, MTPS_PACKETS,
};

struct MtPhone {
    uint8_t state;
    int idx;                                          // within the state: channel, section, node
    uint32_t nonce;
    uint32_t fromRadioId;
    uint8_t qsDue;                                    // QueueStatus messages to send first (1.46: up to 4, one per packet)
    int32_t qsRes[4];
    uint32_t qsId[4];
    uint32_t rebootCount;
    int txPowerDbm;
    uint32_t configsSent;                             // (for the screen: how many times the app asked)
    bool keyDue;                                      // (1.40) the app set a new private key: newKey, for the caller
    uint8_t newKey[32];
    // (1.41) settings the app changed, for the caller to keep (the names, hops and intervals are in MtMesh already)
    bool ownerChanged, settingsChanged;
    uint32_t removedNode;                             // a node the app removed (0 = none)
    uint8_t passkey[8];                               // the session passkey given with every answer (as Meshtastic)
    uint32_t passkeyMs;
    bool hasPasskey;
    // (1.42) the app changed the preset or slot (radioDue: newPreset / newChannelNum, for the caller to apply and keep),
    // or a channel (in MtMesh already; channelsChanged: for the caller to keep and, if the primary changed, retune)
    bool radioDue, channelsChanged;
    uint32_t newPreset, newChannelNum;
    uint32_t gaveFrom[4], gaveId[4];
    uint8_t gaveSaid[4];                              // (1.47.1) not a text: what the frame said of the text gaveId (MtChatState)
    // (1.46) the last frames handed over, newest first: the text in each (id 0: none)
    // (1.46) for the caller: the phone's clock (0: none), at clockMs; the node list cleared; restart (1) or switch off (2)
    // at powerAtMs
    uint32_t clockUnix, clockMs, powerAtMs;
    bool nodesCleared;
    uint8_t powerDue;
    bool mqttChanged;                                 // (1.46) MtMesh.mqtt changed: to be kept
    bool appChanged;                                  // (1.46) MtMesh.app changed (or metric): for the caller to apply and keep
    bool cannedDue;                                   // the quick messages, as one text with | between them: changed by the app
    char canned[201];
    char refusal[48];                                 // why the last admin message was refused, for the screen
};

enum MtpIn { MTPI_NOTHING, MTPI_CONFIG, MTPI_SENT, MTPI_REFUSED, MTPI_DISCONNECT, MTPI_HEARTBEAT, MTPI_BAD, MTPI_PRIVATE, MTPI_KEY, MTPI_KEY_SAME,
             MTPI_SETTINGS, MTPI_ADMIN_ANSWERED, MTPI_ADMIN_REFUSED,
             MTPI_NODES,                              // (1.46) a node marked, or the list cleared (nodesCleared)
             MTPI_POWER,                              // (1.46) powerDue set or called off
             MTPI_MQTT };                             // (1.46) something from the MQTT server

// (1.41) An AdminMessage from the app, read (only what this device may act on; the rest is counted as "other").
enum MtAdminKind : uint8_t {
    MTA_NONE, MTA_GET_OWNER, MTA_GET_CONFIG, MTA_GET_MODULE, MTA_GET_CHANNEL, MTA_GET_METADATA, MTA_SET_OWNER, MTA_SET_CONFIG,
    MTA_SET_MODULE, MTA_SET_CHANNEL, MTA_BEGIN_EDIT, MTA_COMMIT_EDIT, MTA_REMOVE_NODE, MTA_SET_TIME, MTA_ADD_CONTACT,
    MTA_FIRMWARE,          // ota_request, enter_dfu_mode_request: never taken
    MTA_SYSTEM,            // factory resets: never taken
    MTA_NODE_FLAG, MTA_MUTE_TOGGLE, MTA_CLEAR_NODES, MTA_REBOOT, MTA_SHUTDOWN,   // (1.46)
    MTA_GET_CONN, MTA_FIX_PLACE, MTA_UNFIX_PLACE, MTA_GET_CANNED, MTA_SET_CANNED,
    MTA_OTHER,             // anything else (ringtone, files, ...): not taken
};
struct MtAdmin {
    uint8_t kind;
    int variants;                                     // payload variants seen (more than one: not a valid message)
    uint32_t value;                                   // a request's number (config type, channel index + 1, node, time)
    MtUser user;                                      // set_owner; add_contact's user
    uint32_t contactNum;
    uint8_t flag;                                     // (1.46) MT_NF_*, to set or clear
    bool flagOn;
    int32_t seconds;                                  // (1.46) reboot, shutdown
    bool shortTooLong;                                // set_owner: a short name over 4 bytes (Meshtastic refuses it whole)
    // set_config: the section (Config field 1..10) and what this device may take from it
    int section;
    int other;                                        // fields set that this device does not take (not at their default)
    uint32_t role, niSecs, posSecs;
    uint32_t rebroadcast;                             // (1.44) Config.device.rebroadcast_mode (0 = ALL, as sent when left out)
    bool usePreset, txEnabled, okToMqtt;
    uint32_t preset, region, hopLimit, channelNum;
    uint32_t codingRate;                              // (1.45.1) LoRa coding_rate as sent (0: not set)
    bool btEnabled;
    uint32_t btMode, btPin;
    // (1.46) position: smart (2), fixed (3), 10, 11; lora: power (10), boosted gain (13), ignore MQTT (104), duty override (12)
    bool posSmart, posFixed, rxBoost, ignoreMqtt, dutyOverride;
    uint32_t smartM, smartS;
    MtMqttSet mqtt;                                   // (1.46) the MQTT page; the neighbour info page
    bool mqttSec, mqttEncrypted, mqttProxy, mqttMap, mqttBad;
    bool neighSec, neigh, neighAir;
    uint32_t neighS;
    int32_t txPower;
    uint32_t units;                                   // display: 0 metric, 1 imperial
    MtPosition place;                                 // set_fixed_position
    char text[202];                                   // set_canned_message_module_messages (201: too long)
    int keyLen;                                       // security: the private key's length (0 = none given)
    uint32_t sigPolicy;                               // (1.45) security: packet_signature_policy (0 Compatible, 1 Balanced, 2 Strict)
    uint8_t key[32];
    int moduleLen;                                    // set_module_config / set_channel: the section's size (0 = empty)
    uint8_t chan[96];                                 // (1.42) set_channel: the Channel message itself
    int chanLen;                                      //   (-1: too long to be one)
    // (1.43) the telemetry page (ModuleConfig.telemetry, 6): its switches and intervals as the app sent them
    bool teleSec, teleDevOn, teleEnvOn;
    uint32_t teleEvery, teleEnvEvery;
};
bool mtpAdminDecode(const uint8_t* in, int len, MtAdmin* a);

void mtpInit(MtPhone* p, uint32_t rebootCount, int txPowerDbm);
// A ToRadio message from the app.
MtpIn mtpToRadio(MtPhone* p, MtMesh* m, const uint8_t* in, int len, uint32_t nowMs, uint32_t unixNow);
// The next FromRadio for the app: its length, 0 = nothing now.
int mtpFromRadio(MtPhone* p, MtMesh* m, uint8_t* out, int cap, uint32_t nowMs);
bool mtpHasData(const MtPhone* p, const MtMesh* m);
void mtpDisconnect(MtPhone* p, MtMesh* m, int unread = 0);   // (1.46) unread: frames handed over that the phone never read
bool mtpConnected(const MtPhone* p);                  // the app has asked for the configuration since connecting
