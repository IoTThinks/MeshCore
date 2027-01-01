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
#include <soc/rtc_cntl_reg.h>
#include <soc/soc.h>
#include <driver/rtc_io.h>
#include <esp_sleep.h>
#include <ulp_common.h>
#include <esp32s3/ulp.h>
#include <helpers/KeyValueStore.h>

extern int _rtc_force_slow_end;

// Mirror BUSY onto CTX for LNA bypass, or invert it onto GC1109 CSD.
class FemRxpsGate {
  static constexpr uint32_t FEM_ULP_PROG_W = 0x780;
  static constexpr uint32_t FEM_ULP_FLAG_W = 0x7FC;
  const gpio_num_t busy_pin;
  const gpio_num_t bypass_pin;
  const gpio_num_t shutdown_pin;
  gpio_num_t ctx_pin;
  bool gc1109 = false;
  bool gcBusyRtc = false, gcCsdRtc = false, gcPeriph = false, gcSlow = false;
  const char* gcError = nullptr;
  static constexpr uint32_t GC_OWNER = 0x46454D32;

  const char* prefKey() const { return gc1109 ? "fem_rxps42" : "fem_rxps"; }
  static bool ulpBusy() {
    return (REG_READ(RTC_CNTL_ULP_CP_TIMER_REG) & RTC_CNTL_ULP_CP_SLP_TIMER_EN) ||
           (REG_READ(RTC_CNTL_LOW_POWER_ST_REG) &
            (RTC_CNTL_COCPU_STATE_START | RTC_CNTL_COCPU_STATE_SWITCH));
  }
  static bool ownsGC1109() {
    return *femWord(FEM_ULP_FLAG_W + 3) == GC_OWNER &&
           REG_GET_FIELD(RTC_CNTL_ULP_CP_TIMER_REG, RTC_CNTL_ULP_CP_PC_INIT) == FEM_ULP_PROG_W;
  }
  static void resetUlp() {
    SET_PERI_REG_MASK(RTC_CNTL_ULP_CP_CTRL_REG, RTC_CNTL_ULP_CP_RESET);
    delayMicroseconds(20);
    CLEAR_PERI_REG_MASK(RTC_CNTL_ULP_CP_CTRL_REG, RTC_CNTL_ULP_CP_RESET);
  }
  KeyValueStore* _prefs = nullptr;
  bool fem_rxps = true;
  bool fem_rxps_active = false;
  bool (*rxps_armed)() = nullptr;
  uint32_t fem_rxps_sleeps = 0;

  static volatile uint32_t* femWord(uint32_t word) {
    return RTC_SLOW_MEM + word;
  }

  static bool rtcMemoryAvailable() {
    return reinterpret_cast<uintptr_t>(&_rtc_force_slow_end) <= reinterpret_cast<uintptr_t>(femWord(FEM_ULP_PROG_W));
  }

  void femUlpLoad() {
    const uint32_t busy = rtc_io_number_get(busy_pin);
    const uint32_t ctx = rtc_io_number_get(ctx_pin);
    const ulp_insn_t prog[] = {
      I_MOVI(R2, FEM_ULP_FLAG_W),
      I_LD(R0, R2, 0),
      I_BL(9, 1),
      I_RD_REG(RTC_GPIO_IN_REG, RTC_GPIO_IN_NEXT_S + busy, RTC_GPIO_IN_NEXT_S + busy),
      I_BL(5, 1),
      I_WR_REG(RTC_GPIO_OUT_W1TS_REG, RTC_GPIO_OUT_DATA_W1TS_S + ctx, RTC_GPIO_OUT_DATA_W1TS_S + ctx, 1),
      I_MOVI(R0, 1),
      I_ST(R0, R2, 2),
      I_BXI(FEM_ULP_PROG_W + 1),
      I_WR_REG(RTC_GPIO_OUT_W1TC_REG, RTC_GPIO_OUT_DATA_W1TC_S + ctx, RTC_GPIO_OUT_DATA_W1TC_S + ctx, 1),
      I_BXI(FEM_ULP_PROG_W + 1),
      I_MOVI(R0, 0),
      I_ST(R0, R2, 1),
      I_HALT(),
    };
    static_assert(sizeof(prog) <= (FEM_ULP_FLAG_W - FEM_ULP_PROG_W) * sizeof(uint32_t),
                  "ULP program overlaps flags");
    if (gc1109) {
      // BUSY high: CSD low (FEM off). Restore CSD before acknowledging stop.
      const uint32_t set = RTC_GPIO_OUT_DATA_W1TS_S + ctx;
      const uint32_t clear = RTC_GPIO_OUT_DATA_W1TC_S + ctx;
      const ulp_insn_t gcProg[] = {
        I_MOVI(R2, FEM_ULP_FLAG_W),
        I_MOVI(R0, 2),  // started
        I_ST(R0, R2, 1),
        I_LD(R0, R2, 0),
        I_BL(8, 1),
        I_RD_REG(RTC_GPIO_IN_REG, RTC_GPIO_IN_NEXT_S + busy, RTC_GPIO_IN_NEXT_S + busy),
        I_BL(4, 1),
        I_WR_REG(RTC_GPIO_OUT_W1TC_REG, clear, clear, 1),
        I_ST(R0, R2, 2),
        I_BXI(FEM_ULP_PROG_W + 3),
        I_WR_REG(RTC_GPIO_OUT_W1TS_REG, set, set, 1),
        I_BXI(FEM_ULP_PROG_W + 3),
        I_WR_REG(RTC_GPIO_OUT_W1TS_REG, set, set, 1),
        I_MOVI(R0, 0),
        I_ST(R0, R2, 1),
        I_HALT(),
      };
      static_assert(sizeof(gcProg) <= (FEM_ULP_FLAG_W - FEM_ULP_PROG_W) * sizeof(uint32_t),
                    "ULP program overlaps flags");
      memcpy((void*)femWord(FEM_ULP_PROG_W), gcProg, sizeof(gcProg));
    } else {
      memcpy((void*)femWord(FEM_ULP_PROG_W), prog, sizeof(prog));
    }
  }

