#include "mtphone.h"

#include "mtradio.h"

#include <stdio.h>
#include <string.h>

#include "mtmqtt.h"
#include "pb.h"
#include "quicktext.h"
#include "sha256.h"

// FromRadio
enum { FR_ID = 1, FR_PACKET = 2, FR_MY_INFO = 3, FR_NODE_INFO = 4, FR_CONFIG = 5, FR_COMPLETE = 7, FR_MODULE = 9,
       FR_CHANNEL = 10, FR_QUEUE = 11, FR_METADATA = 13, FR_MQTT = 14, FR_NOTIFICATION = 16 };
static const int CONFIG_SECTIONS = 8;                // device .. security (Config fields 1..8)
static const int MODULE_SECTIONS = 13;               // ModuleConfig fields 1..13
static const int CHANNELS = 8;

void mtpInit(MtPhone* p, uint32_t rebootCount, int txPowerDbm) {
    memset(p, 0, sizeof(*p));
    p->rebootCount = rebootCount;
    p->txPowerDbm = txPowerDbm;
}

bool mtpConnected(const MtPhone* p) { return p->state != MTPS_IDLE; }

void mtpDisconnect(MtPhone* p, MtMesh* m, int unread) {
    for (int i = 0; i < unread && i < 4; i++)
        if (p->gaveId[i] && p->gaveSaid[i]) { mtmPhoneOwe(m, p->gaveId[i], p->gaveSaid[i]); p->gaveId[i] = 0; }   // (1.47.1)
        else if (p->gaveId[i]) { mtmPhoneHas(m, p->gaveFrom[i], p->gaveId[i], false); p->gaveId[i] = 0; }   // given again next time
    p->state = MTPS_IDLE;
    p->qsDue = 0;
    mtmPhoneOn(m, false);
}

// ------------------------------------------------------------------ writing
static void writeData(PbW* w, int field, const MtData* d) {
    uint8_t tmp[MT_DATA_PAYLOAD_MAX + 48];
    const int n = mtDataEncode(d, tmp, sizeof(tmp));
    if (n <= 0) { w->ok = false; return; }
    pbBytes(w, field, tmp, n, true);
}

static void writePacket(PbW* w, const MtPhonePacket* k, const MtMesh* m) {
    pbFixed32(w, 1, k->from);
    pbFixed32(w, 2, k->to);
    pbU32(w, 3, k->ch);                                     // (1.37) the channel (0, left out, or 1)
    writeData(w, 4, &k->d);
    pbFixed32(w, 6, k->id);
    pbFixed32(w, 7, k->rxTime);
    pbFloat(w, 8, k->snr);
    pbU32(w, 9, k->hopLimit);
    pbBool(w, 10, k->wantAck);
    pbI32(w, 12, k->rssi);
    pbBool(w, 14, k->viaMqtt);                              // (1.46)
    pbU32(w, 15, k->hopStart);
    if (k->pki) {                                           // (1.39) a private message: the sender's key, and the lock flag
        const MtNodeRec* r = mtmNode(m, k->from);
        if (r && r->hasKey) pbBytes(w, 16, r->key, 32, true);
        pbBool(w, 17, true);
    }
    pbU32(w, 18, k->nextHop);                               // (1.46) by which route it came, as heard
    pbU32(w, 19, k->relay);
    if (k->from != m->myNum) pbU32(w, 21, 1);               // (1.46) transport_mechanism: heard over LoRa
    pbBool(w, 22, k->sigOk);                                // (1.45) xeddsa_signed: its signature verified here
}

static void writePosition(PbW* w, int field, int32_t latI, int32_t lonI, uint32_t time, int32_t alt = 0, uint32_t bits = 0) {
    MtPosition pos;
    memset(&pos, 0, sizeof(pos));
    pos.hasLat = pos.hasLon = true;
    pos.latI = latI;
    pos.lonI = lonI;
    pos.time = time;
    pos.hasAlt = alt != 0;                                   // (1.46)
    pos.alt = alt;
    pos.precisionBits = bits;
    uint8_t tmp[64];
    const int n = mtPositionEncode(&pos, tmp, sizeof(tmp));
    if (n > 0) pbBytes(w, field, tmp, n, true);
}

static void writeNode(PbW* w, const MtNodeRec* r) {
    pbU32(w, 1, r->num);
    if (r->hasUser) {
        MtUser u;
        memset(&u, 0, sizeof(u));
        mtUserId(r->num, u.id);
        snprintf(u.longName, sizeof(u.longName), "%s", r->rawLong[0] ? r->rawLong : r->longName);      // (1.46) as they came
        snprintf(u.shortName, sizeof(u.shortName), "%s", r->rawShort[0] ? r->rawShort : r->shortName);
        u.hwModel = r->hw;
        u.role = r->role;
        u.unmsg = r->unmsg;
        if (r->hasKey) {                                    // (1.39) its key: the app can write to it privately
            memcpy(u.publicKey, r->key, 32);
            u.publicKeyLen = 32;
        }
        uint8_t tmp[96];
        const int n = mtUserEncode(&u, tmp, sizeof(tmp));
        if (n > 0) pbBytes(w, 2, tmp, n, true);
    }
    if (r->hasPos) writePosition(w, 3, r->latI, r->lonI, r->posTime, r->alt);
    pbFloat(w, 4, r->snr);
    pbFixed32(w, 5, r->heardUnix);
    if (r->tele.has & (MT_TH_BAT | MT_TH_V | MT_TH_CU | MT_TH_AT | MT_TH_UP)) {   // (1.46) device_metrics, as it told them last
        const int s = pbBegin(w, 6);
        if (r->tele.has & MT_TH_BAT) pbU32(w, 1, r->tele.battery, true);
        if (r->tele.has & MT_TH_V) pbFloat(w, 2, (float)r->tele.mV / 1000.0f);
        if (r->tele.has & MT_TH_CU) pbFloat(w, 3, (float)r->tele.chUtil10 / 10.0f);
        if (r->tele.has & MT_TH_AT) pbFloat(w, 4, (float)r->tele.airTx10 / 10.0f);
        if (r->tele.has & MT_TH_UP) pbU32(w, 5, r->tele.uptime);
        pbEnd(w, s);
    }
    pbU32(w, 7, r->ch);                                     // (1.46) the channel it was last heard on
    pbBool(w, 8, r->viaMqtt);
    if (r->hops >= 0) pbU32(w, 9, (uint32_t)r->hops, true);   // optional: 0 (heard directly) is sent
    pbBool(w, 10, r->flags & MT_NF_FAVORITE);               // (1.46) its marks
    pbBool(w, 11, r->flags & MT_NF_IGNORED);
    pbBool(w, 13, r->flags & MT_NF_MUTED);
    pbBool(w, 14, r->signer);                               // (1.45) has_xeddsa_signed: a good signature seen (signing on)
}

static void writeOwnNode(PbW* w, const MtMesh* m) {
    pbU32(w, 1, m->myNum);
    uint8_t tmp[120];                                    // (1.47.1: a 39-letter name and the mark: 99)
    const int n = mtUserEncode(&m->me, tmp, sizeof(tmp));
    if (n > 0) pbBytes(w, 2, tmp, n, true);
    if (m->shareFix && m->hasFix) writePosition(w, 3, m->fixLatI, m->fixLonI, 0, m->fixAlt, 32);   // (1.46) for its own app only
    if (m->hasDevStats) {                                   // (1.46) device_metrics
        const int s = pbBegin(w, 6);
        pbU32(w, 1, m->devStats.battery, true);
        if (m->devStats.voltageMv) pbFloat(w, 2, (float)m->devStats.voltageMv / 1000.0f);
        pbU32(w, 5, m->devStats.uptimeS);
        pbEnd(w, s);
    }
    pbBool(w, 10, true);                                    // is_favorite, as a node shows itself
    pbBool(w, 14, m->signOn && m->edReady);                 // (1.45) has_xeddsa_signed: this device signs
}

static void writeChannel(PbW* w, int index, const MtMesh* m) {
    pbU32(w, 1, (uint32_t)index);
    // (1.42) every channel as it is set: its name, its key (the app shows and shares it, as from any Meshtastic radio)
    MtChannel def;
    MtChannels d;
    mtChDefaults(&d);
    def = d.ch[0];
    const MtChannel* ch = m ? &m->chans.ch[index] : index == 0 ? &def : nullptr;
    if (!ch || ch->role == MT_CH_OFF) return;                // DISABLED (0, left out)
    if (!ch->posSet) {                                       // (1.46) never set in the app: what this device does is told
        def = *ch;
        def.posPrecision = m ? mtmPosBits(m, index) : MT_POS_PRECISION;
        ch = &def;
    }
    const int s = pbBegin(w, 2);
    mtChSettingsWrite(w, ch);
    pbEnd(w, s);
    pbU32(w, 3, ch->role);
}

