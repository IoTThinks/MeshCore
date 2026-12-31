#pragma once

#include <stdint.h>

namespace CompanionWake {
#if defined(BLE_PIN_CODE) && (defined(ESP32_PLATFORM) || defined(NRF52_PLATFORM))
void begin(uint32_t radioPin);
void signal();
void radioInterrupt();
void wait(uint32_t delayMs);
#else
inline void signal() {}
inline void radioInterrupt() {}
#endif
}
