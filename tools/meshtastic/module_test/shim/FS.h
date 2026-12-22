#pragma once
#include "Arduino.h"
#define FILE_READ "r"
#define FILE_WRITE "w"
#define FILE_APPEND "a"
extern long cardRoom;                               // bytes the card still takes (-1: no limit)
extern bool cardLies;                               // it says it took them all (the loss shows only after close)
namespace fs {
class File {
  std::shared_ptr<FILE> f;
  size_t lied = 0;
 public:
  File() {}
  explicit File(FILE* p) { if (p) f = std::shared_ptr<FILE>(p, fclose); }
  operator bool() const { return (bool)f; }
  void close() { f.reset(); }
  size_t position() { return (size_t)ftell(f.get()) + lied; }
  size_t size() { fflush(f.get()); const long at = ftell(f.get()); fseek(f.get(), 0, SEEK_END); const long n = ftell(f.get()); fseek(f.get(), at, SEEK_SET); return (size_t)n; }
  int available() { return (int)(size() - position()); }
  bool seek(uint32_t to) { return fseek(f.get(), (long)to, SEEK_SET) == 0; }
  int read() { return fgetc(f.get()); }
  static inline void (*cost)(size_t) = nullptr;     // boot_test.cpp: reading takes time
  size_t read(uint8_t* b, size_t n) { if (cost) cost(n); return fread(b, 1, n, f.get()); }
  size_t write(const uint8_t* b, size_t n) {
    size_t w = n;
    if (cardRoom >= 0) { if ((long)w > cardRoom) w = (size_t)cardRoom; cardRoom -= (long)w; }
    w = fwrite(b, 1, w, f.get());
    if (cardLies) lied += n - w;
    return cardLies ? n : w;
  }
  size_t print(const char* s) { return write((const uint8_t*)s, strlen(s)); }
  size_t printf(const char* fm, ...) __attribute__((format(printf, 2, 3))) {
    char b[512]; va_list a; va_start(a, fm); const int n = vsnprintf(b, sizeof(b), fm, a); va_end(a); return write((const uint8_t*)b, (size_t)n);
  }
  String readStringUntil(char) { return String(); }
};
class FS {};
}  // namespace fs