static void writeConfig(PbW* w, int section, const MtPhone* p, const MtMesh* m) {
    const int s = pbBegin(w, section);
    switch (section) {
    case 1:                                                 // device: role; (1.41) the name card's interval if changed
        // (1.44) the role as set on the Cardputer: CLIENT (rebroadcast mode LOCAL_ONLY) or CLIENT_MUTE
        pbU32(w, 1, m && m->relayOn ? MT_ROLE_CLIENT : MT_ROLE_CLIENT_MUTE);
        if (m && m->relayOn) pbU32(w, 6, MT_REBROADCAST_LOCAL_ONLY);
        if (m && m->nodeinfoEveryMs != MT_NODEINFO_EVERY_MS) pbU32(w, 7, m->nodeinfoEveryMs / 1000);
        break;
    case 2:                                                 // (1.41) position: its interval if changed
        if (m && m->posEveryMs != MT_POS_EVERY_MS) pbU32(w, 1, m->posEveryMs / 1000);
        if (m) {                                            // (1.46)
            pbBool(w, 2, m->app.smart);
            pbBool(w, 3, m->app.fixedPos);
            pbU32(w, 10, m->app.smartM);
            pbU32(w, 11, m->app.smartS);
        }
        pbU32(w, 13, 1);                                    // gps_mode: ENABLED
        break;
    case 6:                                                 // lora: as this device's radio is set (1.42: region, preset, slot)
        pbBool(w, 1, true);                                 // use_preset
        pbU32(w, 2, m ? m->preset : 0);
        pbU32(w, 7, m ? m->region : 1);
        if (m && m->channelNum) pbU32(w, 11, m->channelNum);
        pbU32(w, 8, m ? m->hops : MT_HOPS);                 // (1.41) as the app set it
        pbBool(w, 9, true);                                 // tx_enabled
        pbI32(w, 10, p->txPowerDbm);
        if (m) pbBool(w, 13, m->app.rxBoost);               // (1.46)
        if (m) pbBool(w, 104, m->app.ignoreMqtt);
        if (m && m->okToMqtt) pbBool(w, 105, true);         // (1.41) config_ok_to_mqtt
        break;
    case 5:                                                 // (1.46) display: the screens' units; the clock is a 12-hour one
        if (!(m && m->metric)) pbU32(w, 6, 1);
        pbBool(w, 12, true);
        break;
    case 7:                                                 // bluetooth: on, random PIN (0, left out) or (1.46) the app's own
        pbBool(w, 1, true);
        if (m && m->app.pin) { pbU32(w, 2, 1); pbU32(w, 3, m->app.pin); }
        break;
    case 8:                                                 // (1.39) security: this device's public key; (1.40) and its
        if (m && m->pkiOn) {                                //   private key, as a Meshtastic radio gives its own app
            pbBytes(w, 1, m->me.publicKey, 32, true);
            pbBytes(w, 2, m->priv, 32, true);
        }
        if (m && m->signOn) pbU32(w, 9, MT_SIG_POLICY_BALANCED);   // (1.45) packet_signature_policy (Compatible: left out)
        break;
    default: break;                                         // position, power, network, display: defaults
    }
    pbEnd(w, s);
}

static void writeMetadata(PbW* w, const MtMesh* m) {
    pbStr(w, 1, MTP_FW_VERSION);
    pbU32(w, 2, 24);                                        // device_state_version
    pbBool(w, 3, true);                                     // (1.46) canShutdown
    pbBool(w, 5, true);                                     // hasBluetooth
    pbU32(w, 7, m && m->relayOn ? MT_ROLE_CLIENT : MT_ROLE_CLIENT_MUTE);   // (1.44)
    pbBool(w, 11, m && m->pkiOn);                           // (1.46) hasPKC
    pbU32(w, 9, MT_HW_CARDPUTER_ADV);                       // (1.41) hw_model: M5STACK_CARDPUTER_ADV
    pbBool(w, 14, true);                                    // (1.45) has_xeddsa: this build checks signatures (when on)
    // (1.45.1) excluded_modules: the status message module (2.7.20 on) is not on this device. Without this bit the
    // apps, seeing 2.7.26, open an editor for it and Android waits for its page first.
    pbU32(w, 12, MTP_EXCLUDED_MODULES);
}

// ------------------------------------------------------------------ reading
static bool readPacket(const uint8_t* in, int len, uint32_t* to, uint32_t* id, uint32_t* channel, bool* wantAck,
                       uint8_t* hopLimit, MtData* d, bool* hasData, bool* pki, uint8_t key[32], bool* hasKey) {
    PbR r;
    PbField f;
    pbReader(&r, in, len);
    *to = 0;
    *id = 0;
    *channel = 0;
    *wantAck = false;
    *hopLimit = 0;
    *hasData = false;
    *pki = false;
    *hasKey = false;
    while (pbNext(&r, &f)) {
        if (f.field == 2 && f.wireType == PB_I32) *to = (uint32_t)f.v;
        else if (f.field == 3 && f.wireType == PB_VARINT) *channel = (uint32_t)f.v;
        else if (f.field == 4 && f.wireType == PB_LEN) *hasData = mtDataDecode(f.data, f.len, d);
        else if (f.field == 6 && f.wireType == PB_I32) *id = (uint32_t)f.v;
        else if (f.field == 9 && f.wireType == PB_VARINT) *hopLimit = (uint8_t)(f.v > 7 ? 7 : f.v);
        else if (f.field == 10 && f.wireType == PB_VARINT) *wantAck = f.v != 0;
        else if (f.field == 16 && f.wireType == PB_LEN && f.len == 32) { memcpy(key, f.data, 32); *hasKey = true; }   // (1.39)
        else if (f.field == 17 && f.wireType == PB_VARINT) *pki = f.v != 0;
    }
    return !r.bad;
}

static void queueStatus(MtPhone* p, int32_t res, uint32_t id) {
    if (p->qsDue == 4) {                                     // full: the oldest goes
        memmove(p->qsRes, p->qsRes + 1, 3 * sizeof(p->qsRes[0]));
        memmove(p->qsId, p->qsId + 1, 3 * sizeof(p->qsId[0]));
        p->qsDue = 3;
    }
    p->qsRes[p->qsDue] = res;
    p->qsId[p->qsDue++] = id;
}

// ------------------------------------------------------------------ (1.41) settings from the app (AdminMessage)
static int countOther(const uint8_t* in, int len, bool* bad, int but = 0) {   // a section this device does not take: any field set (but one)
    PbR r;
    PbField f;
    int n = 0;
    pbReader(&r, in, len);
    while (pbNext(&r, &f)) n += f.field != but && !(f.wireType == PB_VARINT && f.v == 0) && !(f.wireType == PB_LEN && f.len == 0) &&
                               !(f.wireType == PB_I32 && f.v == 0);
    if (r.bad) *bad = true;
    return n;
}

// (1.43) The telemetry page: the device and environment switches (14, 3) and their intervals (1, 2) read; any other
// field set counts as a module switched on (refused as before).
static int readTelemetryPage(const uint8_t* in, int len, MtAdmin* a, bool* bad) {
    PbR r;
    PbField f;
    int other = 0;
    a->teleSec = true;
    pbReader(&r, in, len);
    while (pbNext(&r, &f)) {
        const bool zero = (f.wireType == PB_VARINT || f.wireType == PB_I32) ? f.v == 0 : f.wireType == PB_LEN ? f.len == 0 : false;
        if (f.wireType == PB_VARINT && f.field == 1) a->teleEvery = (uint32_t)f.v;
        else if (f.wireType == PB_VARINT && f.field == 2) a->teleEnvEvery = (uint32_t)f.v;
        else if (f.wireType == PB_VARINT && f.field == 3) a->teleEnvOn = f.v != 0;
        else if (f.wireType == PB_VARINT && f.field == 14) a->teleDevOn = f.v != 0;
        else other += !zero;
    }
    if (r.bad) *bad = true;
    return other;
}

