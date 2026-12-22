#pragma once
#define WIFI_MODE_NULL 0
extern int wifiMode;
struct WiFiShim { int getMode() { return wifiMode; } };
inline WiFiShim WiFi;
