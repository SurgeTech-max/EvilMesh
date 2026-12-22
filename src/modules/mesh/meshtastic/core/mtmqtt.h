#pragma once
// (1.46) MQTT through the phone: the connected app talks to the server, this device hands it packets and takes some back,
// as a Meshtastic node with "proxy to client" on. Off until switched on in the app, and then per channel (its uplink and
// downlink switches). Narrower than a stock node in three ways, on purpose:
//  - packets go up as they were on the air, still encrypted (never opened), and another node's only with its "OK to MQTT";
//  - a private message between two other nodes is not handed up (whether its sender allows that cannot be read);
//  - what comes down is shown here and in the app but never sent out over the radio, whatever the role; nor does it make
//    this device answer over the radio: a direct message is acknowledged through the server, a request is not answered.
// The settings are kept in /meshtastic/mqtt.txt (private: a server's user name and password).
#include "mtmesh.h"

void mtmMqttDefaults(MtMqttSet* s);
bool mtmMqttTextOk(const char* t);                             // printable ASCII, no blank at either end
int mtmMqttFormat(const MtMqttSet* s, char* out, int cap);    // the card file; 0: does not fit
bool mtmMqttLine(const char* line, MtMqttSet* s);

// The settings taken: the packets' places made or given back. Null: off. False: no memory for them (nothing goes up).
bool mtmMqttSet(MtMesh* m, const MtMqttSet* s);
// The topic's root: as set, or "msh/US" with the region's name (a Meshtastic node's default). Told to the app as well.
void mtmMqttRoot(const MtMesh* m, char* out, int cap, bool usual = false);   // usual: the default, whatever is set
bool mtmMqttOn(const MtMesh* m, bool up);                     // switched on, an app connected, a channel with that switch
// A frame for the server: its channel, or a private one (to or from this device). For mtmesh.cpp.
void mtmMqttUp(MtMesh* m, const uint8_t* f, int n, uint8_t ch, bool pki, float snr, int rssi, uint32_t unixNow);
// The next one as the app's message (topic, envelope) into `w`; false: none.
bool mtmMqttPop(MtMesh* m, PbW* w);
// One from the server (MqttClientProxyMessage): true if a packet was taken.
bool mtmMqttDown(MtMesh* m, const uint8_t* in, int len, uint32_t nowMs, uint32_t unixNow);
