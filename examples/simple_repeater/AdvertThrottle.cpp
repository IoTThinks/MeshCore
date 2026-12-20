// Inspired by Jason Huebert's (@jhuebert) use of rotating Bloom filters for
// adverts. MeshCorePS keeps separate client and infrastructure histories,
// with distinct hashes for two admissions in the same time slice.

#include "AdvertThrottle.h"

#if PACKET_FILTER && PACKET_ADVERT_THROTTLE

#include <Arduino.h>
#include <Dispatcher.h>
#include <Utils.h>
#include <helpers/AdvertDataHelpers.h>
#include <ctype.h>
#include <stdio.h>
#include <string.h>

// The nRF52 core builds with -Ofast, which unrolls the Bloom probes and
// duplicates CLI parsing. Keep size optimisation local to this file.
#if defined(NRF52_PLATFORM) && defined(__GNUC__) && !defined(__clang__) && defined(__OPTIMIZE__)
#pragma GCC push_options
#pragma GCC optimize ("Os")
#endif

namespace {

constexpr uint32_t SLICE_MS = 15 * 60 * 1000UL;
constexpr uint8_t OPTIONS = 4;
constexpr uint8_t WINDOW_MASK = 0x03;
constexpr uint8_t ALLOW_TWO = 0x04;
const char HOURS[][OPTIONS][4] = {{"off", "3", "6", "12"}, {"off", "6", "12", "24"}};
const char CURRENT[] = "/advert.bin";
const char PREVIOUS[] = "/advert.bak";
const char TEMP[] = "/advert.tmp";
constexpr uint8_t VERSION = 3;

struct Hash {
  static constexpr unsigned PROBES = 6;
  uint32_t words[PROBES];

  void calculate(const uint8_t* key, uint8_t occurrence) {
    const uint8_t prefix[] = {0, occurrence};
    mesh::Utils::sha256((uint8_t*)words, sizeof(words), prefix, sizeof(prefix), key, PUB_KEY_SIZE);
    // SHA-256 words are big endian. All supported MCUs are little endian.
    for (auto& word : words) word = __builtin_bswap32(word);
  }

  bool probe(uint8_t* bits, uint8_t bytes, bool insert) const {
    for (uint32_t word : words) {
      // Map a 32-bit hash to [0, bytes * 8) without a division.
      uint32_t i = (uint64_t(word) * (8u * bytes)) >> 32;
      uint8_t mask = 1u << (i & 7);
      if (insert) bits[i >> 3] |= mask;
      else if (!(bits[i >> 3] & mask)) return false;
    }
    return true;
  }
};

// Only stats needs a logarithm. Compute log2(bits / zeros) by repeated
// squaring to avoid linking libm's log1pf. Requires 0 < zeros < bits.
constexpr unsigned LOG_BITS = 26;
constexpr unsigned SCALE_BITS = 22;
uint32_t logRatio(unsigned bits, unsigned zeros) {
  uint32_t result = 0;
  while (2 * zeros <= bits) {
    zeros *= 2;
    ++result;
  }
  // The normalized ratio is in [1, 2), with 31 fractional bits. Each
  // square >= 2 sets the next result bit and needs one extra right shift.
  uint32_t ratio = (uint64_t(bits) << 31) / zeros;
  for (unsigned k = 0; k < LOG_BITS; ++k) {
    uint64_t square = uint64_t(ratio) * ratio;
    unsigned bit = square >> 63;
    result = 2 * result + bit;
    ratio = square >> (31 + bit);
  }
  return result;
}

const char* skipSpace(const char* p) {
  while (*p == ' ' || *p == '\t') ++p;
  return p;
}

bool take(const char*& p, const char* word) {
  const char* end = p;
  for (; *word; ++word, ++end) {
    if (tolower((unsigned char)*end) != *word) return false;
  }
  if (*end && *end != ' ' && *end != '\t') return false;
  p = skipSpace(end);
  return true;
}

bool takePositiveByte(const char*& p, uint8_t& value) {
  if (*p < '1' || *p > '9') return false;
  unsigned n = 0;
  do {
    n = 10 * n + (*p++ - '0');
    if (n > 255) return false;
  } while (*p >= '0' && *p <= '9');
  if (*p && *p != ' ' && *p != '\t') return false;
  value = n;
  p = skipSpace(p);
  return true;
}

bool usage(char* reply) {
  strcpy(reply, "Err - ratelimit advert: client 3|6|12 [1|2], infra 6|12|24 [1|2], "
                "client|infra off, burst, clear [client|infra], stats [reset]");
  return true;
}

} // namespace

