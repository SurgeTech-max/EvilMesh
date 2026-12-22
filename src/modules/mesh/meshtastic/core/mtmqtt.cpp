// (1.46) MQTT through the phone: see mtmqtt.h.
#include "mtmqtt.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mtradio.h"
#include "pb.h"

void mtmMqttDefaults(MtMqttSet* s) { memset(s, 0, sizeof(*s)); }

bool mtmMqttTextOk(const char* t) {
    const size_t n = strlen(t);
    if (!n) return true;
    if (t[0] == ' ' || t[n - 1] == ' ') return false;
    for (const char* c = t; *c; c++) if (*c < 32 || *c > 126) return false;
    return true;
}

int mtmMqttFormat(const MtMqttSet* s, char* out, int cap) {
    const int n = snprintf(out, (size_t)cap, "ON:%d\nTLS:%d\nADDR:%s\nUSER:%s\nPASS:%s\nROOT:%s\n", s->on ? 1 : 0, s->tls ? 1 : 0, s->address, s->user, s->pass, s->root);
    return n > 0 && n < cap ? n : 0;
}
bool mtmMqttLine(const char* line, MtMqttSet* s) {
    const char* c = strchr(line, ':');
    if (!c) return false;
    const size_t k = (size_t)(c++ - line);
    auto is = [&](const char* key) { return strlen(key) == k && strncmp(line, key, k) == 0; };
    auto text = [&](char* dst, size_t cap) {
        if (strlen(c) >= cap || !mtmMqttTextOk(c)) return false;
        snprintf(dst, cap, "%s", c);
        return true;
    };
    if (is("ADDR")) return text(s->address, sizeof(s->address));
    if (is("USER")) return text(s->user, sizeof(s->user));
    if (is("PASS")) return text(s->pass, sizeof(s->pass));
    if (is("ROOT")) return text(s->root, sizeof(s->root));
    if ((c[0] != '0' && c[0] != '1') || c[1]) return false;
    if (is("ON")) s->on = c[0] == '1';
    else if (is("TLS")) s->tls = c[0] == '1';
    else return false;
    return true;
}

bool mtmMqttSet(MtMesh* m, const MtMqttSet* s) {
    if (s) m->mqtt = *s;
    else m->mqtt.on = false;
    m->mqHead = m->mqN = 0;
    if (m->mqtt.on && !m->mq) m->mq = (MtMqttPkt*)malloc(sizeof(MtMqttPkt) * MT_MQTTQ);
    else if (!m->mqtt.on && m->mq) { free(m->mq); m->mq = nullptr; }
    return !m->mqtt.on || m->mq;
}
void mtmMqttRoot(const MtMesh* m, char* out, int cap, bool usual) {
    const MtRegion* r = mtRegion(m->region);
    if (m->mqtt.root[0] && !usual) snprintf(out, (size_t)cap, "%s", m->mqtt.root);
    else snprintf(out, (size_t)cap, "msh%s%s", r ? "/" : "", r ? r->name : "");
}
bool mtmMqttOn(const MtMesh* m, bool up) {
    if (!m->mqtt.on || !m->mq || !m->phoneOn) return false;
    for (int i = 0; i < MT_CHANNELS; i++) if (m->chOn[i] && (up ? m->chans.ch[i].uplink : m->chans.ch[i].downlink)) return true;
    return false;
}

void mtmMqttUp(MtMesh* m, const uint8_t* f, int n, uint8_t ch, bool pki, float snr, int rssi, uint32_t unixNow) {
    if (n < MT_HEADER || n > MT_FRAME_MAX || !mtmMqttOn(m, true)) return;
    if (!pki && (ch >= MT_CHANNELS || !m->chOn[ch] || !m->chans.ch[ch].uplink)) return;
    if (m->mqN == MT_MQTTQ) {                                // full: the oldest goes
        m->mqHead = (m->mqHead + 1) % MT_MQTTQ;
        m->mqN--;
        m->mqttDropped++;
    }
    auto& q = m->mq[(m->mqHead + m->mqN++) % MT_MQTTQ];
    memcpy(q.f, f, (size_t)n);
    q.len = (uint8_t)n;
    q.ch = ch;
    q.pki = pki;
    q.snr = snr;
    q.rssi = (int16_t)rssi;
    q.unixT = unixNow;
}

