#if defined(BLE_PIN_CODE) && (defined(ESP32_PLATFORM) || defined(NRF52_PLATFORM))
#include "CompanionWake.h"
#include <Arduino.h>

#ifdef ESP32_PLATFORM
#include <helpers/PowerSaving.h>
#include <driver/gpio.h>
#include <freertos/semphr.h>
#include <hal/gpio_ll.h>
#endif

namespace CompanionWake {
// A signal just before the wait must survive until the loop takes it.
// Packets and BLE frames stay in their respective queues.
static StaticSemaphore_t storage;
static SemaphoreHandle_t pending;

void signal() {
  xSemaphoreGive(pending);
}

#ifdef ESP32_PLATFORM
static gpio_num_t dio;
static bool gpioWake;
#if defined(DISPLAY_CLASS) && defined(PIN_USER_BTN)
static constexpr gpio_num_t button = (gpio_num_t)PIN_USER_BTN;
#else
static constexpr gpio_num_t button = GPIO_NUM_NC;
#endif

static constexpr bool validPin(gpio_num_t pin) {
  // Older ESP-IDF versions shift by the pin number before checking its range.
  return pin >= 0 && pin < GPIO_NUM_MAX && GPIO_IS_VALID_GPIO(pin);
}

static void IRAM_ATTR wakeFromISR(gpio_num_t pin, gpio_int_type_t edge) {
  // Restore edge triggering before a held level can retrigger the ISR.
  if (gpioWake) gpio_ll_set_intr_type(&GPIO, pin, edge);
  BaseType_t reschedule = pdFALSE;
  xSemaphoreGiveFromISR(pending, &reschedule);
  if (reschedule) portYIELD_FROM_ISR();
}

void IRAM_ATTR radioInterrupt() {
  if (xPortInIsrContext()) wakeFromISR(dio, GPIO_INTR_POSEDGE);
}

static void IRAM_ATTR buttonInterrupt() {
  wakeFromISR(button, GPIO_INTR_ANYEDGE);
}
#else
void radioInterrupt() {
  if (!__get_IPSR()) return;  // setFlag() can also run during startup.
  BaseType_t reschedule = pdFALSE;
  xSemaphoreGiveFromISR(pending, &reschedule);
  portYIELD_FROM_ISR(reschedule);
}
#endif

void begin(uint32_t radioPin) {
  pending = xSemaphoreCreateBinaryStatic(&storage);
#ifdef ESP32_PLATFORM
  dio = (gpio_num_t)radioPin;
  if (validPin(button)) attachInterrupt(button, buttonInterrupt, CHANGE);
#if ESP32_HW_USB_CDC && CONFIG_PM_ENABLE && CONFIG_FREERTOS_USE_TICKLESS_IDLE
  gpioWake = validPin(dio) && esp_sleep_enable_gpio_wakeup() == ESP_OK;
#endif
#else
  (void)radioPin;
#endif
}

void wait(uint32_t delayMs) {
  if (!delayMs) return;
#if defined(ESP32_PLATFORM) && ESP32_HW_USB_CDC && CONFIG_PM_ENABLE && CONFIG_FREERTOS_USE_TICKLESS_IDLE
  // Only boards using automatic light sleep need level-triggered GPIO wake.
  if (gpioWake && !gpio_get_level(dio) && (!validPin(button) || gpio_get_level(button)) &&
      gpio_wakeup_enable(dio, GPIO_INTR_HIGH_LEVEL) == ESP_OK) {
    bool armed = !validPin(button) || gpio_wakeup_enable(button, GPIO_INTR_LOW_LEVEL) == ESP_OK;
    if (armed) xSemaphoreTake(pending, pdMS_TO_TICKS(delayMs));
    gpio_wakeup_disable(dio);
    gpio_set_intr_type(dio, GPIO_INTR_POSEDGE);
    if (armed) {
      if (validPin(button)) {
        gpio_wakeup_disable(button);
        gpio_set_intr_type(button, GPIO_INTR_ANYEDGE);
      }
      return;
    }
  }
  // An input was already asserted or could not be armed.
  if (delayMs > 10) delayMs = 10;
#endif
  xSemaphoreTake(pending, pdMS_TO_TICKS(delayMs));
}
}
#endif
