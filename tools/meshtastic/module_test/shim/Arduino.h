// The little of Arduino the module needs, for the computer: a clock that moves only when told, and files in a folder.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <new>
#include <string>
#include <strings.h>

extern uint32_t simMs;
inline uint32_t millis() { return simMs; }
inline uint32_t micros() { static uint32_t n; return simMs * 1000u + (++n % 997); }
inline void (*simTick)() = nullptr;                 // boot_test.cpp: looks at the clock whenever time passes inside a call
inline void delay(uint32_t ms) { simMs += ms; if (simTick) simTick(); }
inline void delayMicroseconds(uint32_t) {}
template <class T, class L, class H> T constrain(T v, L lo, H hi) { return v < (T)lo ? (T)lo : v > (T)hi ? (T)hi : v; }
inline float radians(float d) { return d * 0.01745329252f; }
inline float degrees(float r) { return r * 57.2957795f; }
#define F(x) x
#define SERIAL_8N1 0

class String {
  std::string s;
 public:
  String(const char* c = "") : s(c) {}
  String(const std::string& c) : s(c) {}
  explicit String(char c) : s(1, c) {}
  const char* c_str() const { return s.c_str(); }
  size_t length() const { return s.size(); }
  char operator[](size_t i) const { return s[i]; }
  int indexOf(char c, int from = 0) const { const size_t p = s.find(c, (size_t)from); return p == std::string::npos ? -1 : (int)p; }
  String substring(int a) const { return String(s.substr((size_t)a)); }
  String substring(int a, int b) const { return String(s.substr((size_t)a, (size_t)(b - a))); }
  float toFloat() const { return strtof(s.c_str(), nullptr); }
  void trim() { const char* w = " \t\r\n"; const size_t a = s.find_first_not_of(w); s = a == std::string::npos ? "" : s.substr(a, s.find_last_not_of(w) - a + 1); }
  bool startsWith(const char* p) const { return s.compare(0, strlen(p), p) == 0; }
  long toInt() const { return strtol(s.c_str(), nullptr, 10); }
  explicit String(int v) : s(std::to_string(v)) {}
  String& operator+=(const String& o) { s += o.s; return *this; }
  friend bool operator==(const String& a, const char* b) { return a.s == b; }
  void reserve(size_t) {}
  int indexOf(const String& o, int from = 0) const { const size_t p = s.find(o.s, (size_t)from); return p == std::string::npos ? -1 : (int)p; }
  String& operator+=(char c) { s += c; return *this; }
  friend String operator+(const String& a, const String& b) { return String(a.s + b.s); }
  friend String operator+(const String& a, char c) { return String(a.s + c); }
};
// the pins (boot_test.cpp has a chip on them)
class __FlashStringHelper;
#define DEC 10
#define HEX 16
#define HIGH 1
#define LOW 0
#define INPUT 1
#define OUTPUT 3
#define RISING 1
#define FALLING 2
#define IRAM_ATTR
#define PROGMEM
#define PGM_P const char*
#define pgm_read_byte(p) (*(const uint8_t*)(p))
#define pgm_read_dword(p) (*(const uint32_t*)(p))
#define digitalPinToInterrupt(p) (p)
void pinMode(int pin, int mode);
void digitalWrite(int pin, int level);
int digitalRead(int pin);
inline void attachInterrupt(int, void (*)(), int) {}
inline void detachInterrupt(int) {}
inline long pulseIn(int, int, unsigned long) { return 0; }
inline void tone(int, unsigned, unsigned long = 0) {}
inline void noTone(int) {}
inline void yield() {}

extern std::string serialLog;
struct SerialShim {
  void printf(const char* f, ...) __attribute__((format(printf, 2, 3))) {
    char b[512]; va_list a; va_start(a, f); vsnprintf(b, sizeof(b), f, a); va_end(a); serialLog += b;
  }
  void println() { serialLog += "\n"; }
  void println(const char* s) { serialLog += s; serialLog += "\n"; }
};
extern SerialShim Serial;
struct HardwareSerial {
  explicit HardwareSerial(int) {}
  static inline int open = 0;                       // ports open now
  static inline void (*wait)() = nullptr;           // what the port's driver waits for
  void begin(uint32_t, int, int, int) { if (wait) wait(); open++; }
  void end() { if (wait) wait(); open--; }
  int available() { return 0; }
  int read() { return -1; }
};
struct EspShim {
  uint64_t getEfuseMac() { return 0x0000785634127c24ull; }
  uint32_t freeNow = 100000;
  uint32_t getFreeHeap() { return freeNow; }
  uint32_t getMinFreeHeap() { return 90000; }
  uint32_t getMaxAllocHeap() { return 60000; }
};
extern EspShim ESP;
inline unsigned uxTaskGetStackHighWaterMark(void*) { return 4000; }
#define RTC_NOINIT_ATTR
using TaskHandle_t = void*;
extern int taskNow;
inline TaskHandle_t xTaskGetCurrentTaskHandle() { return &taskNow + taskNow; }
extern long stackSpare;                           // below the caller
inline void* pxTaskGetStackStart(void*) { return (uint8_t*)__builtin_frame_address(0) - stackSpare; }
#include "FS.h"
