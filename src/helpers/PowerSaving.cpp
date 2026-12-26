#include "helpers/PowerSaving.h"

#if defined(ESP32_PLATFORM)
// PowerSaving for companions
void PowerSaving::applyCompanionPowerSaving(bool powersaving_enabled) {
  if (powersaving_enabled) {
    enableCompanionPowerSaving();
  } else {
    disableCompanionPowerSaving();
  }
}

void PowerSaving::enableCompanionPowerSaving() {
#if defined(BLE_PIN_CODE) && !CONFIG_IDF_TARGET_ESP32C6
  // Enable BLE sleep
  esp_bt_sleep_enable();
#endif

  // Configure Power Management
#if ESP32_HW_USB_CDC && (defined(BLE_PIN_CODE) || defined(ENABLE_USB_INTERFACE))
  // Frequency scaling and auto light sleep
  // No lightsleep while connected to USB host by updateUsbPowerLocks() 
  // Heltec v4, Xiao S3/C3/C6 (BLE/USB companions)
  configurePowerManagement(80, 10, true);
#elif defined(BLE_PIN_CODE) || defined(ENABLE_USB_INTERFACE)
  // Frequency scaling and no light sleep
  // Heltec v3... (BLE/USB companions)
  configurePowerManagement(80, 10, false);
#endif
}

void PowerSaving::disableCompanionPowerSaving() {
#if defined(BLE_PIN_CODE) && !CONFIG_IDF_TARGET_ESP32C6
  // Disable BLE sleep
  esp_bt_sleep_disable();
#endif

  // Configure Power Management
#if defined(ESP32_CPU_FREQ)
  configurePowerManagement(ESP32_CPU_FREQ, ESP32_CPU_FREQ, false);
#else
  configurePowerManagement(80, 80, false);
#endif
}

esp_err_t PowerSaving::configurePowerManagement(int max_freq_mhz, int min_freq_mhz, bool light_sleep_enable) {
  // Configure Power Management
#if CONFIG_IDF_TARGET_ESP32C3
  esp_pm_config_esp32c3_t pm_config;
#elif CONFIG_IDF_TARGET_ESP32S3
  esp_pm_config_esp32s3_t pm_config;
#elif CONFIG_IDF_TARGET_ESP32
  esp_pm_config_esp32_t pm_config;
#elif CONFIG_IDF_TARGET_ESP32C6
  esp_pm_config_t pm_config;
#endif

  // Set PM Config
  pm_config = { .max_freq_mhz = max_freq_mhz, .min_freq_mhz = min_freq_mhz, .light_sleep_enable = light_sleep_enable };
  esp_err_t errPM = esp_pm_configure(&pm_config);
  if (errPM == ESP_OK) {
    POWERSAVING_DEBUG_PRINTLN("Power Management configured successfully");
  } else {
    POWERSAVING_DEBUG_PRINTLN("Power Management failed to configure: %d\r\n", errPM);
  }

  return errPM;
}
#endif // ESP32_PLATFORM

// Only for boards using HW USB CDC (Heltec V4, XIAO S3/C3/C6...)
#if ESP32_HW_USB_CDC
#define USB_UNPLUG_DELAY_MS 5000
#endif

// Return true if MCU needs to stay awake for USB
bool PowerSaving::hasUsbPendingWork() {
#if defined(NRF52_PLATFORM) // NRF52
  return false;
#elif defined(ESP32_HW_USB_CDC) && ESP32_HW_USB_CDC == 1 // ESP32, HW CDC
  static uint32_t lastPluggedMs = 0;
  if (Serial.isPlugged()) lastPluggedMs = millis(); // PC detected: Save the time
  if (lastPluggedMs == 0) return false; // Has not plugged to PC

  return millis() - lastPluggedMs < USB_UNPLUG_DELAY_MS;
#elif defined(ENABLE_USB_INTERFACE)
  return true; // USB companion for ESP32 with external UART or Tiny CDC
#else
  return false; // Repeater / room servers for ESP32 with external UART or Tiny CDC
#endif
}

// Hold a PM lock while a PC is connected, so auto light sleep never breaks
// USB serial. Released when the PC is gone. Frequency scaling stays allowed.
void PowerSaving::updateUsbPowerLocks() {
#if ESP32_HW_USB_CDC
  // Lock handle and state are "static" so they persist between loop() calls
  static esp_pm_lock_handle_t no_sleep_lock = NULL; // Prevents auto light sleep while held
  static bool held = false;                         // True while we currently hold the lock

  // Create the lock once, on the first call.
  // NO_LIGHT_SLEEP: while held, FreeRTOS idle never enters auto light sleep.
  // Light sleep stops the USB Serial/JTAG peripheral and breaks the USB connection.
  if (no_sleep_lock == NULL) {
    esp_pm_lock_create(ESP_PM_NO_LIGHT_SLEEP, 0, "usb_no_ls", &no_sleep_lock);
  }

  // Debounced check: true while a PC (USB host) is connected,
  // and for USB_UNPLUG_DELAY_MS after it disappears
  bool connected = hasUsbPendingWork();

  // PC connected (and lock not yet held): block auto light sleep.
  // Locks are reference-counted, so acquire only once per connection (tracked by "held").
  if (connected && !held) {
    esp_pm_lock_acquire(no_sleep_lock);
    held = true;
  }

  // PC gone (and lock held): release it so auto light sleep is allowed again
  if (!connected && held) {
    esp_pm_lock_release(no_sleep_lock);
    held = false;
  }
#endif
}