bool mtmMqttPop(MtMesh* m, PbW* w) {
    static MtAir a;                                          // (about 260 bytes: off the stack)
    while (m->mqN > 0) {
        const auto& q = m->mq[m->mqHead];
        m->mqHead = (m->mqHead + 1) % MT_MQTTQ;
        m->mqN--;
        if (!mtAirDecode(q.f, q.len, &a) || (!q.pki && !m->chOn[q.ch])) continue;   // (its channel gone meanwhile)
        const char* chan = q.pki ? "PKI" : mtChName(&m->chans, q.ch, m->presetName);
        char id[10], topic[80], root[32];
        mtmMqttRoot(m, root, sizeof(root));
        mtUserId(m->myNum, id);
        snprintf(topic, sizeof(topic), "%s/2/e/%s/%s", root, chan, id);
        pbStr(w, 1, topic);
        const int env = pbBegin(w, 2);                       // ServiceEnvelope: packet, channel, gateway
        const int p = pbBegin(w, 1);
        pbFixed32(w, 1, a.from);
        pbFixed32(w, 2, a.to);
        pbU32(w, 3, a.chHash);
        pbBytes(w, 5, a.body, a.bodyLen, true);
        pbFixed32(w, 6, a.id);
        pbFixed32(w, 7, q.unixT);
        pbFloat(w, 8, q.snr);
        pbU32(w, 9, a.hopLimit);
        pbBool(w, 10, a.wantAck);
        pbI32(w, 12, q.rssi);
        pbU32(w, 15, a.hopStart);
        pbBool(w, 17, q.pki);
        pbU32(w, 18, a.nextHop);
        pbU32(w, 19, a.relay);
        pbEnd(w, p);
        pbStr(w, 2, chan);
        pbStr(w, 3, id);
        pbEnd(w, env);
        m->mqttUp++;
        return w->ok;
    }
    return false;
}

static bool textField(const PbField& f, char* out, int cap) {
    if (f.len >= cap) return false;
    memcpy(out, f.data, (size_t)f.len);
    out[f.len] = 0;
    return (int)strlen(out) == f.len;
}

bool mtmMqttDown(MtMesh* m, const uint8_t* in, int len, uint32_t nowMs, uint32_t unixNow) {
    m->mqttRx = MTR_NOT_OURS;
    if (!mtmMqttOn(m, false)) return false;
    PbR r;
    PbField f;
    const uint8_t *env = nullptr, *pkt = nullptr;
    int envLen = 0, pktLen = 0;
    char chan[16] = "", gate[16] = "", me[10];
    pbReader(&r, in, len);
    while (pbNext(&r, &f)) if (f.field == 2 && f.wireType == PB_LEN) { env = f.data; envLen = f.len; }
    if (r.bad || !env) return false;
    pbReader(&r, env, envLen);
    while (pbNext(&r, &f)) {
        if (f.wireType != PB_LEN) continue;
        if (f.field == 1) { pkt = f.data; pktLen = f.len; }
        else if (f.field == 2 && !textField(f, chan, sizeof(chan))) return false;
        else if (f.field == 3 && !textField(f, gate, sizeof(gate))) return false;
    }
    if (r.bad || !pkt || !chan[0] || !gate[0]) return false;
    mtUserId(m->myNum, me);
    if (!strcmp(gate, me)) return false;                     // what this device handed up itself
    const bool pki = !strcmp(chan, "PKI");
    bool wanted = pki;
    for (int i = 0; i < MT_CHANNELS && !wanted; i++) wanted = m->chOn[i] && m->chans.ch[i].downlink && !strcmp(chan, mtChName(&m->chans, i, m->presetName));
    if (!wanted) return false;
    static MtAir a;
    static uint8_t frame[MT_FRAME_MAX];
    memset(&a, 0, sizeof(a));
    uint32_t hash = 256, hops = 0, start = 0;
    pbReader(&r, pkt, pktLen);
    while (pbNext(&r, &f)) {
        if (f.field == 1 && f.wireType == PB_I32) a.from = (uint32_t)f.v;
        else if (f.field == 2 && f.wireType == PB_I32) a.to = (uint32_t)f.v;
        else if (f.field == 3 && f.wireType == PB_VARINT) hash = f.v > 255 ? 256 : (uint32_t)f.v;
        else if (f.field == 5 && f.wireType == PB_LEN) {
            if (f.len > (int)sizeof(a.body)) return false;
            memcpy(a.body, f.data, (size_t)f.len);
            a.bodyLen = f.len;
        } else if (f.field == 6 && f.wireType == PB_I32) a.id = (uint32_t)f.v;
        else if (f.field == 9 && f.wireType == PB_VARINT) hops = f.v > 7 ? 8 : (uint32_t)f.v;
        else if (f.field == 10 && f.wireType == PB_VARINT) a.wantAck = f.v != 0;
        else if (f.field == 15 && f.wireType == PB_VARINT) start = f.v > 7 ? 8 : (uint32_t)f.v;
    }
    if (pki && hash == 256) hash = 0;                        // (a channel of 0 is left out)
    if (r.bad || a.bodyLen <= 0 || hash > 255 || hops > 7 || start > 7 || !a.id || a.from == m->myNum) return false;   // (sent open: not taken)
    if (pki && (hash != 0 || a.to != m->myNum)) return false;
    a.chHash = (uint8_t)hash;
    a.hopLimit = (uint8_t)hops;
    a.hopStart = (uint8_t)start;
    a.viaMqtt = true;
    const int n = mtAirEncode(&a, frame, sizeof(frame));
    if (n <= 0) return false;
    m->mqttIn = true;                                        // (not passed on over the air, not taken as heard here)
    const MtRx x = mtmOnFrame(m, frame, n, 0, 0, nowMs, unixNow);
    m->mqttIn = false;
    m->mqttRx = (uint8_t)x;
    if (x == MTR_NOT_OURS || x == MTR_DUP || x == MTR_REFUSED) return false;
    m->mqttDown++;
    return true;
}