// (1.43) A module's page as this device has it: every module off (its page empty) except telemetry, which says what
// this device sends (set on the Cardputer) and how often.
// (1.46) The MQTT page. False: a text too long, or not plain letters and signs.
static bool readMqttPage(const uint8_t* in, int len, MtAdmin* a) {
    PbR r;
    PbField f;
    mtmMqttDefaults(&a->mqtt);
    a->mqttSec = true;
    pbReader(&r, in, len);
    auto text = [&](char* dst, int cap) {
        if (f.wireType != PB_LEN || f.len >= cap) return false;
        memcpy(dst, f.data, (size_t)f.len);
        dst[f.len] = 0;
        return (int)strlen(dst) == f.len && mtmMqttTextOk(dst);
    };
    while (pbNext(&r, &f)) {
        bool ok = true;
        if (f.field == 1) a->mqtt.on = f.v != 0;
        else if (f.field == 2) ok = text(a->mqtt.address, sizeof(a->mqtt.address));
        else if (f.field == 3) ok = text(a->mqtt.user, sizeof(a->mqtt.user));
        else if (f.field == 4) ok = text(a->mqtt.pass, sizeof(a->mqtt.pass));
        else if (f.field == 5) a->mqttEncrypted = f.v != 0;
        else if (f.field == 7) a->mqtt.tls = f.v != 0;
        else if (f.field == 8) ok = text(a->mqtt.root, sizeof(a->mqtt.root));
        else if (f.field == 9) a->mqttProxy = f.v != 0;
        else if (f.field == 10) a->mqttMap = f.v != 0;
        if (!ok) a->mqttBad = true;
    }
    return !r.bad;
}
static bool readNeighPage(const uint8_t* in, int len, MtAdmin* a) {   // (1.46)
    PbR r;
    PbField f;
    a->neighSec = true;
    pbReader(&r, in, len);
    while (pbNext(&r, &f)) {
        if (f.wireType != PB_VARINT) continue;
        if (f.field == 1) a->neigh = f.v != 0;
        else if (f.field == 2) a->neighS = f.v > 7 * 86400u ? 7 * 86400u : (uint32_t)f.v;
        else if (f.field == 3) a->neighAir = f.v != 0;
    }
    return !r.bad;
}

static void writeModule(PbW* w, int section, const MtMesh* m) {
    const int t = pbBegin(w, section);
    if (section == 6) {
        const uint32_t every = m->teleEveryMs / 1000u;
        pbU32(w, 1, every);
        pbU32(w, 2, every);
        pbBool(w, 3, m->teleEnv);
        pbBool(w, 14, m->teleDev);
    }
    if (section == 1) {                                     // (1.46) MQTT: through the phone, encrypted
        pbBool(w, 1, m->mqtt.on);
        pbStr(w, 2, m->mqtt.address);
        pbStr(w, 3, m->mqtt.user);
        pbStr(w, 4, m->mqtt.pass);
        pbBool(w, 5, true);
        pbBool(w, 7, m->mqtt.tls);
        char root[32];
        mtmMqttRoot(m, root, sizeof(root));
        pbStr(w, 8, root);
        pbBool(w, 9, true);
    }
    if (section == 10) {                                    // (1.46) neighbour info
        pbBool(w, 1, m->app.neigh);
        pbU32(w, 2, m->app.neighS ? m->app.neighS : MT_NEIGH_S);
        pbBool(w, 3, m->app.neighAir);
    }
    if (section == 7) pbBool(w, 9, true);                   // (1.46) canned messages: the quick messages
    pbEnd(w, t);
}

static bool readConfig(const uint8_t* in, int len, MtAdmin* a) {
    PbR r;
    PbField f;
    const uint8_t* sec = nullptr;
    int secLen = 0, sections = 0;
    pbReader(&r, in, len);
    while (pbNext(&r, &f)) {
        if (f.wireType != PB_LEN || f.field < 1 || f.field > 10) return false;
        sections++;
        a->section = f.field;
        sec = f.data;
        secLen = f.len;
    }
    if (r.bad || sections != 1) return false;
    bool bad = false;
    a->txEnabled = false;
    pbReader(&r, sec, secLen);
    switch (a->section) {
    // The apps send a whole section back as they read it, with the user's change: fields this device has no use for
    // (buzzer, LED, GPS pins and modes, smart position, the time zone: the clock comes from the GPS) are taken without
    // effect, as a Meshtastic node takes settings for hardware it lacks; only what would change its behaviour is read.
    case 1:                                                  // device
        while (pbNext(&r, &f)) {
            if (f.field == 1 && f.wireType == PB_VARINT) a->role = (uint32_t)f.v;
            else if (f.field == 6 && f.wireType == PB_VARINT) a->rebroadcast = (uint32_t)f.v;   // (1.44)
            else if (f.field == 7 && f.wireType == PB_VARINT) a->niSecs = (uint32_t)f.v;
        }
        break;
    case 2:                                                  // position
        while (pbNext(&r, &f)) {
            if (f.wireType != PB_VARINT) continue;
            if (f.field == 1) a->posSecs = (uint32_t)f.v;
            else if (f.field == 2) a->posSmart = f.v != 0;   // (1.46)
            else if (f.field == 3) a->posFixed = f.v != 0;
            else if (f.field == 10) a->smartM = (uint32_t)f.v;
            else if (f.field == 11) a->smartS = (uint32_t)f.v;
        }
        break;
    case 6:                                                  // lora
        while (pbNext(&r, &f)) {
            if (f.wireType == PB_VARINT) {
                if (f.field == 1) a->usePreset = f.v != 0;
                else if (f.field == 2) a->preset = (uint32_t)f.v;
                else if (f.field == 7) a->region = (uint32_t)f.v;
                else if (f.field == 8) a->hopLimit = (uint32_t)f.v;
                else if (f.field == 9) a->txEnabled = f.v != 0;
                else if (f.field == 11) a->channelNum = (uint32_t)f.v;
                else if (f.field == 5) a->codingRate = (uint32_t)f.v;   // (1.45.1: see the LoRa page below)
                else if (f.field == 105) a->okToMqtt = f.v != 0;
                else if (f.field == 10) a->txPower = (int32_t)f.v;   // (1.46)
                else if (f.field == 12) a->dutyOverride = f.v != 0;
                else if (f.field == 13) a->rxBoost = f.v != 0;
                else if (f.field == 104) a->ignoreMqtt = f.v != 0;
                // the rest: bandwidth, spreading (unused with a preset), the fan: not taken, not refused (the app sends
                // back what it was told)
            } else if (f.wireType == PB_I32) {
                if ((f.field == 6 || f.field == 14) && f.v != 0) a->other++;   // a frequency offset / override
            } else if (f.wireType != PB_LEN) a->other++;
        }
        break;
    case 5:                                                  // (1.46) display: the units
        while (pbNext(&r, &f)) if (f.field == 6 && f.wireType == PB_VARINT) a->units = (uint32_t)f.v;
        break;
    case 7:                                                  // bluetooth (a fixed PIN given with random mode: not used)
        a->btEnabled = false;
        while (pbNext(&r, &f)) {
            if (f.field == 1 && f.wireType == PB_VARINT) a->btEnabled = f.v != 0;
            else if (f.field == 2 && f.wireType == PB_VARINT) a->btMode = (uint32_t)f.v;
            else if (f.field == 3 && f.wireType == PB_VARINT) a->btPin = (uint32_t)f.v;   // (1.46)
        }
        break;
    case 8:                                                  // security
        while (pbNext(&r, &f)) {
            if (f.field == 2 && f.wireType == PB_LEN) {
                a->keyLen = f.len;
                if (f.len == 32) memcpy(a->key, f.data, 32);
            } else if (f.field == 1 && f.wireType == PB_LEN) {}   // the public key: follows from the private one
            else if (f.field == 3 && f.wireType == PB_LEN && f.len > 0) a->other++;   // an admin key: admin over the air
            else if (f.field == 4 && f.wireType == PB_VARINT && f.v != 0) a->other++;   // managed
            else if (f.field == 9 && f.wireType == PB_VARINT) a->sigPolicy = (uint32_t)f.v;   // (1.45) signing policy
            else if (f.wireType != PB_VARINT && f.wireType != PB_LEN) a->other++;
        }
        break;
    case 9: break;                                           // session key: nothing in it
    default: countOther(sec, secLen, &bad); break;           // power, network, display, device UI: taken without effect
    }
    return !r.bad && !bad;
}

