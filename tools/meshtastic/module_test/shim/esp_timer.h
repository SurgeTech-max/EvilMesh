#pragma once
// One one-shot timer: boot_test.cpp calls it when the clock passes simTimerAt (0: not armed).
#include <cstdint>
#ifndef ESP_OK
#define ESP_OK 0
#endif
#define ESP_TIMER_TASK 0
struct esp_timer_create_args_t { void (*callback)(void*); void* arg; int dispatch_method; const char* name; bool skip_unhandled_events; };
using esp_timer_handle_t = void*;
extern uint32_t simMs;
inline void (*simTimerCb)(void*) = nullptr;
inline uint32_t simTimerAt = 0;
inline int esp_timer_create(const esp_timer_create_args_t* a, esp_timer_handle_t* h) { simTimerCb = a->callback; *h = (void*)&simTimerAt; return 0; }
inline int esp_timer_start_once(esp_timer_handle_t, uint64_t us) { simTimerAt = simMs + (uint32_t)(us / 1000); return 0; }
inline int esp_timer_stop(esp_timer_handle_t) { simTimerAt = 0; return 0; }
