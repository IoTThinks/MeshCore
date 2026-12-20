#pragma once

#include "../../mocks/Arduino.h"
#include <cstdlib>

// ChannelFilter prints local listings directly to Serial.
inline struct {
  template<typename... Args> void printf(const char*, Args...) {}
} Serial;