void AdvertThrottle::reset(Group group) {
  Window& w = _windows[group];
  w = {};
  uint8_t* bits = group == Client ? _client : _infra;
  size_t bytes = group == Client ? sizeof(_client) : sizeof(_infra);
  memset(bits, 0, bytes);
  uint8_t option = _settings.option[_active][group] & WINDOW_MASK;
  if (!option) return;
  // Include the current slice in 4 * hours, compensating by one slice.
  // Client windows start at 3 h, infra at 6 h. Each next option doubles it.
  w.count = (group == Client ? 12 : 24) << (option - 1);
  w.width = bytes / w.count;
  w.extra = bytes % w.count;
}

uint8_t* AdvertThrottle::Window::slice(uint8_t* bits, uint8_t index) const {
  // The first 'extra' slices get one more byte, using the entire bitset.
  return bits + index * width + (index < extra ? index : extra);
}

// A token costs one refill interval. Track the time needed to refill the
// bucket, retaining partial tokens without division or floating point.
void AdvertThrottle::Window::refill(uint32_t now) {
  uint32_t elapsed = now - updated_ms;
  updated_ms = now;
  debt_ms = elapsed < debt_ms ? debt_ms - elapsed : 0;
}

void AdvertThrottle::Window::advance(uint8_t* bits, uint32_t steps) {
  if (!count) return;
  if (steps >= count) {
    memset(bits, 0, count * width + extra);
    current = (current + steps) % count;
    return;
  }
  while (steps--) {
    if (++current == count) current = 0;
    memset(slice(bits, current), 0, width + (current < extra));
  }
}

void AdvertThrottle::advance(uint32_t now) {
  // Called from loop even during radio silence. Unsigned subtraction spans
  // a millis() wrap and preserving the remainder prevents boundary drift.
  uint32_t elapsed = now - _start;
  if (elapsed < SLICE_MS) return;
  uint32_t steps = elapsed / SLICE_MS;
  _start += steps * SLICE_MS;
  // Keep the bucket clocks current across millis() wraps during radio silence.
  for (auto& w : _windows) w.refill(now);
  _windows[Client].advance(_client, steps);
  _windows[Infra].advance(_infra, steps);
}

bool AdvertThrottle::Window::accept(uint8_t* bits, const uint8_t* key, bool allowTwo) {
  Hash first, second;
  first.calculate(key, 1);
  const Hash* next = &first;
  // Only enabled windows reach here. Check the newest slices first so
  // a burst from one sender can be rejected without a full scan.
  uint8_t index = current;
  do {
    uint8_t* data = slice(bits, index);
    uint8_t bytes = width + (index < extra);
    if (first.probe(data, bytes, false)) {
      if (!allowTwo) return false;
      second.calculate(key, 2);
      if (second.probe(data, bytes, false)) return false;
      if (index == current) next = &second;
      allowTwo = false;  // Any further match is over quota.
    }
    index = index ? index - 1 : count - 1;
  } while (index != current);
  // An older occurrence does not change the first hash for a new slice.
  // Never insert on rejection, which would extend the blocking interval.
  uint8_t* data = slice(bits, current);
  uint8_t bytes = width + (current < extra);
  return next->probe(data, bytes, true);
}

// Estimate live admissions only when queried. Slices differ in size and load,
// so inverting the occupancy of the combined bit array would undercount.
void AdvertThrottle::Window::activeEstimate(const uint8_t* bits, char* out) const {
  uint64_t total = 0;
  for (uint8_t i = 0; i < count; ++i) {
    unsigned bytes = width + (i < extra);
    unsigned used = 0;
    for (unsigned j = 0; j < bytes; ++j) used += __builtin_popcount(*bits++);
    if (!used) continue;
    unsigned size = bytes * 8;
    if (used == size) {
      strcpy(out, "?");  // A saturated slice cannot be inverted.
      return;
    }
    total += uint64_t(size) * logRatio(size, size - used);
  }
  // Estimate = sum(bits * ln(bits / zeros)) / probes. Convert from log2
  // and round once. With at most 32,768 bits and log2(1368) < 11, the scaled
  // estimate stays below 2^64 even with one zero left in every slice.
  constexpr double LN2 = 0.6931471805599453;
  constexpr uint32_t scale = uint32_t(LN2 / Hash::PROBES * (1UL << SCALE_BITS) + 0.5);
  constexpr unsigned shift = LOG_BITS + SCALE_BITS;
  const unsigned estimate = (total * scale + (1ULL << (shift - 1))) >> shift;
  if (total == 0) strcpy(out, "0");
  else snprintf(out, 8, "~%u", estimate);
}

