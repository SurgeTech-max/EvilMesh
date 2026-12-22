#pragma once
enum esp_reset_reason_t { ESP_RST_POWERON, ESP_RST_PANIC, ESP_RST_INT_WDT, ESP_RST_TASK_WDT, ESP_RST_WDT };
extern esp_reset_reason_t resetReason;
inline esp_reset_reason_t esp_reset_reason() { return resetReason; }