bool mtpAdminDecode(const uint8_t* in, int len, MtAdmin* a) {
    memset(a, 0, sizeof(*a));
    PbR r;
    PbField f;
    pbReader(&r, in, len);
    while (pbNext(&r, &f)) {
        if (f.field == 101) continue;                        // session_passkey: not needed from the connected app
        a->variants++;
        const bool vi = f.wireType == PB_VARINT, ln = f.wireType == PB_LEN;
        a->kind = MTA_OTHER;
        switch (f.field) {
        case 1: if (vi) { a->kind = MTA_GET_CHANNEL; a->value = (uint32_t)f.v; } break;
        case 3: if (vi) a->kind = MTA_GET_OWNER; break;
        case 5: if (vi) { a->kind = MTA_GET_CONFIG; a->value = (uint32_t)f.v; } break;
        case 7: if (vi) { a->kind = MTA_GET_MODULE; a->value = (uint32_t)f.v; } break;
        case 12: if (vi) a->kind = MTA_GET_METADATA; break;
        case 32:
            if (ln) {
                a->kind = MTA_SET_OWNER;
                if (!mtUserDecode(f.data, f.len, &a->user)) return false;
                PbR s2;                                      // (the reader cuts names to fit: the length as sent)
                PbField g;
                pbReader(&s2, f.data, f.len);
                while (pbNext(&s2, &g)) if (g.field == 3 && g.wireType == PB_LEN && g.len > 4) a->shortTooLong = true;
            }
            break;
        case 33:
            if (ln) {
                a->kind = MTA_SET_CHANNEL;
                a->moduleLen = f.len;
                a->chanLen = f.len <= (int)sizeof(a->chan) ? f.len : -1;
                if (a->chanLen > 0) memcpy(a->chan, f.data, (size_t)f.len);
            }
            break;
        case 34: if (ln) { a->kind = MTA_SET_CONFIG; if (!readConfig(f.data, f.len, a)) return false; } break;
        case 35:
            if (ln) {                                        // ModuleConfig: one section; empty = the module stays off
                a->kind = MTA_SET_MODULE;
                PbR s2;
                PbField g;
                pbReader(&s2, f.data, f.len);
                while (pbNext(&s2, &g)) {
                    if (g.wireType != PB_LEN) return false;
                    bool bad = false;
                    a->section = g.field;
                    if (g.field == 1) { if (!readMqttPage(g.data, g.len, a)) return false; continue; }   // (1.46)
                    if (g.field == 10) { if (!readNeighPage(g.data, g.len, a)) return false; continue; }
                    a->moduleLen += g.field == 6 ? readTelemetryPage(g.data, g.len, a, &bad) : countOther(g.data, g.len, &bad, g.field == 7 ? 9 : 0);   // (1.46: canned messages' "enabled" may be set)
                    if (bad) return false;
                }
                if (s2.bad) return false;
            }
            break;
        case 38: if (vi) { a->kind = MTA_REMOVE_NODE; a->value = (uint32_t)f.v; } break;
        case 39: case 40: if (vi) { a->kind = MTA_NODE_FLAG; a->value = (uint32_t)f.v; a->flag = MT_NF_FAVORITE; a->flagOn = f.field == 39; } break;   // (1.46)
        case 47: case 48: if (vi) { a->kind = MTA_NODE_FLAG; a->value = (uint32_t)f.v; a->flag = MT_NF_IGNORED; a->flagOn = f.field == 47; } break;
        case 10: if (vi) a->kind = MTA_GET_CANNED; break;   // (1.46)
        case 36:
            if (ln) {
                a->kind = MTA_SET_CANNED;
                const int k = f.len > 201 ? 201 : f.len;     // (more than 200: refused)
                memcpy(a->text, f.data, (size_t)k);
                a->text[k] = 0;
            }
            break;
        case 16: if (vi) a->kind = MTA_GET_CONN; break;
        case 41: if (ln) { a->kind = MTA_FIX_PLACE; if (!mtPositionDecode(f.data, f.len, &a->place)) return false; } break;
        case 42: if (vi) a->kind = MTA_UNFIX_PLACE; break;
        case 49: if (vi) { a->kind = MTA_MUTE_TOGGLE; a->value = (uint32_t)f.v; } break;
        case 97: if (vi) { a->kind = MTA_REBOOT; a->seconds = (int32_t)f.v; } break;                 // (1.46) reboot_seconds
        case 98: if (vi) { a->kind = MTA_SHUTDOWN; a->seconds = (int32_t)f.v; } break;               // (1.46) shutdown_seconds
        case 100: if (vi) { a->kind = MTA_CLEAR_NODES; a->value = f.v != 0; } break;                 // (1.46) nodedb_reset: favourites kept
        case 43: if (f.wireType == PB_I32) { a->kind = MTA_SET_TIME; a->value = (uint32_t)f.v; } break;
        case 64: if (vi) a->kind = MTA_BEGIN_EDIT; break;
        case 65: if (vi) a->kind = MTA_COMMIT_EDIT; break;
        case 66:
            if (ln) {                                        // SharedContact: node_num (1), user (2)
                a->kind = MTA_ADD_CONTACT;
                PbR s2;
                PbField g;
                pbReader(&s2, f.data, f.len);
                while (pbNext(&s2, &g)) {
                    if (g.field == 1 && g.wireType == PB_VARINT) a->contactNum = (uint32_t)g.v;
                    else if (g.field == 2 && g.wireType == PB_LEN && !mtUserDecode(g.data, g.len, &a->user)) return false;
                }
                if (s2.bad) return false;
            }
            break;
        case 21: case 95: case 102: a->kind = MTA_FIRMWARE; break;   // enter_dfu_mode_request, reboot_ota_seconds (1.45.1), ota_request
        case 94: case 96: case 99: a->kind = MTA_SYSTEM; break;   // factory resets, the simulator's exit
        default: break;
        }
    }
    return !r.bad;
}

// The session passkey given with every answer (8 random bytes, a new one after 150 s, as Meshtastic's admin module).
static void passkeyFor(MtPhone* p, MtMesh* m, uint32_t nowMs) {
    if (p->hasPasskey && nowMs - p->passkeyMs <= 150000) return;
    for (int i = 0; i < 8; i += 4) {
        const uint32_t v = mtmRandom(m);
        memcpy(p->passkey + i, &v, 4);
    }
    p->passkeyMs = nowMs;
    p->hasPasskey = true;
}

static void writeConfig(PbW* w, int section, const MtPhone* p, const MtMesh* m);
static void writeChannel(PbW* w, int index, const MtMesh* m);
static void writeMetadata(PbW* w, const MtMesh* m);

// The answer to a get_* request: an AdminMessage *_response, from this device to itself, request_id = the request.
static bool answer(MtPhone* p, MtMesh* m, uint32_t reqId, const MtAdmin* a, uint32_t nowMs, uint32_t unixNow) {
    MtPhonePacket k;
    memset(&k, 0, sizeof(k));
    k.from = m->myNum;
    k.to = m->myNum;
    k.id = mtmRandom(m) | 1u;
    k.rxTime = unixNow;
    k.d.portnum = MT_PORT_ADMIN;
    k.d.requestId = reqId;
    PbW w;
    pbInit(&w, k.d.payload, sizeof(k.d.payload));
    switch (a->kind) {
    case MTA_GET_OWNER: {
        uint8_t tmp[120];                                    // (1.47.1: a 39-letter name and the mark: 99)
        const int n = mtUserEncode(&m->me, tmp, sizeof(tmp));
        if (n <= 0) return false;
        pbBytes(&w, 4, tmp, n, true);
        break;
    }
    case MTA_GET_CONFIG: {
        if (a->value > 9) return false;                      // ConfigType DEVICE_CONFIG (0) .. DEVICEUI_CONFIG (9)
        const int s = pbBegin(&w, 6);
        writeConfig(&w, (int)a->value + 1, p, m);
        pbEnd(&w, s);
        break;
    }
    case MTA_GET_MODULE: {
        if (a->value > 30) return false;
        const int s = pbBegin(&w, 8);                        // every module: off (its section empty); (1.43) telemetry
        writeModule(&w, (int)a->value + 1, m);
        pbEnd(&w, s);
        break;
    }
    case MTA_GET_CHANNEL: {
        if (a->value < 1 || a->value > (uint32_t)CHANNELS) return false;   // index + 1
        const int s = pbBegin(&w, 2);
        writeChannel(&w, (int)a->value - 1, m);
        pbEnd(&w, s);
        break;
    }
    case MTA_GET_CONN: {                                     // (1.46) connections: Bluetooth, the only one here
        const int s = pbBegin(&w, 17), b = pbBegin(&w, 3);
        pbU32(&w, 1, m->app.pin);
        pbBool(&w, 3, true);
        pbEnd(&w, b);
        pbEnd(&w, s);
        break;
    }
    case MTA_GET_CANNED: pbStr(&w, 11, p->canned); break;    // (1.46)
    case MTA_GET_METADATA: {
        const int s = pbBegin(&w, 13);
        writeMetadata(&w, m);
        pbEnd(&w, s);
        break;
    }
    default: return false;
    }
    passkeyFor(p, m, nowMs);
    pbBytes(&w, 101, p->passkey, 8, true);
    if (!w.ok) return false;
    k.d.len = w.n;
    mtmPhonePush(m, &k);
    return true;
}