unsigned AdvertThrottle::Window::dropPercent() const {
  uint64_t seen = uint64_t(admit) + drop;
  return seen ? (100ULL * drop + seen / 2) / seen : 0;
}

bool AdvertThrottle::allow(const mesh::Packet& packet, mesh::Radio& radio) {
  constexpr size_t offset = PUB_KEY_SIZE + sizeof(uint32_t) + SIGNATURE_SIZE;
  // Mesh verifies up to MAX_ADVERT_DATA_SIZE bytes. Ignore any trailing
  // bytes outside that signed prefix, just as onAdvertRecv does.
  if (packet.payload_len <= offset) return true;
  const uint8_t flags = packet.payload[offset];
  const uint8_t type = flags & 0x0F;
  const Group group = type == ADV_TYPE_CHAT || type == ADV_TYPE_SENSOR ? Client : Infra;
  Window& w = _windows[group];
  if (!w.count) return true;
  // Skip truncated optional fields, as in AdvertDataParser::isValid().
  size_t required = 1 + (flags & ADV_LATLON_MASK ? 8 : 0) +
                    (flags & ADV_FEAT1_MASK ? 2 : 0) + (flags & ADV_FEAT2_MASK ? 2 : 0);
  if (packet.payload_len < offset + required) return true;

  uint32_t now = millis();
  advance(now);
  w.refill(now);
  const Rate& rate = _settings.burst[_active][group];
  uint32_t cost = rate.cost();
  // Even the largest setting needs only 255 * 255 * 1000 ms of credit.
  // Check before probing so a blocked burst cannot fill the Bloom filter.
  bool exhausted = w.debt_ms + cost > rate.capacity * cost;
  bool allowTwo = (_settings.option[_active][group] & ALLOW_TWO) != 0;
  bool ok = !exhausted && w.accept(group == Client ? _client : _infra, packet.payload, allowTwo);
  if (ok) {
    w.debt_ms += cost;  // A per-key rejection never spends a token.
    ++w.admit;
  } else {
    if (exhausted) ++w.burst_drop;
    ++w.drop;
    // Forwarding appends our hash. Include transport codes and the full path.
    int bytes = packet.getRawLength() + packet.getPathHashSize();
    if (bytes <= MAX_TRANS_UNIT) {
      uint32_t ms = radio.getEstAirtimeFor(bytes);
      // RadioLib can return a negative error cast to an unsigned duration.
      if (ms < SLICE_MS) w.saved_ms += ms;
    }
  }
  return ok;
}

void AdvertThrottle::Record::checksum(uint8_t* out) const {
  // MAT1 covered only the options. MAT2 added the header, MAT3 the rates.
  const size_t skip = header[3] == 1 ? sizeof(header) : 0;
  const size_t length = header[3] == VERSION ? sizeof(settings) : sizeof(settings.option);
  mesh::Utils::sha256(out, sizeof(digest), reinterpret_cast<const uint8_t*>(this) + skip,
                      sizeof(header) + length - skip);
}

bool AdvertThrottle::Record::transfer(FILESYSTEM& fs, const char* path, bool write) {
#if defined(NRF52_PLATFORM) || defined(STM32_PLATFORM)
  auto file = fs.open(path, write ? FILE_O_WRITE : FILE_O_READ);
#else
  auto file = fs.open(path, write ? "w" : "r");
#endif
  if (!file) return false;
  auto* bytes = reinterpret_cast<uint8_t*>(this);
  bool ok;
  if (write) {
    ok = file.write(bytes, sizeof(*this)) == sizeof(*this);
  } else {
    // Older files end after the four options and digest. Leave the default
    // rates in place and never interpret their digest as bucket settings.
    const size_t size = file.size();
    const bool old = size != sizeof(*this);
    const size_t body = sizeof(header) + (old ? sizeof(settings.option) : sizeof(settings));
    ok = size == body + sizeof(digest) && file.read(bytes, body) == body &&
         (old ? (header[3] == 1 || header[3] == 2) : header[3] == VERSION) &&
         file.read(digest, sizeof(digest)) == sizeof(digest);
  }
  file.close();
  return ok;
}

