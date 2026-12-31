#pragma once

#include <stdint.h>

// Absolute millis() deadlines, including zero across rollover.
struct IdleDeadline {
  uint32_t now, remaining;

  void include(uint32_t deadline) {
    int32_t delta = (int32_t)(deadline - now);
    if (delta <= 0) remaining = 0;
    else if ((uint32_t)delta < remaining) remaining = delta;
  }
};
