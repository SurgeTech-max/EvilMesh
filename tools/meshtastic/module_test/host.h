// What both tests stand on: the clock, the card (a folder), the settings, the screen, the board.
#pragma once
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

#include <deque>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <vector>

#include "../../../src/core/board.h"
#include "../../../src/core/storage.h"
#include "core/meshlink.h"
#include "core/mtstore.h"
#include "core/x25519.h"
#include "esp_random.h"
#include "meshnode.h"
#include "meshradio.h"
#include "meshservice.h"
#include "WiFi.h"
#include "esp_system.h"
#include "meshtastic.h"

uint32_t simMs = 5000;
std::string serialLog, nvsKey, root;
SerialShim Serial;
EspShim ESP;
long cardRoom = -1;
bool cardLies = false;
int wifiMode = 0, taskNow = 1;
long stackSpare = 6000;
esp_reset_reason_t resetReason = ESP_RST_POWERON;
static int serviceOn = 0;                           // the switch in Settings (key mesh_service)
static std::string wontOpen;                        // a file that is there but does not open for reading
static uint32_t rnd = 12345;
uint32_t esp_random() { rnd ^= rnd << 13; rnd ^= rnd >> 17; rnd ^= rnd << 5; return rnd; }

static int bad = 0, checks = 0;
#define CHECK(c, ...) do { checks++; if (!(c)) { bad++; printf("FAILED line %d: %s  ", __LINE__, #c); printf("" __VA_ARGS__); printf("\n"); } } while (0)

// ---- the card
static std::string at(const char* p) { return root + p; }
static std::string slurp(const char* p) { std::ifstream f(at(p), std::ios::binary); std::stringstream s; s << f.rdbuf(); return s.str(); }
static void spill(const char* p, const std::string& s) { std::ofstream(at(p), std::ios::binary) << s; }
static bool there(const char* p) { struct stat st; return stat(at(p).c_str(), &st) == 0; }
static void wipe() {
  for (const char* d : {"/meshtastic", "/nightsignal"}) {
    if (DIR* o = opendir(at(d).c_str())) { while (dirent* e = readdir(o)) if (e->d_name[0] != '.') unlink((at(d) + "/" + e->d_name).c_str()); closedir(o); }
    mkdir(at(d).c_str(), 0700);
  }
}
namespace evil {
static Storage st;
Storage& storage() { return st; }
void Storage::ensureMounted() { sd_ = true; }
bool Storage::exists(const char* p) { return there(p); }
bool Storage::remove(const char* p) { return unlink(at(p).c_str()) == 0; }
bool Storage::rename(const char* a, const char* b) { return !there(b) && ::rename(at(a).c_str(), at(b).c_str()) == 0; }   // (as FAT: not over a file)
static int slowOpens = 0; static uint32_t slowMs = 0;   // so many files take so long to open
static uint32_t wroteMs = 0;                        // when a file was last opened to be written
fs::File Storage::open(const char* p, const char* mode, bool) { if (strcmp(mode, "r")) wroteMs = simMs; if (slowOpens > 0) { slowOpens--; delay(slowMs); } if (wontOpen == p && !strcmp(mode, "r")) return fs::File(); return fs::File(fopen(at(p).c_str(), !strcmp(mode, "r") ? "rb" : !strcmp(mode, "a") ? "ab" : "wb")); }
int Storage::cfgInt(const char* k, int def) { return !strcmp(k, "mesh_service") ? serviceOn : def; }
int boardBattery() { return 80; }
int boardGpsDefaultMode() { return 1; }
static int beeps = 0;
static void (*beepWait)() = nullptr;
void boardBeep(uint16_t, uint16_t) { if (beepWait) beepWait(); beeps++; }

// ---- the screen: what is written on it, by position; anything outside 240 x 135 is an error
struct Screen : Display {
  std::map<std::pair<int, int>, std::string> txt;
  int16_t width() const override { return 240; }
  int16_t height() const override { return 135; }
  void clear(Color) override { txt.clear(); }
  void in(int x, int y, int w, int h) { CHECK(x >= 0 && y >= 0 && x + w <= 240 && y + h <= 135, "drawn at %d,%d %dx%d", x, y, w, h); }
  void fillRect(int x, int y, int w, int h, Color) override { in(x, y, w, h); }
  void drawRect(int x, int y, int w, int h, Color) override { in(x, y, w, h); }
  void drawLine(int a, int b, int c, int d, Color) override { in(a, b, 1, 1); in(c, d, 1, 1); }
  void drawPixel(int, int, Color) override {}
  void drawFastHLine(int x, int y, int w, Color) override { in(x, y, w, 1); }
  void drawFastVLine(int, int, int, Color) override {}
  void drawRoundRect(int, int, int, int, int, Color) override {}
  void fillRoundRect(int, int, int, int, int, Color) override {}
  void drawCircle(int, int, int, Color) override {}
  void fillCircle(int, int, int, Color) override {}
  void drawTriangle(int, int, int, int, int, int, Color) override {}
  void fillTriangle(int, int, int, int, int, int, Color) override {}
  void setText(Color, Color, float) override {}
  void text(int x, int y, const char* s) override { in(x, y, 6 * (int)strlen(s), 8); std::string& t = txt[{y, x}]; t = s + (t.size() > strlen(s) ? t.substr(strlen(s)) : ""); }   // (over what was there)
  int textWidth(const char* s) override { return 6 * (int)strlen(s); }
  int fontHeight() override { return 8; }
  bool has(const char* s) { for (auto& t : txt) if (t.second.find(s) != std::string::npos) return true; return false; }
  void show() { for (auto& t : txt) printf("  %3d,%3d %s\n", t.first.first, t.first.second, t.second.c_str()); }
} scr;
struct Keys : Input {
  bool tm = false;
  void update() override {}
  Nav next() override { return Nav::NONE; }
  void setTextMode(bool on) override { tm = on; }
  bool textMode() const override { return tm; }
} kb;
static Board brd;
Board& board() { brd.caps = CAP_LORA | CAP_SD | CAP_KEYBOARD; brd.input = &kb; brd.display = &scr; return brd; }
}  // namespace evil