static MtpIn adminRefuse(MtPhone* p, MtMesh* m, uint32_t id, bool ack, uint32_t err, const char* why, uint32_t unixNow) {
    snprintf(p->refusal, sizeof(p->refusal), "%s", why);
    if (ack) mtmPhoneRouting(m, id, err, unixNow);
    queueStatus(p, 0, id);
    return MTPI_ADMIN_REFUSED;
}

static MtpIn adminOk(MtPhone* p, MtMesh* m, uint32_t id, bool ack, MtpIn res, uint32_t unixNow) {
    p->refusal[0] = 0;
    if (ack) mtmPhoneRouting(m, id, MT_ROUTING_PORT_ERR_NONE, unixNow);
    queueStatus(p, 0, id);
    return res;
}

static const uint32_t ERR_NOT_AUTHORIZED = 33;

static MtpIn admin(MtPhone* p, MtMesh* m, uint32_t id, bool ack, const MtData* d, uint32_t nowMs, uint32_t unixNow) {
    static MtAdmin a;                                        // (off the loop's stack: about 230 bytes)
    if (!mtpAdminDecode(d->payload, d->len, &a) || a.variants != 1)
        return adminRefuse(p, m, id, ack, MT_ROUTING_ERR_BAD_REQUEST, "settings not readable", unixNow);
    switch (a.kind) {
    case MTA_GET_OWNER: case MTA_GET_CONFIG: case MTA_GET_MODULE: case MTA_GET_CHANNEL: case MTA_GET_METADATA: case MTA_GET_CANNED: case MTA_GET_CONN:
        if (!answer(p, m, id, &a, nowMs, unixNow)) return adminRefuse(p, m, id, ack, MT_ROUTING_ERR_BAD_REQUEST, "no such setting", unixNow);
        return adminOk(p, m, id, ack, MTPI_ADMIN_ANSWERED, unixNow);
    case MTA_SET_OWNER: {
        // As Meshtastic's handleSetOwner: only the names given change (an empty one keeps the old), a long name is cut
        // to 39 characters. Names here are plain ASCII (the screen's font): others are refused, not changed silently.
        if (a.user.licensed) return adminRefuse(p, m, id, ack, MT_ROUTING_ERR_BAD_REQUEST, "licensed (ham) mode: not on this device", unixNow);
        char ln[40], sn[5];
        snprintf(ln, sizeof(ln), "%s", a.user.longName[0] ? a.user.longName : m->me.longName);
        snprintf(sn, sizeof(sn), "%s", a.user.shortName[0] ? a.user.shortName : m->me.shortName);
        if (!mtNameOk(ln) || !mtShortOk(sn) || a.shortTooLong)
            return adminRefuse(p, m, id, ack, MT_ROUTING_ERR_BAD_REQUEST, "names: plain letters, digits, signs", unixNow);
        if (strcmp(ln, m->me.longName) || strcmp(sn, m->me.shortName)) {
            snprintf(m->me.longName, sizeof(m->me.longName), "%s", ln);
            snprintf(m->me.shortName, sizeof(m->me.shortName), "%s", sn);
            m->nodeinfoDueMs = nowMs + 5000;                 // the new name card goes out (as a rename on the keyboard)
            p->ownerChanged = true;
        }
        if (a.user.hasUnmsg && a.user.unmsg != m->app.unmessageable) {   // (1.46)
            m->app.unmessageable = m->me.unmsg = a.user.unmsg;
            m->nodeinfoDueMs = nowMs + 5000;
            p->appChanged = true;
        }
        return adminOk(p, m, id, ack, MTPI_SETTINGS, unixNow);
    }
    case MTA_SET_CONFIG:
        if (a.other) return adminRefuse(p, m, id, ack, MT_ROUTING_ERR_BAD_REQUEST,
                                        a.section == 8 ? "admin key, managed: not here" : "a frequency of its own: not here", unixNow);
        switch (a.section) {
        case 1:
            // (1.44) role CLIENT adds airtime: switched on and off on the Cardputer only; the page saved as it is, is taken.
            // The rebroadcast mode means something only while passing packets on (CLIENT_MUTE passes nothing on).
            if (a.role != (m->relayOn ? MT_ROLE_CLIENT : MT_ROLE_CLIENT_MUTE) ||
                (m->relayOn && a.rebroadcast != MT_REBROADCAST_LOCAL_ONLY))
                return adminRefuse(p, m, id, ack, MT_ROUTING_ERR_BAD_REQUEST, "role: set on the Cardputer", unixNow);
            if (a.niSecs && a.niSecs < MT_NODEINFO_MIN_S) return adminRefuse(p, m, id, ack, MT_ROUTING_ERR_BAD_REQUEST, "name card: every hour at most", unixNow);
            m->nodeinfoEveryMs = a.niSecs ? (a.niSecs > 86400u * 7 ? 86400u * 7 : a.niSecs) * 1000u : MT_NODEINFO_EVERY_MS;
            p->settingsChanged = true;
            return adminOk(p, m, id, ack, MTPI_SETTINGS, unixNow);
        case 2:
            if (a.posSecs && a.posSecs < MT_POS_MIN_S) return adminRefuse(p, m, id, ack, MT_ROUTING_ERR_BAD_REQUEST, "position: every 5 minutes at most", unixNow);
            // (1.46) smart: as set (0 left out: the usual 100 m, 30 s). Fixed: switched on, the place now is the place.
            if (a.smartS && a.smartS < MT_SMART_S) return adminRefuse(p, m, id, ack, MT_ROUTING_ERR_BAD_REQUEST, "smart position: 30 s apart at least", unixNow);
            if (a.posFixed && !m->app.fixedPos && !(m->shareFix && m->hasFix))
                return adminRefuse(p, m, id, ack, MT_ROUTING_ERR_BAD_REQUEST, "fixed position: no place known yet", unixNow);
            if (a.posFixed && !m->app.fixedPos) { m->app.latI = m->fixLatI; m->app.lonI = m->fixLonI; m->app.alt = m->fixAlt; }
            m->app.fixedPos = a.posFixed;
            m->app.smart = a.posSmart;
            m->app.smartM = (uint16_t)(!a.smartM ? MT_SMART_M : a.smartM > 65535 ? 65535 : a.smartM);
            m->app.smartS = (uint16_t)(!a.smartS ? MT_SMART_S : a.smartS > 65535 ? 65535 : a.smartS);
            p->appChanged = true;
            m->posEveryMs = a.posSecs ? (a.posSecs > 86400u ? 86400u : a.posSecs) * 1000u : MT_POS_EVERY_MS;
            p->settingsChanged = true;
            return adminOk(p, m, id, ack, MTPI_SETTINGS, unixNow);
        case 6:
        {
            // (1.42) the region only from the Cardputer's own keys (never from the app); a preset and a slot are taken
            if (a.region != m->region) return adminRefuse(p, m, id, ack, MT_ROUTING_ERR_BAD_REQUEST, "region: set on the Cardputer", unixNow);
            if (!a.usePreset) return adminRefuse(p, m, id, ack, MT_ROUTING_ERR_BAD_REQUEST, "a preset only (no custom radio)", unixNow);
            if (!mtPresetOffered(a.preset)) return adminRefuse(p, m, id, ack, MT_ROUTING_ERR_BAD_REQUEST, "preset: not one offered here", unixNow);
            MtRadioPlan plan;
            if (!mtRadioPlan(m->region, a.preset, 0, mtChName(&m->chans, 0, mtPresetName(a.preset)), 22, &plan) || plan.fellBack)
                return adminRefuse(p, m, id, ack, MT_ROUTING_ERR_BAD_REQUEST, "preset: too wide for the region", unixNow);
            if (a.channelNum > plan.slots) return adminRefuse(p, m, id, ack, MT_ROUTING_ERR_BAD_REQUEST, "slot: past the band's end", unixNow);
            // (1.45.1) firmware 2.7.18 on raises the coding rate above the preset's when asked, and the apps offer it to
            // a node that reports 2.7.18 or later: here only the preset's own rate is used, so another one is refused
            if (a.codingRate && (int)a.codingRate != plan.cr)
                return adminRefuse(p, m, id, ack, MT_ROUTING_ERR_BAD_REQUEST, "coding rate: the preset's own only", unixNow);
            if (!a.txEnabled) return adminRefuse(p, m, id, ack, MT_ROUTING_ERR_BAD_REQUEST, "sending off: switch Meshtastic off", unixNow);
            if (a.hopLimit > 7) return adminRefuse(p, m, id, ack, MT_ROUTING_ERR_BAD_REQUEST, "hop limit: 1 to 7", unixNow);
            if (a.dutyOverride) return adminRefuse(p, m, id, ack, MT_ROUTING_ERR_BAD_REQUEST, "duty cycle: the region's rule is kept", unixNow);
            // (1.46) the power (0: the most allowed; as told: unchanged), the receiver's gain, packets from MQTT
            if (a.txPower < 0 || a.txPower > 30) return adminRefuse(p, m, id, ack, MT_ROUTING_ERR_BAD_REQUEST, "power: 1 to 30 dBm, or 0", unixNow);
            if (a.txPower != p->txPowerDbm) m->app.txPower = (uint8_t)a.txPower;
            m->app.rxBoost = a.rxBoost;
            m->app.ignoreMqtt = a.ignoreMqtt;
            p->appChanged = true;
            m->hops = (uint8_t)(a.hopLimit ? a.hopLimit : MT_HOPS);
            m->okToMqtt = a.okToMqtt;
            if (a.preset != m->preset || a.channelNum != m->channelNum) {
                p->radioDue = true;
                p->newPreset = a.preset;
                p->newChannelNum = a.channelNum;
            }
            p->settingsChanged = true;
            return adminOk(p, m, id, ack, MTPI_SETTINGS, unixNow);
        }
        case 7:
            if (!a.btEnabled) return adminRefuse(p, m, id, ack, MT_ROUTING_ERR_BAD_REQUEST, "Bluetooth off: in setup here", unixNow);
            if (a.btMode > 1) return adminRefuse(p, m, id, ack, MT_ROUTING_ERR_BAD_REQUEST, "Bluetooth: never without a PIN", unixNow);
            if (a.btMode == 1 && (a.btPin < 100000 || a.btPin > 999999)) return adminRefuse(p, m, id, ack, MT_ROUTING_ERR_BAD_REQUEST, "Bluetooth: a PIN of 6 digits", unixNow);
            if (m->app.pin == (a.btMode == 1 ? a.btPin : 0)) return adminOk(p, m, id, ack, MTPI_ADMIN_ANSWERED, unixNow);
            m->app.pin = a.btMode == 1 ? a.btPin : 0;        // (1.46)
            p->appChanged = true;
            return adminOk(p, m, id, ack, MTPI_SETTINGS, unixNow);
        case 5:                                              // (1.46) the screens' units (the clock stays a 12-hour one)
            if (m->metric == (a.units == 0)) return adminOk(p, m, id, ack, MTPI_ADMIN_ANSWERED, unixNow);
            m->metric = a.units == 0;
            p->appChanged = true;
            return adminOk(p, m, id, ack, MTPI_SETTINGS, unixNow);
        case 8: {
            // (1.45) signing adds airtime: switched on and off on the Cardputer only (Balanced when on, Compatible when off).
            // 0 (Compatible) is also what an app that does not know the field sends (proto3 leaves 0 out): read as "no
            // change", so such an app can still save this page (a new private key) while signing is on. Any other value
            // that is not the setting here is refused.
            if (a.sigPolicy != 0 && a.sigPolicy != (m->signOn ? MT_SIG_POLICY_BALANCED : 0u))
                return adminRefuse(p, m, id, ack, MT_ROUTING_ERR_BAD_REQUEST, "signing: set on the Cardputer", unixNow);
            if (a.keyLen == 0) return adminOk(p, m, id, ack, MTPI_KEY_SAME, unixNow);   // no key: the pair is kept (a Meshtastic node would make a new one)
            uint8_t any = 0;
            for (int i = 0; i < 32 && a.keyLen == 32; i++) any |= a.key[i];
            if (a.keyLen != 32 || !any) return adminRefuse(p, m, id, ack, MT_ROUTING_ERR_BAD_REQUEST, "private key: 32 bytes", unixNow);
            if (m->pkiOn && memcmp(a.key, m->priv, 32) == 0) return adminOk(p, m, id, ack, MTPI_KEY_SAME, unixNow);
            memcpy(p->newKey, a.key, 32);
            memset(a.key, 0, sizeof(a.key));
            p->keyDue = true;
            return adminOk(p, m, id, ack, MTPI_KEY, unixNow);
        }
        default: return adminOk(p, m, id, ack, MTPI_ADMIN_ANSWERED, unixNow);   // an empty section: nothing changes
        }
    case MTA_SET_MODULE:
        if (a.moduleLen) return adminRefuse(p, m, id, ack, MT_ROUTING_ERR_BAD_REQUEST, "modules: off on this device", unixNow);
        if (a.mqttSec) {                                     // (1.46) through the phone, encrypted, no map report
            const char* no = a.mqttBad ? "MQTT: a text too long or not plain" : a.mqtt.on && !a.mqttProxy ? "MQTT: only through the phone" :
                             a.mqtt.on && !a.mqttEncrypted ? "MQTT: encrypted only" : a.mqttMap ? "MQTT: no map report here" : nullptr;
            if (no) return adminRefuse(p, m, id, ack, MT_ROUTING_ERR_BAD_REQUEST, no, unixNow);
            char usual[32];                                  // the usual root is kept as "not set": it follows the region
            mtmMqttRoot(m, usual, sizeof(usual), true);
            if (!strcmp(a.mqtt.root, usual) || !strcmp(a.mqtt.root, "msh")) memset(a.mqtt.root, 0, sizeof(a.mqtt.root));
            if (!memcmp(&a.mqtt, &m->mqtt, sizeof(a.mqtt))) return adminOk(p, m, id, ack, MTPI_ADMIN_ANSWERED, unixNow);
            mtmMqttSet(m, &a.mqtt);
            p->mqttChanged = true;
            return adminOk(p, m, id, ack, MTPI_SETTINGS, unixNow);
        }
        if (a.neighSec) {                                    // (1.46) less than 4 hours: the usual 6, as Meshtastic
            m->app.neigh = a.neigh;
            m->app.neighAir = a.neighAir;
            m->app.neighS = a.neighS < MT_NEIGH_MIN_S || a.neighS == MT_NEIGH_S ? 0 : a.neighS;
            m->neighDueMs = nowMs + 60000;
            p->appChanged = true;
            return adminOk(p, m, id, ack, MTPI_SETTINGS, unixNow);
        }
        if (a.teleSec) {                                     // (1.43) the telemetry page saved as it is: taken; a change is not
            const uint32_t every = m->teleEveryMs / 1000u;
            const bool same = a.teleDevOn == m->teleDev && a.teleEnvOn == m->teleEnv && (!a.teleEvery || a.teleEvery == every) &&
                              (!a.teleEnvEvery || a.teleEnvEvery == every);
            if (!same) return adminRefuse(p, m, id, ack, MT_ROUTING_ERR_BAD_REQUEST, "telemetry: set on the Cardputer", unixNow);
        }
        return adminOk(p, m, id, ack, MTPI_ADMIN_ANSWERED, unixNow);
    case MTA_SET_CHANNEL: {
        // (1.42) a channel from the app (its channel page, or a link or QR code it scanned): index 0 is the primary,
        // 1..7 secondary or off; a name that fits; a key of 0, 1, 16 or 32 bytes
        MtChannel ch;
        int idx = 0;
        if (a.chanLen <= 0 || !mtChannelDecode(a.chan, a.chanLen, &idx, &ch))
            return adminRefuse(p, m, id, ack, MT_ROUTING_ERR_BAD_REQUEST, "channel: not readable", unixNow);
        if ((idx == 0) != (ch.role == MT_CH_PRIMARY) && !(idx > 0 && ch.role == MT_CH_OFF))
            return adminRefuse(p, m, id, ack, MT_ROUTING_ERR_BAD_REQUEST, "channel: the primary is channel 0", unixNow);
        if (ch.role != MT_CH_OFF && !mtChNameOk(ch.name, idx == 0))
            return adminRefuse(p, m, id, ack, MT_ROUTING_ERR_BAD_REQUEST, "channel: name (1 to 11, no commas)", unixNow);
        if (ch.pskLen != 0 && ch.pskLen != 1 && ch.pskLen != 16 && ch.pskLen != 32)
            return adminRefuse(p, m, id, ack, MT_ROUTING_ERR_BAD_REQUEST, "channel: key of 16 or 32 bytes", unixNow);
        MtChannels c = m->chans;
        if (ch.role == MT_CH_OFF) memset(&c.ch[idx], 0, sizeof(c.ch[idx]));
        else c.ch[idx] = ch;
        mtmSetChannels(m, &c, m->presetName);
        p->channelsChanged = true;
        return adminOk(p, m, id, ack, MTPI_SETTINGS, unixNow);
    }
    case MTA_SET_TIME:                                       // (1.46) the phone's clock: for the caller (it may have a better one)
        p->clockUnix = a.value;
        p->clockMs = nowMs;
        return adminOk(p, m, id, ack, MTPI_ADMIN_ANSWERED, unixNow);
    case MTA_NODE_FLAG:                                      // (1.46) a node not in the list: nothing to mark, as Meshtastic
        mtmNodeFlag(m, a.value, a.flag, a.flagOn);
        return adminOk(p, m, id, ack, MTPI_NODES, unixNow);
    case MTA_MUTE_TOGGLE: {
        const MtNodeRec* r = mtmNode(m, a.value);
        if (r) mtmNodeFlag(m, a.value, MT_NF_MUTED, !(r->flags & MT_NF_MUTED));
        return adminOk(p, m, id, ack, MTPI_NODES, unixNow);
    }
    case MTA_CLEAR_NODES:
        mtmClearNodes(m, a.value != 0);
        p->nodesCleared = true;
        return adminOk(p, m, id, ack, MTPI_NODES, unixNow);
    case MTA_FIX_PLACE:                                      // (1.46) told from now on instead of the GPS's; only while sharing
        if (!a.place.hasLat || !a.place.hasLon || a.place.latI < -900000000 || a.place.latI > 900000000 || a.place.lonI < -1800000000 ||
            a.place.lonI > 1800000000) return adminRefuse(p, m, id, ack, MT_ROUTING_ERR_BAD_REQUEST, "fixed position: not a place", unixNow);
        m->app.fixedPos = true;
        m->app.latI = a.place.latI;
        m->app.lonI = a.place.lonI;
        m->app.alt = a.place.hasAlt && a.place.alt > -1000000 && a.place.alt < 1000000 ? a.place.alt : 0;
        p->appChanged = true;
        return adminOk(p, m, id, ack, MTPI_SETTINGS, unixNow);
    case MTA_UNFIX_PLACE:
        m->app.fixedPos = false;
        m->app.latI = m->app.lonI = m->app.alt = 0;
        p->appChanged = true;
        return adminOk(p, m, id, ack, MTPI_SETTINGS, unixNow);
    case MTA_SET_CANNED: {                                   // (1.46) the quick messages 2 to 9: up to 8, as they can be typed here
        int k = 0, len = 0;
        char one[QUICK_MAX + 1];
        bool ok = strlen(a.text) <= 200;
        for (const char* c = a.text; ok; c++) {
            if (*c != '|' && *c) { if (len < QUICK_MAX) one[len] = *c; ok = ++len <= QUICK_MAX; continue; }
            if (ok) { one[len] = 0; ok = quickTextOk(one); }
            k++;
            len = 0;
            if (!*c) break;
        }
        if (!ok || k > QUICK_N - 1) return adminRefuse(p, m, id, ack, MT_ROUTING_ERR_BAD_REQUEST, "quick messages: 8 of 40 plain letters", unixNow);
        snprintf(p->canned, sizeof(p->canned), "%s", a.text);
        p->cannedDue = true;
        return adminOk(p, m, id, ack, MTPI_SETTINGS, unixNow);
    }
    case MTA_REBOOT: case MTA_SHUTDOWN:                      // in so many seconds; below 0: called off
        p->powerDue = a.seconds < 0 ? 0 : a.kind == MTA_REBOOT ? 1 : 2;
        p->powerAtMs = nowMs + (uint32_t)(a.seconds < 2 ? 2 : a.seconds > 86400 ? 86400 : a.seconds) * 1000u;   // (2 s at least: the answer goes first)
        return adminOk(p, m, id, ack, MTPI_POWER, unixNow);
    case MTA_BEGIN_EDIT: case MTA_COMMIT_EDIT:
        return adminOk(p, m, id, ack, MTPI_ADMIN_ANSWERED, unixNow);
    case MTA_REMOVE_NODE:
        if (mtmRemoveNode(m, a.value)) p->removedNode = a.value;
        return adminOk(p, m, id, ack, MTPI_SETTINGS, unixNow);
    case MTA_ADD_CONTACT:
        if (a.user.publicKeyLen != 32 || !mtmAddContact(m, a.contactNum, &a.user, nowMs))
            return adminRefuse(p, m, id, ack, MT_ROUTING_ERR_BAD_REQUEST, "contact: not taken (key)", unixNow);
        mtmNodeFlag(m, a.contactNum, MT_NF_FAVORITE, true);   // (1.46) as Meshtastic: kept when the list is full
        return adminOk(p, m, id, ack, MTPI_SETTINGS, unixNow);
    case MTA_FIRMWARE:
        return adminRefuse(p, m, id, ack, ERR_NOT_AUTHORIZED, "firmware updates: never from the app", unixNow);
    case MTA_SYSTEM:
        return adminRefuse(p, m, id, ack, ERR_NOT_AUTHORIZED, "factory reset: not from the app", unixNow);
    default:
        return adminRefuse(p, m, id, ack, ERR_NOT_AUTHORIZED, "not on this device", unixNow);
    }
}