  const char* femRxpsInactive(bool can_control, bool lna_enabled) const {
    if (!rtcMemoryAvailable()) return "RTC memory in use";
    if (gc1109 && gcError) return gcError;
    if (gc1109 && ulpBusy()) return "ULP in use";
    if (!can_control) return "no switchable LNA";
    if (!lna_enabled) return "LNA off";
    if (!rxps_armed || !rxps_armed()) return "RXPS not armed";
    return nullptr;
  }

  // Unwind only RTC resources actually acquired by the GC1109 path.
  void releaseGC1109Pins() {
    if (gcCsdRtc) {
      digitalWrite(ctx_pin, HIGH);
      if (rtc_gpio_set_level(ctx_pin, HIGH) != ESP_OK) gcError = "CSD RTC restore failed";
      if (rtc_gpio_deinit(ctx_pin) != ESP_OK) gcError = "CSD restore failed";
      pinMode(ctx_pin, OUTPUT);
      digitalWrite(ctx_pin, HIGH);
      delayMicroseconds(10);  // CPU-side wake margin, not a measured worst case.
    }
    if (gcBusyRtc && rtc_gpio_deinit(busy_pin) != ESP_OK) gcError = "BUSY restore failed";
    if (gcBusyRtc) pinMode(busy_pin, INPUT);
    if (gcPeriph && esp_sleep_pd_config(ESP_PD_DOMAIN_RTC_PERIPH, ESP_PD_OPTION_AUTO) != ESP_OK)
      gcError = "RTC peripheral restore failed";
    if (gcSlow && esp_sleep_pd_config(ESP_PD_DOMAIN_RTC_SLOW_MEM, ESP_PD_OPTION_AUTO) != ESP_OK)
      gcError = "RTC memory restore failed";
    gcCsdRtc = gcBusyRtc = gcPeriph = gcSlow = false;
    *femWord(FEM_ULP_FLAG_W + 3) = 0;
  }

  void releaseGC1109(bool slept) {
    if (ownsGC1109()) {
      ulp_timer_stop();
      *femWord(FEM_ULP_FLAG_W) = 0;
      uint32_t t0 = micros();
      while (((*femWord(FEM_ULP_FLAG_W + 1) & 0xFFFF) == 2 || ulpBusy()) &&
             micros() - t0 < 2000) { }
      if ((*femWord(FEM_ULP_FLAG_W + 1) & 0xFFFF) != 0 || ulpBusy()) {
        resetUlp();
        if (micros() - t0 >= 2000) gcError = "ULP stop timeout";
      }
      if (slept && (*femWord(FEM_ULP_FLAG_W + 2) & 0xFFFF)) fem_rxps_sleeps++;
    } else if (ulpBusy()) {
      gcError = "ULP ownership changed";
    }
    releaseGC1109Pins();
    fem_rxps_active = false;
  }