// ---- PowerSaving variant: batcontrol ----
// Switches the repeater between levels (see BatConLevel) by battery voltage.
// Thresholds come from the prefs (setBatConMv) or the CLI 'batcontrol ...'.
// Settings (BAT_CON_CHECK_INTERVAL_MS...): see PowerSaving.h.

static const char* const BAT_CON_LEVEL_NAMES[] = { "HIBERNATE", "SUSPENDED", "NORMAL" };   // by BatConLevel

// State. Starts at Normal; applyBatControl(board, true) at boot sets the real level
PowerSaving::BatConMv PowerSaving::bat_con_mv = { 0, 0, 0 };   // all 0 = batcontrol off
uint8_t PowerSaving::bat_con_level = PowerSaving::BAT_CON_NORMAL;
uint8_t PowerSaving::bat_con_target = PowerSaving::BAT_CON_NORMAL;   // level the last readings asked for
uint8_t PowerSaving::bat_con_count = 0;                              // consecutive readings asking for bat_con_target
unsigned long PowerSaving::next_bat_con_check = 0;                   // millis() of the next reading
uint32_t PowerSaving::bat_con_suspended_pkts = 0;                    // packets not forwarded in Suspend, since boot

// Enabled when suspend-mV is set and resume-mV is above it (hibernate-mV is optional)
bool PowerSaving::isBatControlEnabled() {
  return bat_con_mv.suspend_mv > 0 && bat_con_mv.resume_mv > bat_con_mv.suspend_mv;
}

// immediate = true (e.g. at boot): read now and apply the level from this one reading,
//   so a low battery is handled before the display and advert.
// immediate = false (in loop()): the battery is read every BAT_CON_CHECK_INTERVAL_MS and the level
//   changes only after BAT_CON_CONFIRM_COUNT readings in a row ask for it (ignores voltage sag during TX).
void PowerSaving::applyBatControl(mesh::MainBoard* board, bool immediate) {
  // 1. Immediate effect or time for a reading?
  if (!immediate && (long)(millis() - next_bat_con_check) < 0) return;
  next_bat_con_check = millis() + BAT_CON_CHECK_INTERVAL_MS;

  // 2. Batcontrol off: always Normal
  if (!isBatControlEnabled()) {
    bat_con_level = BAT_CON_NORMAL;
    bat_con_count = 0;
    return;
  }

  // 3. Read the battery. 0 mV = no battery sense: keep the level
  uint16_t mv = readBattMv(board);
  if (mv == 0) {
    bat_con_count = 0;
    return;
  }

  // 4. The level this reading asks for. Already there: nothing to do
  uint8_t target = getBatConLevel(mv);
  // It resetted by brownout,  boot in Suspend at most
  // Hibernate mode will skip this case
  if (immediate && target > BAT_CON_SUSPEND && wasLowVoltageReset()) {
    target = BAT_CON_SUSPEND;
  }
  if (target == bat_con_level) {
    bat_con_count = 0;
    return;
  }

  // 5. Confirm. Immediate: this one reading is enough. Otherwise: count the readings in a row asking for target
  if (!immediate) {
    if (target != bat_con_target) {   // asks for another level than the last reading: count again
      bat_con_target = target;
      bat_con_count = 0;
    }
    bat_con_count++;
    if (bat_con_count < BAT_CON_CONFIRM_COUNT) return;   // not confirmed yet
  }

  // 6. Switch to the new level
  bat_con_count = 0;
  setBatConLevel(board, target, mv);
}

