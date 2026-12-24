// Evil-M5Project V2 - entry point. All logic lives in the kernel + modules.
// The board (selected by the build) provides display/input/caps.
#ifdef EVIL_AGENT
#include "src/modules/mesh/remote/agent_main.h"
void setup() { evil::agent::begin(); }
void loop()  { evil::agent::loop(); }
#elif defined(EVIL_MANAGED)
#include "src/modules/mesh/remote/managed_main.h"
void setup() { evil::managed::begin(); }
void loop()  { evil::managed::loop(); }
#else
#include "src/core/kernel.h"
void setup() { evil::kernel.begin(); }
void loop()  { evil::kernel.loop(); }
#endif
