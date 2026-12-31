// License-Identifier: MIT
// Copyright (c) 2026 D.Roberts, https://github.com/HeyVern
//
// FEM.RXPS: Powersavings captured by gating FEM LNA during sleep intervals using ULP co-processor.
// Written for Kevin Le's (IoTThinks) MeshCore PowerSaving firmware.
#pragma once

#include <sdkconfig.h>

#if CONFIG_IDF_TARGET_ESP32S3

#include <Arduino.h>
#include <MeshCore.h>
#include <soc/rtc_io_reg.h>
#include <soc/rtc.h>
#include <soc/rtc_cntl_reg.h>
#include <driver/rtc_io.h>
#include <esp_sleep.h>
#include <ulp_common.h>
#include <esp32s3/ulp.h>
#include <helpers/KeyValueStore.h>

extern int _rtc_force_slow_end;

// BUSY is high during RXPS sleep. KCT8103L bypasses its LNA with CTX high.
// GC1109 instead enters standby with CSD low. Keep the regulator on.
class FemRxpsGate {
  static constexpr uint32_t FEM_ULP_PROG_W = 0x780;
  static constexpr uint32_t FEM_ULP_FLAG_W = 0x7FC;
  const gpio_num_t busy_pin;
  gpio_num_t gate_pin;
  bool rx_high = false;
  bool failed = false;
  KeyValueStore* _prefs = nullptr;
  bool fem_rxps = false;
  bool fem_rxps_active = false;
  bool (*rxps_armed)() = nullptr;
  uint32_t fem_rxps_sleeps = 0;

  static volatile uint32_t* femWord(uint32_t word) {
    return RTC_SLOW_MEM + word;
  }

  static bool rtcMemoryAvailable() {
    return reinterpret_cast<uintptr_t>(&_rtc_force_slow_end) <= reinterpret_cast<uintptr_t>(femWord(FEM_ULP_PROG_W));
  }

  uint32_t period_cycles = 0;
  uint32_t period_source = 0;

  bool prepareUlpPeriod() {
    // Setting the period recalibrates the RTC. Reuse it across short waits
    // while the same slow clock and ULP timer setting are still in effect.
    const uint32_t source = rtc_clk_slow_freq_get();
    const uint32_t cycles = REG_GET_FIELD(RTC_CNTL_ULP_CP_TIMER_1_REG, RTC_CNTL_ULP_CP_TIMER_SLP_CYCLE);
    if (period_cycles && period_source == source && period_cycles == cycles) return true;
    if (ulp_set_wakeup_period(0, 100) != ESP_OK) return false;
    period_source = source;
    period_cycles = REG_GET_FIELD(RTC_CNTL_ULP_CP_TIMER_1_REG, RTC_CNTL_ULP_CP_TIMER_SLP_CYCLE);
    return true;
  }

  void femUlpLoad() {
    const uint32_t busy = rtc_io_number_get(busy_pin);
    const uint32_t ctx = rtc_io_number_get(gate_pin);
    const uint32_t listen = rx_high ? RTC_GPIO_OUT_W1TS_REG : RTC_GPIO_OUT_W1TC_REG;
    const uint32_t sleep = rx_high ? RTC_GPIO_OUT_W1TC_REG : RTC_GPIO_OUT_W1TS_REG;
    const ulp_insn_t prog[] = {
      I_MOVI(R2, FEM_ULP_FLAG_W),
      I_LD(R0, R2, 0),
      I_BL(9, 1),
      I_RD_REG(RTC_GPIO_IN_REG, RTC_GPIO_IN_NEXT_S + busy, RTC_GPIO_IN_NEXT_S + busy),
      I_BL(5, 1),
      I_WR_REG(sleep, RTC_GPIO_OUT_DATA_W1TS_S + ctx, RTC_GPIO_OUT_DATA_W1TS_S + ctx, 1),
      I_MOVI(R0, 1),
      I_ST(R0, R2, 2),
      I_BXI(FEM_ULP_PROG_W + 1),
      I_WR_REG(listen, RTC_GPIO_OUT_DATA_W1TC_S + ctx, RTC_GPIO_OUT_DATA_W1TC_S + ctx, 1),
      I_BXI(FEM_ULP_PROG_W + 1),
      // Restore RX before acknowledging the stop request.
      I_WR_REG(listen, RTC_GPIO_OUT_DATA_W1TS_S + ctx, RTC_GPIO_OUT_DATA_W1TS_S + ctx, 1),
      I_MOVI(R0, 0),
      I_ST(R0, R2, 1),
      I_HALT(),
    };
    static_assert(sizeof(prog) <= (FEM_ULP_FLAG_W - FEM_ULP_PROG_W) * sizeof(uint32_t),
                  "ULP program overlaps flags");
    memcpy((void*)femWord(FEM_ULP_PROG_W), prog, sizeof(prog));
  }

