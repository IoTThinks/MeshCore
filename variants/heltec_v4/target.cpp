#include <Arduino.h>
#include "target.h"

HeltecV4Board board;

#if defined(P_LORA_SCLK)
  static SPIClass spi;
  RADIO_CLASS radio = new Module(P_LORA_NSS, P_LORA_DIO_1, P_LORA_RESET, P_LORA_BUSY, spi);
#else
  RADIO_CLASS radio = new Module(P_LORA_NSS, P_LORA_DIO_1, P_LORA_RESET, P_LORA_BUSY);
#endif

WRAPPER_CLASS radio_driver(radio, board);

ESP32RTCClock fallback_clock;
AutoDiscoverRTCClock rtc_clock(fallback_clock);

#if ENV_INCLUDE_GPS
  #include <helpers/sensors/MicroNMEALocationProvider.h>
  NmeaGpsDriver gps_driver(Serial1);
  MicroNMEALocationProvider nmea(gps_driver, &rtc_clock);
  EnvironmentSensorManager sensors = EnvironmentSensorManager(nmea);
#else
  EnvironmentSensorManager sensors;
#endif

#ifdef DISPLAY_CLASS
  DISPLAY_CLASS display(NULL);
  MomentaryButton user_btn(PIN_USER_BTN, 1000, true);
  UITask ui_task(&board, &display);
#endif

bool radio_init() {
  // PowerSaving variant
#ifdef ENABLE_FEM_RXPS_GATE
#if defined(BLE_PIN_CODE)
  // GPIO2 also identifies the FEM. Only select it after board.begin() has sampled it.
  if (board.loRaFEMControl.getFEMType() == GC1109_PA) {
    board.femRxpsGate().useRxEnablePin(P_LORA_GC1109_PA_EN);
  }
#endif
  board.femRxpsGate().setArmedProbe([] { return radio_driver.getRxPowerSavingStatus().armed; });
#endif
  fallback_clock.begin();
  rtc_clock.begin(Wire);
  
#if defined(P_LORA_SCLK)
  return radio.std_init(&spi);
#else
  return radio.std_init();
#endif
}

mesh::LocalIdentity radio_new_identity() {
  RadioNoiseListener rng(radio);
  return mesh::LocalIdentity(&rng);  // create new random identity
}
