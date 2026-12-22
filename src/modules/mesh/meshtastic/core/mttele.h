// Meshtastic telemetry and waypoints (1.43): the two messages as they travel on the air and to the phone app, read
// and written. Pure logic.
//
// From Meshtastic's protobufs (telemetry.proto, mesh.proto; the commit firmware v2.7.26 pins). Telemetry (port 67):
// time (1, fixed32), then one of device_metrics (2) or environment_metrics (3) (the others are passed on, not read).
// DeviceMetrics: battery_level 1 (0-100, 101 = on external power), voltage 2 (V), channel_utilization 3 (%),
// air_util_tx 4 (%), uptime_seconds 5. EnvironmentMetrics: temperature 1 (degrees C), relative_humidity 2 (%),
// barometric_pressure 3 (hPa). Every one of them is "optional": a field written as 0 is a reading of 0, a field left
// out is no reading, and the has* flags keep that apart. A reading that is not a finite number is taken as none.
//
// Waypoint (port 8): id 1, latitude_i 2 and longitude_i 3 (optional sfixed32, 1e-7 degrees), expire 4 (unix seconds;
// 0 = never), locked_to 5 (only that node may change it; 0 = anyone), name 6 (up to 29 bytes: Meshtastic's nanopb
// field is char[30] with its end), description 7 (up to 99), icon 8 (fixed32: a Unicode code point, an emoji).
#pragma once
#include <stdint.h>

enum MtTeleKind : uint8_t { MT_TELE_NONE = 0, MT_TELE_DEVICE = 1, MT_TELE_ENV = 2, MT_TELE_OTHER = 3 };

struct MtTelemetry {
    uint32_t time;                                   // 0 = not given
    uint8_t kind;
    bool hasBattery, hasVoltage, hasChUtil, hasAirTx, hasUptime;
    uint32_t battery, uptime;
    float voltage, chUtil, airTx;
    bool hasTemp, hasHumidity, hasPressure;
    float tempC, humidity, pressure;
};
bool mtTelemetryDecode(const uint8_t* in, int len, MtTelemetry* t);   // false: not a Telemetry message
int mtTelemetryEncode(const MtTelemetry* t, uint8_t* out, int cap);  // length, 0 if it does not fit

static const int MT_WP_NAME = 30, MT_WP_DESC = 100;   // with the end: as Meshtastic's mesh.pb.h
struct MtWaypoint {
    uint32_t id;
    bool hasLat, hasLon;
    int32_t latI, lonI;
    uint32_t expire, lockedTo, icon;
    char name[MT_WP_NAME];                           // as given (bytes; the caller cleans them for the screen)
    char desc[MT_WP_DESC];
};
bool mtWaypointDecode(const uint8_t* in, int len, MtWaypoint* w);
int mtWaypointEncode(const MtWaypoint* w, uint8_t* out, int cap);
