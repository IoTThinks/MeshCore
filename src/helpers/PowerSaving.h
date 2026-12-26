#pragma once

#include <Arduino.h>
#include "MeshCore.h"

#if defined(ESP32_PLATFORM)
#include "esp_pm.h"
#include "esp_bt.h"
#include <esp_err.h>
#include "esp_sleep.h"
#include "driver/uart.h"
#endif

// Boards using HW USB CDC (Heltec V4, XIAO S3/C3/C6...)
#if defined(ESP32_PLATFORM) && ARDUINO_USB_CDC_ON_BOOT == 1 && ARDUINO_USB_MODE == 1
#define ESP32_HW_USB_CDC 1
#else
#define ESP32_HW_USB_CDC 0
#endif

// PowerSaving variant: batcontrol settings. All can be overridden with build flags
#ifndef BAT_CON_CHECK_INTERVAL_MS
  #define BAT_CON_CHECK_INTERVAL_MS  30000   // how often the battery is read
#endif
#ifndef BAT_CON_CONFIRM_COUNT
  #define BAT_CON_CONFIRM_COUNT      3       // consecutive readings needed before switching level
#endif
#ifndef BAT_CON_AVG_READINGS
  #define BAT_CON_AVG_READINGS       10      // readings averaged per battery reading
#endif
#ifndef BAT_CON_HIBERNATE_SECS
  #define BAT_CON_HIBERNATE_SECS     1800    // hibernate deep sleep. Testing: 60 s; normal: 1800 (30 minutes)
#endif
#define BAT_CON_MIN_MV   2000    // CLI range check for the thresholds
#define BAT_CON_MAX_MV   5000

class PowerSaving {
public:
#if defined(ESP32_PLATFORM)
  static void applyCompanionPowerSaving(bool enabled);
  static void enableCompanionPowerSaving();
  static void disableCompanionPowerSaving();
  static esp_err_t configurePowerManagement(int max_freq_mhz, int min_freq_mhz, bool light_sleep_enable);
#endif

  static bool hasUsbPendingWork();
  static void updateUsbPowerLocks(); // Call in loop(): blocks auto light sleep while a PC is connected

  // ---- batcontrol: actions by battery level ----
  // Levels, from lowest power up: a higher number = more battery, more features.
  // To add a step: add a level here, its name in BAT_CON_LEVEL_NAMES,
  // one line in getBatConLevel() and, if it has an action, a case in setBatConLevel().
  enum BatConLevel : uint8_t {
    BAT_CON_HIBERNATE = 0,   // deep sleep 30 minutes, then reboot
    BAT_CON_SUSPEND,         // forwarding off, display off at boot
    BAT_CON_NORMAL,          // everything on
    BAT_CON_LEVELS           // number of levels, keep last
  };

  // Thresholds from the node prefs. 0 = not set
  struct BatConMv {
    uint16_t hibernate_mv;   // below: hibernate
    uint16_t suspend_mv;     // below: suspend
    uint16_t resume_mv;      // at/above: back to normal from suspend
  };

  static const BatConMv& getBatConMv() { return bat_con_mv; }
  static void setBatConMv(const BatConMv& mv) { bat_con_mv = mv; }   // at begin() and after the CLI changed it
  static bool isBatControlEnabled();
  static bool isBatConLevelUpTo(uint8_t level) { return bat_con_level <= level; }   // level or lower, e.g. BAT_CON_SUSPEND: forwarding off
  static void countBatConSuspendedPacket() { bat_con_suspended_pkts++; }   // PowerSaving variant: a packet not forwarded in Suspend

  // PowerSaving variant: batcontrol - the last reset was a brownout (battery collapsed under load). ESP32 only, false elsewhere
  static bool wasLowVoltageReset() {
#if defined(ESP32_PLATFORM)
    return esp_reset_reason() == ESP_RST_BROWNOUT;
#else
    return false; // Not supported yet
#endif
  }

  // immediate = true (at boot): reads now and applies the level from this one reading.
  // immediate = false (in loop()): reads the battery every BAT_CON_CHECK_INTERVAL_MS and applies its level
  // after BAT_CON_CONFIRM_COUNT consecutive readings asking for it
  static void applyBatControl(mesh::MainBoard* board, bool immediate = false);

  // CLI 'batcontrol ...'. Returns true when the thresholds changed: the caller saves getBatConMv() to the prefs
  static bool handleBatControlCmd(mesh::MainBoard* board, const char* args, char* reply, bool repeat_off);

private:
  static uint16_t readBattMv(mesh::MainBoard* board);   // average of BAT_CON_AVG_READINGS, 0 = no battery sense
  static uint8_t getBatConLevel(uint16_t mv);
  static void setBatConLevel(mesh::MainBoard* board, uint8_t level, uint16_t mv);

  static BatConMv bat_con_mv;                // thresholds
  static uint8_t bat_con_level;              // current level
  static uint8_t bat_con_target;             // level the pending readings ask for
  static uint8_t bat_con_count;              // consecutive readings asking for bat_con_target
  static unsigned long next_bat_con_check;   // millis() of the next battery reading
  static uint32_t bat_con_suspended_pkts;    // packets not forwarded in Suspend, since boot
};