  void startGC1109() {
    // Mark before acquiring pins so a soft reset can unwind partial setup.
    *femWord(FEM_ULP_FLAG_W + 3) = GC_OWNER;
    gcBusyRtc = rtc_gpio_init(busy_pin) == ESP_OK;
    if (gcBusyRtc && rtc_gpio_set_direction(busy_pin, RTC_GPIO_MODE_INPUT_ONLY) == ESP_OK &&
        rtc_gpio_set_level(ctx_pin, HIGH) == ESP_OK) {
      gcCsdRtc = rtc_gpio_init(ctx_pin) == ESP_OK;
      if (gcCsdRtc && rtc_gpio_set_direction(ctx_pin, RTC_GPIO_MODE_OUTPUT_ONLY) == ESP_OK) {
        gcPeriph = esp_sleep_pd_config(ESP_PD_DOMAIN_RTC_PERIPH, ESP_PD_OPTION_ON) == ESP_OK;
        if (gcPeriph)
          gcSlow = esp_sleep_pd_config(ESP_PD_DOMAIN_RTC_SLOW_MEM, ESP_PD_OPTION_ON) == ESP_OK;
        if (gcSlow && ulp_set_wakeup_period(0, 100) == ESP_OK) {
          *femWord(FEM_ULP_FLAG_W) = 1;
          *femWord(FEM_ULP_FLAG_W + 1) = 1;
          *femWord(FEM_ULP_FLAG_W + 2) = 0;
          fem_rxps_active = true;
          if (ulp_run(FEM_ULP_PROG_W) == ESP_OK) return;
          gcError = "ULP start failed";
          releaseGC1109(false);
          return;
        }
      }
    }
    gcError = "FEM RTC setup failed";
    releaseGC1109Pins();
  }

  void femRxpsRelease(bool slept) {
    if (gc1109) {
      releaseGC1109(slept);
      return;
    }
    *femWord(FEM_ULP_FLAG_W) = 0;
    uint32_t t0 = micros();
    while ((*femWord(FEM_ULP_FLAG_W + 1) & 0xFFFF) != 0 && micros() - t0 < 2000) { }
    ulp_timer_stop();
    if (slept && (*femWord(FEM_ULP_FLAG_W + 2) & 0xFFFF)) fem_rxps_sleeps++;
    rtc_gpio_deinit(ctx_pin);
    digitalWrite(ctx_pin, LOW);
    rtc_gpio_deinit(busy_pin);
    esp_sleep_pd_config(ESP_PD_DOMAIN_RTC_PERIPH, ESP_PD_OPTION_AUTO);
    esp_sleep_pd_config(ESP_PD_DOMAIN_RTC_SLOW_MEM, ESP_PD_OPTION_AUTO);
    fem_rxps_active = false;
  }

public:
  FemRxpsGate(int busy, int ctx, int csd = -1)
    : busy_pin(static_cast<gpio_num_t>(busy)), bypass_pin(static_cast<gpio_num_t>(ctx)),
      shutdown_pin(static_cast<gpio_num_t>(csd)), ctx_pin(bypass_pin) { }

  // Called after hardware detection and before preferences are attached.
  void selectGC1109(bool detected) {
    if (_prefs || fem_rxps_active) return;
    gc1109 = detected && shutdown_pin >= 0 && rtc_gpio_is_valid_gpio(shutdown_pin);
    ctx_pin = gc1109 ? shutdown_pin : bypass_pin;
    fem_rxps = !gc1109;  // Opt in on V4.2; keep the V4.3 default.
  }
  bool gc1109Selected() const { return gc1109; }
  // Use a longer MCU sleep while the GC1109 gate is ready.
  bool gc1109GatingReady() const {
    return gc1109 && _prefs && fem_rxps && !fem_rxps_active &&
           rtc_gpio_is_valid_gpio(busy_pin) && !femRxpsInactive(true, true);
  }

  void setArmedProbe(bool (*probe)()) { rxps_armed = probe; }

  void begin() {
    if (!rtcMemoryAvailable()) {
      MESH_DEBUG_PRINTLN("FEM RXPS disabled: RTC memory in use");
      return;
    }
    const bool recoverGC = shutdown_pin >= 0 &&
                           *femWord(FEM_ULP_FLAG_W + 3) == GC_OWNER;
    ulp_timer_stop();  // The ULP survives soft reset.
    *femWord(FEM_ULP_FLAG_W) = 0;
    if (recoverGC) {
      if (ownsGC1109()) resetUlp();
      // Do not drive CSD before the FEM type has been detected.
      if (rtc_gpio_deinit(shutdown_pin) != ESP_OK) gcError = "CSD RTC restore failed";
      esp_sleep_pd_config(ESP_PD_DOMAIN_RTC_PERIPH, ESP_PD_OPTION_AUTO);
      esp_sleep_pd_config(ESP_PD_DOMAIN_RTC_SLOW_MEM, ESP_PD_OPTION_AUTO);
      *femWord(FEM_ULP_FLAG_W + 3) = 0;
    }
    rtc_gpio_deinit(ctx_pin);
    rtc_gpio_deinit(busy_pin);
  }

