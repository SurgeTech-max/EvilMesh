#include "mttele.h"

#include <math.h>
#include <string.h>

#include "pb.h"

static bool f32(const PbField& f, float* out) {              // a float field: 4 bytes; a non-finite reading is none
    if (f.wireType != PB_I32) return false;
    const uint32_t u = (uint32_t)f.v;
    float v;
    memcpy(&v, &u, 4);
    if (!isfinite(v)) return false;
    *out = v;
    return true;
}

static bool readDevice(const uint8_t* p, int n, MtTelemetry* t) {
    PbR r;
    PbField f;
    pbReader(&r, p, n);
    while (pbNext(&r, &f)) {
        switch (f.field) {
        case 1: if (f.wireType != PB_VARINT) return false; t->battery = (uint32_t)f.v; t->hasBattery = true; break;
        case 2: if (f.wireType != PB_I32) return false; t->hasVoltage = f32(f, &t->voltage); break;
        case 3: if (f.wireType != PB_I32) return false; t->hasChUtil = f32(f, &t->chUtil); break;
        case 4: if (f.wireType != PB_I32) return false; t->hasAirTx = f32(f, &t->airTx); break;
        case 5: if (f.wireType != PB_VARINT) return false; t->uptime = (uint32_t)f.v; t->hasUptime = true; break;
        default: break;
        }
    }
    return !r.bad;
}

static bool readEnv(const uint8_t* p, int n, MtTelemetry* t) {
    PbR r;
    PbField f;
    pbReader(&r, p, n);
    while (pbNext(&r, &f)) {
        switch (f.field) {
        case 1: if (f.wireType != PB_I32) return false; t->hasTemp = f32(f, &t->tempC); break;
        case 2: if (f.wireType != PB_I32) return false; t->hasHumidity = f32(f, &t->humidity); break;
        case 3: if (f.wireType != PB_I32) return false; t->hasPressure = f32(f, &t->pressure); break;
        default: break;                                      // (the other sensors: not shown here)
        }
    }
    return !r.bad;
}

bool mtTelemetryDecode(const uint8_t* in, int len, MtTelemetry* t) {
    memset(t, 0, sizeof(*t));
    PbR r;
    PbField f;
    pbReader(&r, in, len);
    int variants = 0;
    while (pbNext(&r, &f)) {
        if (f.field == 1) {
            if (f.wireType != PB_I32) return false;
            t->time = (uint32_t)f.v;
        } else if (f.field >= 2 && f.field <= 11) {
            if (f.wireType != PB_LEN) return false;
            variants++;
            if (f.field == 2) { t->kind = MT_TELE_DEVICE; if (!readDevice(f.data, f.len, t)) return false; }
            else if (f.field == 3) { t->kind = MT_TELE_ENV; if (!readEnv(f.data, f.len, t)) return false; }
            else t->kind = MT_TELE_OTHER;
        }
    }
    if (r.bad || variants > 1) { memset(t, 0, sizeof(*t)); return false; }   // (a oneof: one variant at most)
    return true;
}

static void optFloat(PbW* w, int field, bool has, float v) {      // an optional float: written even when 0
    if (!has || !isfinite(v)) return;
    uint32_t u;
    memcpy(&u, &v, 4);
    pbFixed32(w, field, u, true);
}

int mtTelemetryEncode(const MtTelemetry* t, uint8_t* out, int cap) {
    PbW w;
    pbInit(&w, out, cap);
    pbFixed32(&w, 1, t->time);
    if (t->kind == MT_TELE_DEVICE) {
        const int s = pbBegin(&w, 2);
        if (t->hasBattery) pbU32(&w, 1, t->battery, true);
        optFloat(&w, 2, t->hasVoltage, t->voltage);
        optFloat(&w, 3, t->hasChUtil, t->chUtil);
        optFloat(&w, 4, t->hasAirTx, t->airTx);
        if (t->hasUptime) pbU32(&w, 5, t->uptime, true);
        pbEnd(&w, s);
    } else if (t->kind == MT_TELE_ENV) {
        const int s = pbBegin(&w, 3);
        optFloat(&w, 1, t->hasTemp, t->tempC);
        optFloat(&w, 2, t->hasHumidity, t->humidity);
        optFloat(&w, 3, t->hasPressure, t->pressure);
        pbEnd(&w, s);
    } else return 0;
    return w.ok ? w.n : 0;
}

static bool str(const PbField& f, char* out, int cap) {      // a string that fits (as Meshtastic's limits), or refused
    if (f.wireType != PB_LEN || f.len >= cap) return false;
    memcpy(out, f.data, (size_t)f.len);
    out[f.len] = 0;
    return true;
}

bool mtWaypointDecode(const uint8_t* in, int len, MtWaypoint* w) {
    memset(w, 0, sizeof(*w));
    PbR r;
    PbField f;
    pbReader(&r, in, len);
    while (pbNext(&r, &f)) {
        bool ok = true;
        switch (f.field) {
        case 1: ok = f.wireType == PB_VARINT; w->id = (uint32_t)f.v; break;
        case 2: ok = f.wireType == PB_I32; w->latI = (int32_t)(uint32_t)f.v; w->hasLat = ok; break;
        case 3: ok = f.wireType == PB_I32; w->lonI = (int32_t)(uint32_t)f.v; w->hasLon = ok; break;
        case 4: ok = f.wireType == PB_VARINT; w->expire = (uint32_t)f.v; break;
        case 5: ok = f.wireType == PB_VARINT; w->lockedTo = (uint32_t)f.v; break;
        case 6: memset(w->name, 0, sizeof(w->name)); ok = str(f, w->name, MT_WP_NAME); break;
        case 7: memset(w->desc, 0, sizeof(w->desc)); ok = str(f, w->desc, MT_WP_DESC); break;
        case 8: ok = f.wireType == PB_I32; w->icon = (uint32_t)f.v; break;
        default: break;
        }
        if (!ok) { memset(w, 0, sizeof(*w)); return false; }
    }
    if (r.bad) { memset(w, 0, sizeof(*w)); return false; }
    return true;
}

int mtWaypointEncode(const MtWaypoint* w, uint8_t* out, int cap) {
    PbW p;
    pbInit(&p, out, cap);
    pbU32(&p, 1, w->id);
    if (w->hasLat) pbSFixed32(&p, 2, w->latI, true);
    if (w->hasLon) pbSFixed32(&p, 3, w->lonI, true);
    pbU32(&p, 4, w->expire);
    pbU32(&p, 5, w->lockedTo);
    pbStr(&p, 6, w->name);
    pbStr(&p, 7, w->desc);
    pbFixed32(&p, 8, w->icon);
    return p.ok ? p.n : 0;
}
