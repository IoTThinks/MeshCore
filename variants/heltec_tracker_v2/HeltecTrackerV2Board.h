#pragma once

#include <Arduino.h>
#include <helpers/RefCountedDigitalPin.h>
#include <helpers/ESP32Board.h>
#include <helpers/esp32/FemRxpsGate.h> // PowerSaving variant
#include "LoRaFEMControl.h"

class HeltecTrackerV2Board : public ESP32Board {
  KeyValueStore* _prefs = NULL;

  // PowerSaving variant
  FemRxpsGate fem_rxps_gate{P_LORA_BUSY, P_LORA_KCT8103L_PA_CTX};

  bool setLoRaFemLnaEnabled(bool enable);
  bool isLoRaFemLnaEnabled() const;

public:
  RefCountedDigitalPin periph_power;
  LoRaFEMControl loRaFEMControl;

  HeltecTrackerV2Board() : periph_power(PIN_VEXT_EN,PIN_VEXT_EN_ACTIVE) { }

  void begin();
  void attachDynamicPrefs(KeyValueStore* prefs);
  bool handleCommand(const char* command, uint32_t sender_timestamp, char* reply) override;

  // PowerSaving variant
  FemRxpsGate& femRxpsGate() { return fem_rxps_gate; }
  void onBeforeLightSleep() override;
  void onAfterLightSleep(bool slept) override;

  void onBeforeTransmit(void) override;
  void onAfterTransmit(void) override;

  // PowerSaving variant
  void shutdownPeripherals() override;

  uint16_t getBattMilliVolts() override;
  const char* getManufacturerName() const override ;

};