  void beforeSleep(bool can_control, bool lna_enabled) {
    if (!fem_rxps || fem_rxps_active || femRxpsInactive(can_control, lna_enabled) != nullptr) return;
    if (gc1109 && (!_prefs || !rtc_gpio_is_valid_gpio(busy_pin))) return;
    femUlpLoad();
    if (gc1109) {
      startGC1109();
      return;
    }
    rtc_gpio_init(busy_pin);
    rtc_gpio_set_direction(busy_pin, RTC_GPIO_MODE_INPUT_ONLY);
    rtc_gpio_set_level(ctx_pin, 0);
    rtc_gpio_init(ctx_pin);
    rtc_gpio_set_direction(ctx_pin, RTC_GPIO_MODE_OUTPUT_ONLY);
    esp_sleep_pd_config(ESP_PD_DOMAIN_RTC_PERIPH, ESP_PD_OPTION_ON);
    esp_sleep_pd_config(ESP_PD_DOMAIN_RTC_SLOW_MEM, ESP_PD_OPTION_ON);
    *femWord(FEM_ULP_FLAG_W) = 1;
    *femWord(FEM_ULP_FLAG_W + 1) = 1;
    *femWord(FEM_ULP_FLAG_W + 2) = 0;
    // The timer starts the ULP loop once.
    ulp_set_wakeup_period(0, 100);
    fem_rxps_active = true;
    if (ulp_run(FEM_ULP_PROG_W) != ESP_OK) {
      femRxpsRelease(false);
    }
  }

  void afterSleep(bool slept) {
    if (fem_rxps_active) femRxpsRelease(slept);
  }

  void attachPrefs(KeyValueStore* prefs) {
    _prefs = prefs;
    char fem_rxps_pref[8] = { 0 };
    if (_prefs && _prefs->getByKey(prefKey(), fem_rxps_pref, 7))
      fem_rxps = gc1109 ? strcmp(fem_rxps_pref, "1") == 0 : strcmp(fem_rxps_pref, "0") != 0;
  }

  bool handleCommand(const char* command, char* reply, bool can_control, bool lna_enabled) {
    if (strcmp(command, "get radio.fem.rxps") == 0) {
      if (!can_control || !rxps_armed || !_prefs) {
        strcpy(reply, "Error: unsupported");
      } else if (!fem_rxps) {
        strcpy(reply, "> off");
      } else {
        char powersaving[2] = {};
        const char* why = femRxpsInactive(can_control, lna_enabled);
        if (_prefs->getByKey("pwr_sav_en", powersaving, sizeof(powersaving)) && powersaving[0] == '0') {
          why = "MCU power saving off";
        }
        if (why) sprintf(reply, "> on, inactive (%s), %u gated sleeps", why, (unsigned)fem_rxps_sleeps);
        else if (fem_rxps_sleeps == 0)
          strcpy(reply, gc1109 ? "> on, waiting for first FEM shutdown"
                              : "> on, waiting for first bypass");
        else sprintf(reply, "> on, %u gated sleeps", (unsigned)fem_rxps_sleeps);
      }
      return true;
    }
    if (strncmp(command, "set radio.fem.rxps ", 19) == 0) {
      if (!can_control || !rxps_armed || !_prefs) {
        strcpy(reply, "Error: unsupported");
      } else if (strcmp(&command[19], "on") == 0 || strcmp(&command[19], "off") == 0) {
        const bool enabled = command[20] == 'n';
        if (_prefs->setByKey(prefKey(), enabled ? "1" : "0")) {
          fem_rxps = enabled;
          if (gc1109)
            strcpy(reply, enabled ? "OK - GC1109 FEM shutdown during RXPS sleeps"
                                  : "OK - GC1109 FEM left enabled during RXPS");
          else
            strcpy(reply, enabled ? "OK - LoRa FEM LNA gated while RXPS sleeps"
                                  : "OK - LoRa FEM LNA left as set during RXPS");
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
