#pragma once
enum esp_reset_reason_t { ESP_RST_POWERON, ESP_RST_PANIC, ESP_RST_INT_WDT, ESP_RST_TASK_WDT, ESP_RST_WDT, ESP_RST_BROWNOUT };
extern esp_reset_reason_t resetReason;
inline esp_reset_reason_t esp_reset_reason() { return resetReason; }
struct Restarted { const char* why; };                // the chip restarts: thrown, so a test can go on as after a restart
[[noreturn]] inline void esp_system_abort(const char* why) { throw Restarted{why}; }