bool AdvertThrottle::readFile(FILESYSTEM& fs, const char* path, Settings& out) {
  Record record;
  if (!record.transfer(fs, path, false) || memcmp(record.header, "MAT", 3)) return false;
  const bool legacy = record.header[3] == 1;
  uint8_t expected[sizeof(record.digest)];
  record.checksum(expected);
  if (memcmp(record.digest, expected, sizeof(expected))) return false;
  const uint8_t maxOption = legacy ? WINDOW_MASK : (WINDOW_MASK | ALLOW_TWO);
  for (auto& profile : record.settings.option) {
    for (uint8_t option : profile) {
      if (option == ALLOW_TWO || option > maxOption) return false;
    }
    // Version 1 stored only the window. Keep its implicit allowances on upgrade.
    if (legacy && profile[Client]) profile[Client] |= ALLOW_TWO;
  }
  for (const auto& profile : record.settings.burst) {
    for (Rate rate : profile) {
      if ((rate.capacity == 0) != (rate.seconds == 0)) return false;
    }
  }
  out = record.settings;
  return true;
}

void AdvertThrottle::load(FILESYSTEM& fs, uint8_t active) {
  _storage = Storage::Ok;
  if (!readFile(fs, CURRENT, _settings)) {
    if (readFile(fs, PREVIOUS, _settings)) _storage = Storage::Backup;
    else {
      _settings = {};
      if (fs.exists(CURRENT) || fs.exists(PREVIOUS)) _storage = Storage::Error;
    }
  }
  _active = active;
  reset(Client);
  reset(Infra);
  _start = millis();
}

void AdvertThrottle::select(uint8_t active) {
  if (_active == active) return;
  _active = active;
  reset(Client);
  reset(Infra);
}

bool AdvertThrottle::save(FILESYSTEM& fs, const Settings& next) {
  if (fs.exists(TEMP) && !fs.remove(TEMP)) return false;
  Record record = {{'M', 'A', 'T', VERSION}, next, {}};
  record.checksum(record.digest);
  if (!record.transfer(fs, TEMP, true)) return false;
  Settings check;
  if (!readFile(fs, TEMP, check) || memcmp(&check, &next, sizeof(next))) return false;

  if (fs.exists(CURRENT)) {
    if (_storage == Storage::Ok) {
      // Protect the backup if flash changed since boot.
      if (!readFile(fs, CURRENT, check) || memcmp(&check, &_settings, sizeof(check))) return false;
      if (fs.exists(PREVIOUS) && !fs.remove(PREVIOUS)) return false;
      if (!fs.rename(CURRENT, PREVIOUS)) return false;
      _storage = Storage::Backup;
    } else if (!fs.remove(CURRENT)) return false;
  }
  if (!fs.rename(TEMP, CURRENT)) return false;
  _storage = Storage::Ok;
  return true;
}

void AdvertThrottle::showBurst(uint8_t profile, char* reply) {
  const bool active = profile == _active;
  const uint32_t now = millis();
  char labels[Groups][48];
  for (unsigned g = 0; g < Groups; ++g) {
    const Rate& rate = _settings.burst[profile][g];
    Window& w = _windows[g];
    char* out = labels[g];
    if (!rate.capacity) {
      strcpy(out, "off");
    } else {
      int n = snprintf(out, sizeof(labels[g]), "%u/%us", rate.capacity, rate.seconds);
      if (active && w.count) {
        w.refill(now);
        unsigned left = (rate.capacity * rate.cost() - w.debt_ms) / rate.cost();
        snprintf(out + n, sizeof(labels[g]) - n, " left=%u", left);
      } else {
        strcpy(out + n, " idle");
      }
    }
    if (active && w.count) {
      size_t n = strlen(out);
      snprintf(out + n, sizeof(labels[g]) - n, " drop=%lu", (unsigned long)w.burst_drop);
    }
  }
  snprintf(reply, 128, "burst p%d%s\nclient=%s\ninfra=%s", profile + 1,
           active ? "*" : "", labels[Client], labels[Infra]);
}

