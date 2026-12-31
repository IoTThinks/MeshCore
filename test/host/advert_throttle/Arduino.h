#pragma once

#include "../../mocks/Arduino.h"
#include <cstdlib>

// ChannelFilter prints local listings and remote rollback notices to Serial.
inline struct {
  template<typename... Args> void printf(const char*, Args...) {}
  void println(const char*) {}
} Serial;
