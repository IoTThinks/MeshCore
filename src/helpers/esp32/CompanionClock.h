#pragma once

#include <esp_idf_version.h>

#if ESP_IDF_VERSION_MAJOR == 4 && ESP_IDF_VERSION_MINOR == 4 && CONFIG_ESP32S3_RTC_CLK_SRC_INT_RC && \
    CONFIG_BT_CTRL_LPCLK_SEL_MAIN_XTAL && CONFIG_BT_CTRL_MAIN_XTAL_PU_DURING_LIGHT_SLEEP && \
    CONFIG_PM_ENABLE && CONFIG_FREERTOS_USE_TICKLESS_IDLE && CONFIG_ESP32S3_RTC_CLK_CAL_CYCLES
#include <esp_private/esp_clk.h>
#include <soc/rtc.h>

// Select the RTC slow source before BLE calculates its light-sleep wake margin.
// Keep the controller's main crystal and any board-supplied 32 kHz clock.
static void prepareCompanionClock() {
  const uint32_t previous = esp_clk_slowclk_cal_get();
  if (!previous || rtc_clk_slow_freq_get() != RTC_SLOW_FREQ_RTC) return;

  const bool enabled = rtc_clk_8m_enabled();
  const bool divided = rtc_clk_8md256_enabled();
  rtc_clk_8m_enable(true, true);
  auto valid = [](uint32_t period) {
    const uint32_t hz = period ? rtc_clk_freq_cal(period) : 0;
    return hz > 58000 && hz < 79000;
  };
  const uint32_t first = rtc_clk_cal(RTC_CAL_8MD256, CONFIG_ESP32S3_RTC_CLK_CAL_CYCLES);
  if (valid(first)) {
    rtc_clk_slow_freq_set(RTC_SLOW_FREQ_8MD256);
    esp_clk_slowclk_cal_set(first);
    const uint32_t check = rtc_clk_cal(RTC_CAL_RTC_MUX, CONFIG_ESP32S3_RTC_CLK_CAL_CYCLES);
    if (rtc_clk_slow_freq_get() == RTC_SLOW_FREQ_8MD256 && valid(check) &&
        abs((int32_t)check - (int32_t)first) < first / 100) {
      esp_clk_slowclk_cal_set(check);
      return;
    }
    rtc_clk_slow_freq_set(RTC_SLOW_FREQ_RTC);
    esp_clk_slowclk_cal_set(previous);
  }
  rtc_clk_8m_enable(enabled, divided);
}
#else
static void prepareCompanionClock() {}
#endif