bool AdvertThrottle::handleCommand(const char* args, char* reply, FILESYSTEM& fs) {
  args = skipSpace(args);
  uint8_t profile = take(args, "1") ? 0 : take(args, "2") ? 1 : _active;
  if (!take(args, "ratelimit")) return false;
  if (!take(args, "advert")) return usage(reply);
  if (!*args) {
    const auto* options = _settings.option[profile];
    const char* storage = _storage == Storage::Ok ? "ok" : _storage == Storage::Backup ? "backup" : "error";
    char labels[Groups][6];  // Longest label is "2/24h".
    for (unsigned g = 0; g < Groups; ++g) {
      uint8_t opt = options[g];
      if (!opt) strcpy(labels[g], "off");
      else snprintf(labels[g], sizeof(labels[g]), "%u/%sh", opt & ALLOW_TWO ? 2u : 1u,
                    HOURS[g][opt & WINDOW_MASK]);
    }
    snprintf(reply, 128, "advert p%d%s client=%s infra=%s storage=%s", profile + 1,
             profile == _active ? "*" : "", labels[Client], labels[Infra], storage);
    return true;
  }
  auto takeGroup = [&]() { return take(args, "client") ? Client : take(args, "infra") ? Infra : Groups; };
  bool clear = take(args, "clear");
  if (clear || take(args, "stats")) {
    Group target = clear ? takeGroup() : Groups;
    bool resetStats = !clear && take(args, "reset");
    if (*args) return usage(reply);
    if (profile != _active) {
      snprintf(reply, 128, "advert p%d inactive", profile + 1);
      return true;
    }
    if (clear) {
      if (target != Infra) {
        memset(_client, 0, sizeof(_client));
        _windows[Client].debt_ms = 0;
      }
      if (target != Client) {
        memset(_infra, 0, sizeof(_infra));
        _windows[Infra].debt_ms = 0;
      }
    } else if (resetStats) {
      for (auto& w : _windows) {
        w.admit = w.drop = w.burst_drop = 0;
        w.saved_ms = 0;
      }
    } else {
      advance(millis());
      const Window& c = _windows[Client];
      const Window& i = _windows[Infra];
      char clients[8], infra[8];
      c.activeEstimate(_client, clients);
      i.activeEstimate(_infra, infra);
      uint64_t tenths = (c.saved_ms + i.saved_ms + 50) / 100;
      // Use shorter labels only if large counters would truncate the CLI reply.
      for (int compact = 0; compact <= 1; ++compact) {
        const char* fmt = compact
          ? "p%d\nclient active=%s +%lu -%lu(%u%%)\ninfra active=%s +%lu -%lu(%u%%)\nsaved=~%lu.%us"
          : "advert p%d\nclient active=%s admit=%lu drop=%lu (%u%%)\n"
            "infra active=%s admit=%lu drop=%lu (%u%%)\nsaved=~%lu.%us";
        int n = snprintf(reply, 128, fmt, profile + 1,
                         clients, (unsigned long)c.admit, (unsigned long)c.drop, c.dropPercent(),
                         infra, (unsigned long)i.admit, (unsigned long)i.drop, i.dropPercent(),
                         (unsigned long)(tenths / 10), (unsigned)(tenths % 10));
        if (n < 128) break;
      }
      return true;
    }
    strcpy(reply, "OK");
    return true;
  }

  bool burst = take(args, "burst");
  if (burst && !*args) {
    showBurst(profile, reply);
    return true;
  }
  Group group = takeGroup();
  if (group == Groups) return usage(reply);
  Settings next = _settings;
  if (burst) {
    Rate rate = {};
    if ((!take(args, "off") && (!takePositiveByte(args, rate.capacity) ||
                                !takePositiveByte(args, rate.seconds))) || *args) {
      strcpy(reply, "Err - ratelimit advert burst client|infra <capacity 1-255> <seconds 1-255> or off");
      return true;
    }
    next.burst[profile][group] = rate;
  } else {
    uint8_t option = 0;
    while (option < OPTIONS && !take(args, HOURS[group][option])) ++option;
    if (option == OPTIONS) return usage(reply);
    if (option) {
      // The original hours-only syntax always selects the group default.
      bool allowTwo = group == Client;
      if (take(args, "1")) allowTwo = false;
      else if (take(args, "2")) allowTwo = true;
      if (allowTwo) option |= ALLOW_TWO;
    }
    if (*args) return usage(reply);
    next.option[profile][group] = option;
  }
  if (memcmp(&_settings, &next, sizeof(next))) {
    if (!save(fs, next)) {
      strcpy(reply, "Err - advert save failed");
      return true;
    }
    _settings = next;
    if (profile == _active) {
      if (burst) _windows[group].debt_ms = 0;
      else reset(group);
    }
  }
  strcpy(reply, "OK");
  return true;
}

#if defined(NRF52_PLATFORM) && defined(__GNUC__) && !defined(__clang__) && defined(__OPTIMIZE__)
#pragma GCC pop_options
#endif

#endif
