#ifdef ESP_PLATFORM

#include "ESP32Board.h"
#include <target.h>

// The RTC backup of ESP32RTCClock, declared in ESP32Board.h.
RTC_NOINIT_ATTR uint32_t _rtc_backup_time;
RTC_NOINIT_ATTR uint32_t _rtc_backup_magic;

#if defined(ADMIN_PASSWORD) && !defined(DISABLE_WIFI_OTA)   // Repeater or Room Server only
#include <WiFi.h>
#include <AsyncTCP.h>
#include <ESPAsyncWebServer.h>
#include <AsyncElegantOTA.h>
#include <helpers/FirmwareRecovery.h>

#include <SPIFFS.h>

bool ESP32Board::startOTAUpdate(const char* id, char reply[]) {
  // Refuse before the radio and the web server are started: during the post-OTA health window the
  // inactive slot holds the rollback image, and a slot sync is writing it. Accepting here would
  // only fail later at the upload's first chunk with a 503 the user cannot act on. The upload
  // handler keeps its own guard as defence in depth.
  if (FirmwareRecovery::isStabilizing()) {
    uint32_t secs = (FirmwareRecovery::stabilizationRemainingMs() + 999) / 1000;
    sprintf(reply, "Refused: post-OTA health check running, retry in %lu s", (unsigned long)secs);
    Serial.println(reply);
    return false;
  }
  if (FirmwareRecovery::isSyncing()) {
    strcpy(reply, "Refused: slot sync in progress");
    Serial.println(reply);
    return false;
  }

  inhibit_sleep = true;   // prevent sleep during OTA
  WiFi.softAP("MeshCore-OTA", NULL);

  // A/B only for the repeater app on a two-slot table: mark the pending upload before the POST
  // handler runs (user-approved timing). Room servers and sensors keep the stock Update path.
  char mode[72];
  if (FirmwareRecovery::isABActive()) {
    FirmwareRecovery::markOTAPending();
    snprintf(mode, sizeof(mode), "startOTAUpdate: A/B OTA (writes inactive slot)");
  } else if (FirmwareRecovery::isABAvailable()) {
    snprintf(mode, sizeof(mode), "startOTAUpdate: stock Update (writes inactive slot)");
  } else {
    snprintf(mode, sizeof(mode), "startOTAUpdate: stock Update (single app slot)");
  }
  Serial.println(mode);

  sprintf(reply, "Started: http://%s/update", WiFi.softAPIP().toString().c_str());
  MESH_DEBUG_PRINTLN("startOTAUpdate: %s", reply);

  static char id_buf[60];
  sprintf(id_buf, "%s (%s)", id, getManufacturerName());
  static char home_buf[90];
  sprintf(home_buf, "<H2>Hi! I am a MeshCore Repeater. ID: %s</H2>", id);

  AsyncWebServer* server = new AsyncWebServer(80);

  server->on("/", HTTP_GET, [](AsyncWebServerRequest *request) {
    request->send(200, "text/html", home_buf);
  });
  server->on("/log", HTTP_GET, [](AsyncWebServerRequest *request) {
    request->send(SPIFFS, "/packet_log", "text/plain");
  });

  AsyncElegantOTA.setID(id_buf);
  AsyncElegantOTA.begin(server);    // Start ElegantOTA
  server->begin();

  return true;
}

#else
bool ESP32Board::startOTAUpdate(const char* id, char reply[]) {
  return false; // not supported
}
#endif

// PowerSaving variant
void ESP32Board::shutdownPeripherals() {
  // Power off the display if any
#ifdef DISPLAY_CLASS
  display.turnOff();
#endif

  // Power off LoRa
  radio_driver.powerOff();

  // PowerSaving variant
  // Keep LoRa inactive during deepsleep
#ifdef P_LORA_NSS
  digitalWrite(P_LORA_NSS, HIGH);
#if defined(CONFIG_IDF_TARGET_ESP32C3) || defined(CONFIG_IDF_TARGET_ESP32C6)
  gpio_hold_en((gpio_num_t)P_LORA_NSS);
#else
  rtc_gpio_hold_en((gpio_num_t)P_LORA_NSS);
#endif
#endif

  // Power off GPS if any
  if (sensors.getLocationProvider() != NULL) {
    sensors.getLocationProvider()->stop();
  }

  // Flush serial buffers
  Serial.flush();
  delay(100);
}

// PowerSaving variant
void ESP32Board::powerOff() {
  enterDeepSleep(0); // Do not wakeup
}

// PowerSaving variant
void ESP32Board::enterDeepSleep(uint32_t secs) {
  shutdownPeripherals();

  // Clear stale wakeup sources to avoid ghost wakeup
  // This is required when Power Management and automatic lightsleep are enabled
  esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_ALL);

  if (secs > 0) {
    esp_sleep_enable_timer_wakeup(secs * 1000000ULL);
  }

  // Finally set ESP32 into deepsleep
  esp_deep_sleep_start(); // CPU halts here and never returns!
}
#endif
