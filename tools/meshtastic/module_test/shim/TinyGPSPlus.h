#pragma once
#include "Arduino.h"
struct GpsVal {
  bool isValid() const { return false; } bool isUpdated() const { return false; } uint32_t age() const { return ~0u; }
  int year() const { return 0; } int month() const { return 0; } int day() const { return 0; }
  int hour() const { return 0; } int minute() const { return 0; } int second() const { return 0; }
  double lat() const { return 0; } double lng() const { return 0; } double meters() const { return 0; } double hdop() const { return 0; }
  double kmph() const { return 0; } uint32_t value() const { return 0; }
};
struct TinyGPSPlus { GpsVal location, altitude, date, time, satellites, hdop, speed; bool encode(char) { return false; } };