// CLI: 'batcontrol' (status), 'batcontrol off', 'batcontrol [<hibernate-mV>] <suspend-mV> <resume-mV>'.
// Returns true when the thresholds changed, so the caller saves them to the prefs.
bool PowerSaving::handleBatControlCmd(mesh::MainBoard* board, const char* args, char* reply, bool repeat_off) {
  while (*args == ' ') args++;

  if (*args == 0) {   // 'batcontrol' -> status
    uint16_t mv = board->getBattMilliVolts();
    if (!isBatControlEnabled()) {
      sprintf(reply, "batt:%u mV, batcontrol: off", (unsigned)mv);
    } else {
      sprintf(reply, "batt:%u mV, %s (hibernate<%u, suspend<%u, resume>=%u mV), susp_pkts:%lu%s",
              (unsigned)mv, BAT_CON_LEVEL_NAMES[bat_con_level],
              (unsigned)bat_con_mv.hibernate_mv, (unsigned)bat_con_mv.suspend_mv, (unsigned)bat_con_mv.resume_mv,
              (unsigned long)bat_con_suspended_pkts, repeat_off ? ", repeat off" : "");
    }
    return false;
  }

  if (strcmp(args, "off") == 0) {   // 'batcontrol off'
    bat_con_mv = { 0, 0, 0 };
    bat_con_level = BAT_CON_NORMAL;
    bat_con_count = 0;
    strcpy(reply, "OK - batcontrol off");
    return true;
  }

  // 'batcontrol [<hibernate-mV>] <suspend-mV> <resume-mV>'
  long mv_values[3];
  int mv_count = 0;
  const char* cursor = args;
  while (mv_count < 3) {
    char* num_end;
    long value = strtol(cursor, &num_end, 10);
    if (num_end == cursor) break;   // not a number
    mv_values[mv_count++] = value;
    cursor = num_end;
    while (*cursor == ' ') cursor++;
  }
  if (mv_count < 2 || *cursor != 0) {
    strcpy(reply, "Err - usage: batcontrol [off | [<hibernate-mV>] <suspend-mV> <resume-mV>]");
    return false;
  }
  long hibernate_mv = (mv_count == 3) ? mv_values[0] : 0;   // 2 values: no hibernate
  long suspend_mv   = mv_values[mv_count - 2];
  long resume_mv    = mv_values[mv_count - 1];
  if ((mv_count == 3 && hibernate_mv < BAT_CON_MIN_MV) || suspend_mv < BAT_CON_MIN_MV || resume_mv > BAT_CON_MAX_MV) {
    sprintf(reply, "Err - range %d-%d mV", BAT_CON_MIN_MV, BAT_CON_MAX_MV);
    return false;
  }
  if (resume_mv <= suspend_mv) {
    strcpy(reply, "Err - resume-mV must be > suspend-mV");
    return false;
  }
  if (mv_count == 3 && suspend_mv <= hibernate_mv) {
    strcpy(reply, "Err - suspend-mV must be > hibernate-mV");
    return false;
  }
  bat_con_mv = { (uint16_t)hibernate_mv, (uint16_t)suspend_mv, (uint16_t)resume_mv };   // valid: use them

  // Apply now, without confirmation. Never hibernate from the CLI: the reply must still go out
  uint16_t mv = readBattMv(board);
  uint8_t level = (mv > 0) ? getBatConLevel(mv) : (uint8_t)BAT_CON_NORMAL;
  bat_con_level = (level < BAT_CON_SUSPEND) ? (uint8_t)BAT_CON_SUSPEND : level;
  bat_con_count = 0;                                          // restart the confirmation
  next_bat_con_check = millis() + BAT_CON_CHECK_INTERVAL_MS;  // next reading from loop()

  sprintf(reply, "OK - hibernate <%u, suspend <%u, resume >=%u mV (now %u mV, level:%s)",
          (unsigned)bat_con_mv.hibernate_mv, (unsigned)bat_con_mv.suspend_mv, (unsigned)bat_con_mv.resume_mv,
          (unsigned)mv, BAT_CON_LEVEL_NAMES[bat_con_level]);
  return true;
}

// Average of several readings to smooth out ADC noise. 0 = the board has no battery sense
uint16_t PowerSaving::readBattMv(mesh::MainBoard* board) {
  uint32_t sum = 0;
  for (int i = 0; i < BAT_CON_AVG_READINGS; i++) sum += board->getBattMilliVolts();
  return sum / BAT_CON_AVG_READINGS;
}

// The level a battery voltage asks for, deepest first
uint8_t PowerSaving::getBatConLevel(uint16_t mv) {
  if (mv < bat_con_mv.hibernate_mv) return BAT_CON_HIBERNATE;   // hibernate-mV 0 = off
  if (mv < bat_con_mv.suspend_mv)   return BAT_CON_SUSPEND;
  if (bat_con_level <= BAT_CON_SUSPEND && mv < bat_con_mv.resume_mv) return BAT_CON_SUSPEND;   // stay until resume-mV (no toggling)
  return BAT_CON_NORMAL;
}

// Enter a level and run its action
void PowerSaving::setBatConLevel(mesh::MainBoard* board, uint8_t level, uint16_t mv) {
  MESH_DEBUG_PRINTLN("Battery %u mV: batcontrol %s", (unsigned)mv, BAT_CON_LEVEL_NAMES[level]);
  bat_con_level = level;
  switch (level) {
    case BAT_CON_HIBERNATE:
      board->enterDeepSleep(BAT_CON_HIBERNATE_SECS);   // does not return: reboots after the sleep
      break;
    case BAT_CON_SUSPEND:   
      // forwarding off: see isBatConLevelUpTo(BAT_CON_SUSPEND)
    case BAT_CON_NORMAL:
    default:
      break;
  }
}
