#pragma once
#include "Arduino.h"
#define MSBFIRST 1
#define SPI_MODE0 0
uint8_t simSpi(uint8_t out);                        // the chip in boot_test.cpp
void simSpiLock();
struct SPISettings { SPISettings(uint32_t = 0, int = 0, int = 0) {} };
struct SPIClass {
  void begin(int = -1, int = -1, int = -1, int = -1) {}
  void end() {}
  void beginTransaction(SPISettings) { simSpiLock(); }
  void endTransaction() {}
  uint8_t transfer(uint8_t b) { return simSpi(b); }
};
inline SPIClass SPI;
