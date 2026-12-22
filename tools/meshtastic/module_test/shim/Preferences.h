#pragma once
#include "Arduino.h"
extern std::string nvsKey;                          // namespace "ngmt", "priv"
struct Preferences {
  bool begin(const char* ns, bool) { return !strcmp(ns, "ngmt"); }
  void end() {}
  size_t getBytesLength(const char*) { return nvsKey.size(); }
  size_t getBytes(const char*, void* out, size_t n) { n = std::min(n, nvsKey.size()); memcpy(out, nvsKey.data(), n); return n; }
  size_t putBytes(const char*, const void* in, size_t n) { nvsKey.assign((const char*)in, n); return n; }
};