  const char* femRxpsInactive(bool can_control, bool lna_enabled) const {
    if (!rtcMemoryAvailable()) return "RTC memory in use";
    if (failed) return "ULP error";
    if (!rx_high && !can_control) return "no switchable LNA";
    if (!rx_high && !lna_enabled) return "LNA off";
    if (!rxps_armed || !rxps_armed()) return "RXPS not armed";
    return nullptr;
  }

  void femRxpsRelease(bool slept) {
    *femWord(FEM_ULP_FLAG_W) = 0;
    uint32_t t0 = micros();
    while (!failed && (*femWord(FEM_ULP_FLAG_W + 1) & 0xFFFF) != 0 && micros() - t0 < 2000) { }
    ulp_timer_stop();
    if ((*femWord(FEM_ULP_FLAG_W + 1) & 0xFFFF) != 0) failed = true;
    if (!failed && slept && (*femWord(FEM_ULP_FLAG_W + 2) & 0xFFFF)) fem_rxps_sleeps++;
    // Preload the digital latch before returning the pin to the main CPU.
    digitalWrite(gate_pin, rx_high);
    rtc_gpio_set_level(gate_pin, rx_high);
    rtc_gpio_deinit(gate_pin);
    rtc_gpio_deinit(busy_pin);
    esp_sleep_pd_config(ESP_PD_DOMAIN_RTC_PERIPH, ESP_PD_OPTION_AUTO);
    esp_sleep_pd_config(ESP_PD_DOMAIN_RTC_SLOW_MEM, ESP_PD_OPTION_AUTO);
    fem_rxps_active = false;
  }

public:
  FemRxpsGate(int busy, int ctx) : busy_pin(static_cast<gpio_num_t>(busy)), gate_pin(static_cast<gpio_num_t>(ctx)) { }

  void useRxEnablePin(int pin) {
    gate_pin = static_cast<gpio_num_t>(pin);
    rx_high = true;
  }

  void setArmedProbe(bool (*probe)()) { rxps_armed = probe; }

  void begin() {
    if (!rtcMemoryAvailable()) {
      MESH_DEBUG_PRINTLN("FEM RXPS disabled: RTC memory in use");
      return;
    }
    ulp_timer_stop();  // The ULP survives soft reset.
    *femWord(FEM_ULP_FLAG_W) = 0;
    rtc_gpio_deinit(gate_pin);
    rtc_gpio_deinit(busy_pin);
  }