MtpIn mtpToRadio(MtPhone* p, MtMesh* m, const uint8_t* in, int len, uint32_t nowMs, uint32_t unixNow) {
    PbR r;
    PbField f;
    pbReader(&r, in, len);
    MtpIn res = MTPI_NOTHING;
    while (pbNext(&r, &f)) {
        if (f.field == 3 && f.wireType == PB_VARINT) {                 // want_config_id
            p->nonce = (uint32_t)f.v;
            p->state = p->nonce == MTP_NONCE_ONLY_NODES ? MTPS_OWN_NODE : MTPS_MY_INFO;
            p->idx = 0;
            p->configsSent++;
            mtmPhoneOn(m, true);
            res = MTPI_CONFIG;
        } else if (f.field == 4 && f.wireType == PB_VARINT) {          // disconnect
            mtpDisconnect(p, m);
            res = MTPI_DISCONNECT;
        } else if (f.field == 7 && f.wireType == PB_LEN) {             // heartbeat
            // (1.45.1) answered with the queue status, as Meshtastic 2.7.4 on does: the iOS app, seeing 2.7.4 or later,
            // drops the link when nothing comes back within 5 s. (A nonce of 1 asks Meshtastic to send its name card
            // at once: not done here, it would add airtime; the apps send a random nonce of 2 or more.)
            queueStatus(p, 0, 0);
            res = MTPI_HEARTBEAT;
        } else if (f.field == 6 && f.wireType == PB_LEN) {             // (1.46) a packet from the MQTT server
            m->mqttRx = MTR_NOT_OURS;
            if (p->state == MTPS_PACKETS) mtmMqttDown(m, f.data, f.len, nowMs, unixNow);
            res = MTPI_MQTT;
        } else if (f.field == 1 && f.wireType == PB_LEN) {             // packet
            uint32_t to, id, ch;
            bool ack, hasData, pki, hasKey;
            uint8_t hops, key[32];
            MtData d;
            if (!readPacket(f.data, f.len, &to, &id, &ch, &ack, &hops, &d, &hasData, &pki, key, &hasKey)) return MTPI_BAD;
            if (!hasData) { mtmPhoneRouting(m, id, MT_ROUTING_ERR_BAD_REQUEST, unixNow); queueStatus(p, 0, id); return MTPI_REFUSED; }
            if (!mtmChannelOn(m, (int)ch)) { mtmPhoneRouting(m, id, MT_ROUTING_ERR_NO_CHANNEL, unixNow); queueStatus(p, 0, id); return MTPI_REFUSED; }
            // (1.41) settings for this device, from the connected app (1.40: only its private key)
            if (to == m->myNum && d.portnum == MT_PORT_ADMIN && mtpConnected(p)) return admin(p, m, id, ack, &d, nowMs, unixNow);
            if (to == m->myNum && d.portnum == MT_PORT_TELEMETRY && d.wantResponse && m->hasDevStats) {   // (1.46) its own figures
                mtmPhoneTelemetry(m, &m->devStats, false, nowMs, unixNow, id);
                queueStatus(p, 0, id);
                return MTPI_ADMIN_ANSWERED;
            }
            if (to == m->myNum && d.portnum == MT_PORT_NEIGHBORINFO && d.wantResponse && mtmPhoneNeighbours(m, nowMs, unixNow, id)) {   // (1.46)
                queueStatus(p, 0, id);
                return MTPI_ADMIN_ANSWERED;
            }
            if (to == m->myNum) {                            // anything else to this device: not taken (1.46: said, if asked)
                if (d.wantResponse) mtmPhoneRouting(m, id, MT_ROUTING_ERR_NO_RESPONSE, unixNow);
                queueStatus(p, 0, id);
                return MTPI_REFUSED;
            }
            if (to == 0) to = MT_BROADCAST;
            const MtPhoneSend r = mtmSendFromPhone(m, to, id, ack, hops, &d, nowMs, unixNow, (uint8_t)ch, pki, hasKey ? key : nullptr);
            if (r == MTSEND_NOKEY || r == MTSEND_TOOLARGE) {             // (1.39) private asked and not possible: not sent
                mtmPhoneRouting(m, id, r == MTSEND_NOKEY ? MT_ROUTING_ERR_NO_KEY_FOR_IT : MT_ROUTING_ERR_TOO_LARGE, unixNow);
                queueStatus(p, 0, id);
                return MTPI_REFUSED;
            }
            if (r == MTSEND_PRIVATE) {                                    // a position while sharing is off: not sent
                mtmPhoneRouting(m, id, MT_ROUTING_ERR_BAD_REQUEST, unixNow);
                queueStatus(p, 0, id);
                return MTPI_PRIVATE;
            }
            if (r == MTSEND_FULL) { queueStatus(p, 1, id); return MTPI_REFUSED; }
            queueStatus(p, 0, id);
            res = MTPI_SENT;
        }
    }
    return r.bad ? MTPI_BAD : res;
}

