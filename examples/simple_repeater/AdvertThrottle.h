// Advert forwarding limits inspired by Jason Huebert's (@jhuebert) time-bucketed
// Bloom filter for adverts. Part of Michael Gjelsø's two-profile Packet Filter.
#pragma once

#ifndef PACKET_ADVERT_THROTTLE
  #if defined(ESP32) || defined(NRF52_PLATFORM)
    #define PACKET_ADVERT_THROTTLE 1
  #else
    #define PACKET_ADVERT_THROTTLE 0
  #endif
#endif

#if PACKET_FILTER && PACKET_ADVERT_THROTTLE

#include "FilterRule.h"
#include <Packet.h>
#include <helpers/IdentityStore.h>

namespace mesh { class Radio; }

class AdvertThrottle {
  enum Group : uint8_t { Client, Infra, Groups };
  enum class Storage : uint8_t { Ok, Backup, Error };

  struct Rate {
    uint8_t capacity, seconds;  // 0/0 disables only the shared bucket.
    uint32_t cost() const { return seconds * 1000UL; }
  };

  struct Settings {
    // Keep the original four option bytes first for MAT1 and MAT2.
    uint8_t option[MAX_FILTER_PROFILES][Groups] = {};
    Rate burst[MAX_FILTER_PROFILES][Groups];

    Settings() {
      for (auto& profile : burst) {
        profile[Client] = {10, 30};
        profile[Infra] = {16, 15};
      }
    }
  };

  struct Record {
    uint8_t header[4];
    Settings settings;
    uint8_t digest[8];

    void checksum(uint8_t* out) const;
    bool transfer(FILESYSTEM& fs, const char* path, bool write);
  };
  static_assert(sizeof(Record) == 24, "Update the advert settings format version");

  struct Window {
    uint64_t saved_ms;
    uint32_t admit, drop;
    uint32_t burst_drop, debt_ms, updated_ms;
    uint8_t current, count, width, extra;

    void refill(uint32_t now);
    uint8_t* slice(uint8_t* bits, uint8_t index) const;
    void advance(uint8_t* bits, uint32_t steps);
    void activeEstimate(const uint8_t* bits, char* out) const;
    unsigned dropPercent() const;
    bool accept(uint8_t* bits, const uint8_t* key, bool allowTwo);
  };

  Settings _settings = {};
  Storage _storage = Storage::Ok;
  uint8_t _active = 0;
  uint32_t _start = 0;
  Window _windows[Groups] = {};
  uint8_t _client[2048], _infra[4096];
  static_assert(sizeof(_client) <= 12 * 255 && sizeof(_infra) <= 24 * 255,
                "The shortest window must fit in byte-sized slice widths");

  static bool readFile(FILESYSTEM& fs, const char* path, Settings& out);
  bool save(FILESYSTEM& fs, const Settings& next);
  void reset(Group group);
  void showBurst(uint8_t profile, char* reply);

public:
  void load(FILESYSTEM& fs, uint8_t active);
  void select(uint8_t active);
  bool handleCommand(const char* args, char* reply, FILESYSTEM& fs);
  void advance(uint32_t now);
  // Only for adverts already verified by Mesh::onRecvPacket.
  bool allow(const mesh::Packet& packet, mesh::Radio& radio);
};

#endif
