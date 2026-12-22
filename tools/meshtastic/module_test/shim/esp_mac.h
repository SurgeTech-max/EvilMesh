#pragma once
#include <cstdint>
#define ESP_MAC_WIFI_STA 0
inline int esp_read_mac(uint8_t* m, int) { for (int i = 0; i < 6; i++) m[i] = (uint8_t)i; return 0; }