bool mtpHasData(const MtPhone* p, const MtMesh* m) {
    if (p->qsDue) return true;
    if (p->state == MTPS_IDLE) return false;
    if (p->state != MTPS_PACKETS) return true;
    return m->phoneN > 0 || m->mqN > 0 || mtmPhoneBacklog(m) > 0;            // (1.36.1) and texts from before it connected
}

static int nextFrame(MtPhone* p, MtMesh* m, uint8_t* out, int cap, MtPhonePacket* text) {
    PbW w;
    pbInit(&w, out, cap);
    pbU32(&w, FR_ID, ++p->fromRadioId);
    if (p->qsDue) {                                         // the answer to the app's last packet comes first
        const int32_t res = p->qsRes[0];
        const uint32_t id = p->qsId[0];
        p->qsDue--;
        memmove(p->qsRes, p->qsRes + 1, 3 * sizeof(p->qsRes[0]));
        memmove(p->qsId, p->qsId + 1, 3 * sizeof(p->qsId[0]));
        const int s = pbBegin(&w, FR_QUEUE);
        pbI32(&w, 1, res);
        const int fr = mtmTxRoom(m) - MT_TXQ_ACK_ROOM;            // (1.45.2) the places kept for acks are not the app's
        pbU32(&w, 2, (uint32_t)(fr > 0 ? fr : 0));
        pbU32(&w, 3, MT_TXQ - MT_TXQ_ACK_ROOM);
        pbU32(&w, 4, id);
        pbEnd(&w, s);
        return w.ok ? w.n : 0;
    }
    for (;;) {
        switch (p->state) {
        case MTPS_IDLE: return 0;
        case MTPS_MY_INFO: {
            const int s = pbBegin(&w, FR_MY_INFO);
            pbU32(&w, 1, m->myNum);
            pbU32(&w, 8, p->rebootCount);
            pbU32(&w, 11, MTP_MIN_APP);
            {                                                // (1.46) device_id: the same for this device always, made from its number
                char t[32];
                uint8_t h[32];
                const int n = snprintf(t, sizeof(t), "NightGlass device %08lx", (unsigned long)m->myNum);
                sha256((const uint8_t*)t, (size_t)n, h);
                pbBytes(&w, 12, h, 16, true);
            }
            pbStr(&w, 13, "nightglass");
            pbU32(&w, 15, (uint32_t)m->nNodes + 1);
            pbEnd(&w, s);
            p->state = MTPS_OWN_NODE;
            return w.ok ? w.n : 0;
        }
        case MTPS_OWN_NODE: {
            const int s = pbBegin(&w, FR_NODE_INFO);
            writeOwnNode(&w, m);
            pbEnd(&w, s);
            p->state = p->nonce == MTP_NONCE_ONLY_NODES ? MTPS_NODES : MTPS_METADATA;
            p->idx = 0;
            return w.ok ? w.n : 0;
        }
        case MTPS_METADATA: {
            const int s = pbBegin(&w, FR_METADATA);
            writeMetadata(&w, m);
            pbEnd(&w, s);
            p->state = MTPS_CHANNELS;
            p->idx = 0;
            return w.ok ? w.n : 0;
        }
        case MTPS_CHANNELS: {
            const int s = pbBegin(&w, FR_CHANNEL);
            writeChannel(&w, p->idx, m);
            pbEnd(&w, s);
            if (++p->idx >= CHANNELS) { p->state = MTPS_CONFIG; p->idx = 0; }
            return w.ok ? w.n : 0;
        }
        case MTPS_CONFIG: {
            const int s = pbBegin(&w, FR_CONFIG);
            writeConfig(&w, p->idx + 1, p, m);
            pbEnd(&w, s);
            if (++p->idx >= CONFIG_SECTIONS) { p->state = MTPS_MODULES; p->idx = 0; }
            return w.ok ? w.n : 0;
        }
        case MTPS_MODULES: {
            const int s = pbBegin(&w, FR_MODULE);
            writeModule(&w, p->idx + 1, m);                  // each section empty: the module is off (1.43: telemetry)
            pbEnd(&w, s);
            if (++p->idx >= MODULE_SECTIONS) {
                p->state = p->nonce == MTP_NONCE_ONLY_CONFIG ? MTPS_COMPLETE : MTPS_NODES;
                p->idx = 0;
            }
            return w.ok ? w.n : 0;
        }
        case MTPS_NODES:
            while (p->idx < m->nNodes && !m->nodes[p->idx].heard && !m->nodes[p->idx].restored) p->idx++;   // (1.39) a saved key only
            if (p->idx >= m->nNodes) { p->state = MTPS_COMPLETE; continue; }
            {
                const int s = pbBegin(&w, FR_NODE_INFO);
                writeNode(&w, &m->nodes[p->idx++]);
                pbEnd(&w, s);
            }
            return w.ok ? w.n : 0;
        case MTPS_COMPLETE:
            pbU32(&w, FR_COMPLETE, p->nonce, true);
            p->state = MTPS_PACKETS;
            return w.ok ? w.n : 0;
        case MTPS_PACKETS: {
            MtPhonePacket k;
            if (m->phoneN == 0) mtmPhoneFill(m);                         // (1.36.1) the backlog, after anything live
            if (!mtmPhonePop(m, &k)) {
                if (!m->mqN) return 0;                       // (1.46) and for the MQTT server, after what is for the user
                const int s = pbBegin(&w, FR_MQTT);
                if (!mtmMqttPop(m, &w)) return 0;
                pbEnd(&w, s);
                return w.ok ? w.n : 0;
            }
            if (!k.notice && k.d.portnum == MT_PORT_TEXT) { text->from = k.from; text->id = k.id; }
            else if (const uint8_t says = mtmPhoneSays(m, &k)) { text->from = k.from; text->id = k.d.requestId; text->ch = says; }   // (1.47.1)
            if (k.notice) {                                  // (1.45.2) ClientNotification: reply_id, time, level WARNING, message
                const int s = pbBegin(&w, FR_NOTIFICATION);
                if (k.d.requestId) pbU32(&w, 1, k.d.requestId, true);
                pbFixed32(&w, 2, k.rxTime);
                pbU32(&w, 3, 30);
                pbBytes(&w, 4, k.d.payload, k.d.len, true);
                pbEnd(&w, s);
                return w.ok ? w.n : 0;
            }
            const int s = pbBegin(&w, FR_PACKET);
            writePacket(&w, &k, m);
            pbEnd(&w, s);
            return w.ok ? w.n : 0;
        }
        default: p->state = MTPS_IDLE; return 0;
        }
    }
}
int mtpFromRadio(MtPhone* p, MtMesh* m, uint8_t* out, int cap, uint32_t nowMs) {
    (void)nowMs;
    MtPhonePacket text;
    text.from = text.id = 0;
    text.ch = 0;                                             // (1.47.1) not a text: what it said of one (MtChatState)
    const int n = nextFrame(p, m, out, cap, &text);
    if (n <= 0) return n;
    for (int i = 3; i > 0; i--) { p->gaveFrom[i] = p->gaveFrom[i - 1]; p->gaveId[i] = p->gaveId[i - 1]; p->gaveSaid[i] = p->gaveSaid[i - 1]; }
    p->gaveFrom[0] = text.from;
    p->gaveId[0] = text.id;
    p->gaveSaid[0] = text.ch;
    return n;
}
