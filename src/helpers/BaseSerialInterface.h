#pragma once

#include <Arduino.h>

#define MAX_FRAME_SIZE  176   // +4 for transport codes (region scoping)

#ifndef BLE_EXTENDED_IDLE_SECONDS
// Longer intervals can delay the first frame from the phone.
#define BLE_EXTENDED_IDLE_SECONDS 0
#endif
static_assert(BLE_EXTENDED_IDLE_SECONDS == 0 ||
              (BLE_EXTENDED_IDLE_SECONDS >= 4 && BLE_EXTENDED_IDLE_SECONDS <= 86400),
              "BLE_EXTENDED_IDLE_SECONDS must be 0 or 4..86400");

class BaseSerialInterface {
protected:
  BaseSerialInterface() { }

public:
  virtual void enable() = 0;
  virtual void disable() = 0;
  virtual bool isEnabled() const = 0;

  virtual bool isConnected() const = 0;
  virtual void loop() {};

  // PowerSaving variant
  virtual bool isReadBusy() const = 0;

  virtual bool isWriteBusy() const = 0;
  virtual size_t writeFrame(const uint8_t src[], size_t len) = 0;
  virtual size_t checkRecvFrame(uint8_t dest[]) = 0;
};