  void beforeSleep(bool can_control, bool lna_enabled) {
    if (!fem_rxps || fem_rxps_active || femRxpsInactive(can_control, lna_enabled) != nullptr) return;
    femUlpLoad();
    if (rtc_gpio_init(busy_pin) != ESP_OK ||
        rtc_gpio_set_direction(busy_pin, RTC_GPIO_MODE_INPUT_ONLY) != ESP_OK ||
        rtc_gpio_set_level(gate_pin, rx_high) != ESP_OK ||
        rtc_gpio_init(gate_pin) != ESP_OK ||
        rtc_gpio_set_direction(gate_pin, RTC_GPIO_MODE_OUTPUT_ONLY) != ESP_OK ||
        esp_sleep_pd_config(ESP_PD_DOMAIN_RTC_PERIPH, ESP_PD_OPTION_ON) != ESP_OK ||
        esp_sleep_pd_config(ESP_PD_DOMAIN_RTC_SLOW_MEM, ESP_PD_OPTION_ON) != ESP_OK ||
        !prepareUlpPeriod()) {
      failed = true;
      femRxpsRelease(false);
      return;
    }
    *femWord(FEM_ULP_FLAG_W) = 1;
    *femWord(FEM_ULP_FLAG_W + 1) = 1;
    *femWord(FEM_ULP_FLAG_W + 2) = 0;
    // The timer starts the ULP loop once.
    fem_rxps_active = true;
    if (ulp_run(FEM_ULP_PROG_W) != ESP_OK) {
      failed = true;
      femRxpsRelease(false);
    }
  }

  void afterSleep(bool slept) {
    if (fem_rxps_active) femRxpsRelease(slept);
  }

  void attachPrefs(KeyValueStore* prefs) {
    _prefs = prefs;
    char fem_rxps_pref[8] = { 0 };
    if (_prefs->getByKey("fem_rxps", fem_rxps_pref, 7)) fem_rxps = strcmp(fem_rxps_pref, "1") == 0;
  }

  bool handleCommand(const char* command, char* reply, bool can_control, bool lna_enabled) {
    if (strcmp(command, "get radio.fem.rxps") == 0) {
      if ((!can_control && !rx_high) || !rxps_armed || !_prefs) {
        strcpy(reply, "Error: unsupported");
      } else if (!fem_rxps) {
        strcpy(reply, "> off");
      } else {
        char powersaving[2] = {};
        const char* why = femRxpsInactive(can_control, lna_enabled);
        if (_prefs->getByKey("pwr_sav_en", powersaving, sizeof(powersaving)) && powersaving[0] == '0') {
          why = "MCU power saving off";
        }
#ifdef BLE_PIN_CODE
        if (why) sprintf(reply, "> on, inactive (%s), %u gated waits", why, (unsigned)fem_rxps_sleeps);
        else if (fem_rxps_sleeps == 0) strcpy(reply, "> on, waiting for first gate");
        else sprintf(reply, "> on, %u gated waits", (unsigned)fem_rxps_sleeps);
#else
        if (why) sprintf(reply, "> on, inactive (%s), %u gated sleeps", why, (unsigned)fem_rxps_sleeps);
        else if (fem_rxps_sleeps == 0) strcpy(reply, "> on, waiting for first bypass");
        else sprintf(reply, "> on, %u gated sleeps", (unsigned)fem_rxps_sleeps);
#endif
      }
      return true;
    }
    if (strncmp(command, "set radio.fem.rxps ", 19) == 0) {
      if ((!can_control && !rx_high) || !rxps_armed || !_prefs) {
        strcpy(reply, "Error: unsupported");
      } else if (strcmp(&command[19], "on") == 0 || strcmp(&command[19], "off") == 0) {
        const bool enabled = command[20] == 'n';
        if (_prefs->setByKey("fem_rxps", enabled ? "1" : "0")) {
          fem_rxps = enabled;
          if (rx_high) strcpy(reply, fem_rxps ? "OK - FEM standby during RXPS" : "OK - FEM stays on during RXPS");
          else strcpy(reply, fem_rxps ? "OK - LoRa FEM LNA gated while RXPS sleeps" : "OK - LoRa FEM LNA left as set during RXPS");
        } else {
          strcpy(reply, "Error: FEM RXPS preference unavailable");
        }
      } else {
        strcpy(reply, "Error: state must be on or off");
      }
      return true;
    }
    return false;
  }
};

#endif
