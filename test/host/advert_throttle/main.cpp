#include "ChannelFilter.h"
#include "AdvertThrottle.h"
#include <Ed25519.h>
#include <helpers/AdvertDataHelpers.h>
#include <helpers/ClientACL.h>
#include <helpers/RegionMap.h>
#include <helpers/SimpleMeshTables.h>
#include <helpers/StaticPoolPacketManager.h>
#include <cassert>
#include <cstdio>

using namespace mesh;
using std::string;

// Use the same software verification as Identity.cpp, without linking the
// separate firmware key-generation and shared-secret library.
namespace mesh {
Identity::Identity() { memset(pub_key, 0, sizeof(pub_key)); }
LocalIdentity::LocalIdentity() {}
bool Identity::verify(const uint8_t* sig, const uint8_t* msg, int len) const {
  return Ed25519::verify(sig, pub_key, msg, len);
}
void LocalIdentity::calcSharedSecret(uint8_t*, const uint8_t*) const { abort(); }
void LocalIdentity::sign(uint8_t*, const uint8_t*, int) const { abort(); }
}

RegionEntry* RegionMap::findByName(const char*) { abort(); }
RegionEntry* RegionMap::findMatch(mesh::Packet*, uint8_t) { abort(); }

namespace {
constexpr uint32_t SLICE = 900000;
constexpr size_t PREFIX = PUB_KEY_SIZE + sizeof(uint32_t);
constexpr size_t DATA = PREFIX + SIGNATURE_SIZE;
const string STATUS = "ratelimit advert";
const string STATS = STATUS + " stats";
const string BURST = STATUS + " burst";
const string EMPTY = "advert p1\nclient active=0 admit=0 drop=0 (0%)\ninfra active=0 admit=0 drop=0 (0%)\nsaved=~0.0s";

struct Hardware : Radio, MillisecondClock, mesh::RNG, RTCClock {
  int recvRaw(uint8_t*, int) override { return 0; }
  unsigned airCalls = 0;
  int lastLength = 0;
  uint32_t airtime = 500;
  uint32_t getEstAirtimeFor(int len) override {
    ++airCalls;
    lastLength = len;
    return airtime;
  }
  float packetScore(float, int) override { return 0; }
  bool startSendRaw(const uint8_t*, int) override { return true; }
  bool isSendComplete() override { return true; }
  void onSendFinished() override {}
  bool isInRecvMode() const override { return true; }
  unsigned long getMillis() override { return g_mock_millis; }
  uint32_t getCurrentTime() override { return 1; }
  void setCurrentTime(uint32_t) override {}
  void random(uint8_t* buf, size_t n) override { memset(buf, 1, n); }
} hardware;

StaticPoolPacketManager pool(2);

struct Repeater : SimpleMeshTables, Mesh {
  ChannelFilter filter;
  AdvertThrottle adverts;
  fs::FS& disk;
  bool forward = true, suppress = false;
  unsigned received = 0;
  explicit Repeater(fs::FS& storage) : Mesh(hardware, hardware, hardware, hardware, pool, *this), disk(storage) {
    filter.load(disk);
    adverts.load(disk, filter.activeProfileIndex());
  }

  void pollFilters() {
    filter.loop(disk);
    adverts.select(filter.activeProfileIndex());
    adverts.advance(millis());
  }

  string cli(const string& args, ClientInfo* sender = nullptr) {
    char reply[160] = {};
    if (!adverts.handleCommand(args.c_str(), reply, disk)) {
      filter.handleCommand(args.c_str(), reply, disk, sender);
      adverts.select(filter.activeProfileIndex());
    }
    assert(strlen(reply) < 128);
    return reply;
  }
  string remote(const string& args) {
    ClientInfo sender{};
    return cli(args, &sender);
  }
  void ok(const string& args) { assert(cli(args).find("OK") == 0); }
  void error(const string& args) { assert(cli(args).find("Err - ") == 0); }

  // The board-specific loop, hop, battery and region gates are represented
  // by 'forward'. Use Mesh's actual duplicate, signature and routing checks.
  bool allowPacketForward(const Packet* p) override {
    if (!forward) return false;
    if (p->isRouteFlood() && p->getPayloadType() == PAYLOAD_TYPE_ADVERT) return adverts.allow(*p, hardware);
    return true;
  }
  uint32_t getRetransmitDelay(const Packet*) override { return 0; }
  void onAdvertRecv(Packet* p, const Identity&, uint32_t, const uint8_t*, size_t) override {
    ++received;
    if (suppress) p->markDoNotRetransmit();
  }
  bool repeats(Packet p) {
    return !filter.evaluate(&p, -40) && Mesh::onRecvPacket(&p) != ACTION_RELEASE;
  }
};

Packet advert(uint8_t flags, size_t length = 1) {
  static uint32_t timestamp;
  static const uint8_t seed[32] = {13};
  uint8_t msg[PREFIX + MAX_ADVERT_DATA_SIZE] = {};
  assert(length <= MAX_ADVERT_DATA_SIZE);
  Ed25519::derivePublicKey(msg, seed);
  ++timestamp;
  memcpy(msg + PUB_KEY_SIZE, &timestamp, sizeof(timestamp));
  msg[PREFIX] = flags;
  Packet p;
  p.header = (PAYLOAD_TYPE_ADVERT << PH_TYPE_SHIFT) | ROUTE_TYPE_FLOOD;
  memcpy(p.payload, msg, PREFIX);
  Ed25519::sign(p.payload + PREFIX, seed, msg, msg, PREFIX + length);
  memcpy(p.payload + DATA, msg + PREFIX, length);
  p.payload_len = DATA + length;
  return p;
}

void routing() {
  fs::FS disk;
  Repeater r(disk);
  assert(r.cli(STATUS) == "advert p1* client=off infra=off storage=ok");
  assert(r.repeats(advert(ADV_TYPE_REPEATER)) && r.repeats(advert(ADV_TYPE_REPEATER)));
  assert(r.cli(STATS) == EMPTY && disk.files.empty());

  r.ok(STATUS + " client 3");
  r.ok(STATUS + " infra 12");
  Packet p = advert(ADV_TYPE_REPEATER);
  p.payload[DATA] = ADV_TYPE_SENSOR; // signature no longer matches
  assert(!r.repeats(p) && r.received == 2);
  p = advert(ADV_TYPE_REPEATER);
  p.payload_len = DATA - 1;
  assert(!r.repeats(p) && r.received == 2);
  p = advert(ADV_TYPE_REPEATER);
  memcpy(r.self_id.pub_key, p.payload, PUB_KEY_SIZE);
  assert(!r.repeats(p) && r.received == 2);
  memset(r.self_id.pub_key, 0, PUB_KEY_SIZE);

  r.forward = false;
  assert(!r.repeats(advert(ADV_TYPE_REPEATER)) && r.received == 3);
  r.forward = true;
  r.suppress = true;
  assert(!r.repeats(advert(ADV_TYPE_REPEATER)) && r.received == 4);
  r.suppress = false;
  r.ok("add drop payload eq advert");
  r.ok("enable 0");
  assert(!r.repeats(advert(ADV_TYPE_REPEATER)) && r.received == 4);
  r.ok("del 0");
  assert(r.repeats(advert(ADV_TYPE_NONE, 0)));
  assert(r.repeats(advert(ADV_TYPE_SENSOR | ADV_LATLON_MASK)));
  assert(r.repeats(advert(ADV_TYPE_CHAT | ADV_FEAT1_MASK | ADV_FEAT2_MASK, 4)));
  for (uint8_t route : {ROUTE_TYPE_DIRECT, ROUTE_TYPE_TRANSPORT_DIRECT}) {
    p = advert(ADV_TYPE_CHAT);
    p.header = (PAYLOAD_TYPE_ADVERT << PH_TYPE_SHIFT) | route;
    p.path_len = 1;
    p.path[0] = r.self_id.pub_key[0];
    assert(r.repeats(p));
  }
  p = advert(ADV_TYPE_CHAT);
  p.header = (PAYLOAD_TYPE_ACK << PH_TYPE_SHIFT) | ROUTE_TYPE_FLOOD;
  p.payload_len = 4;
  assert(r.repeats(p) && r.cli(STATS) == EMPTY);

  p = advert(ADV_TYPE_CHAT | ADV_NAME_MASK, 3);
  assert(r.repeats(p));
  assert(!r.repeats(p)); // duplicate never reaches the limiter
  p = advert(ADV_TYPE_SENSOR | ADV_LATLON_MASK, 9);
  p.header = (PAYLOAD_TYPE_ADVERT << PH_TYPE_SHIFT) | ROUTE_TYPE_TRANSPORT_FLOOD;
  assert(r.repeats(p));
  unsigned local = r.received;
  assert(!r.repeats(advert(ADV_TYPE_CHAT)) && r.received == local + 1);
  // Same public key, separate history. Unknown types count as infrastructure.
  assert(r.repeats(advert(15)));
  assert(!r.repeats(advert(ADV_TYPE_ROOM)));
  p = advert(ADV_TYPE_REPEATER, MAX_ADVERT_DATA_SIZE);
  p.payload[p.payload_len++] = 0; // trailing data beyond the verified prefix
  assert(!r.repeats(p) && r.received == local + 4);
  assert(r.cli(STATS) == "advert p1\nclient active=~2 admit=2 drop=1 (33%)\ninfra active=~1 admit=1 drop=2 (67%)\nsaved=~1.5s");
}

void timeWindows() {
  // Exercise the bitsets directly after the signed-packet routing tests.
  Packet client = advert(ADV_TYPE_CHAT), infra = advert(ADV_TYPE_REPEATER);
  for (uint32_t hours : {3, 6, 12}) {
    fs::FS disk;
    const uint32_t start = UINT32_MAX - 2 * SLICE;
    g_mock_millis = start;
    Repeater r(disk);
    AdvertThrottle& a = r.adverts;
    const uint32_t window = hours * 4 * SLICE;
    r.ok(STATUS + " client " + std::to_string(hours));
    r.ok(STATUS + " infra " + std::to_string(2 * hours));
    g_mock_millis = start + SLICE - 1;
    assert(a.allow(client, hardware) && a.allow(infra, hardware));
    ++g_mock_millis;
    assert(a.allow(client, hardware) && !a.allow(infra, hardware));
    g_mock_millis = start + window - 1;
    assert(!a.allow(client, hardware) && !a.allow(infra, hardware));
    ++g_mock_millis; // First slice expires, up to 15 min early. Newer hit still counts.
    assert(a.allow(client, hardware) && !a.allow(client, hardware) && !a.allow(infra, hardware));
    g_mock_millis += SLICE;
    assert(a.allow(client, hardware) && !a.allow(client, hardware));
    g_mock_millis = start + 2 * window - 1;
    assert(!a.allow(infra, hardware));
    ++g_mock_millis;
    assert(a.allow(infra, hardware) && !a.allow(infra, hardware));
    // Equal prefixes do not merge two public keys.
    Packet other = infra;
    other.payload[PUB_KEY_SIZE - 1] ^= 1;
    assert(a.allow(other, hardware));
    // Model an idle radio for a whole millis() cycle. Without loop maintenance
    // the next packet would have an apparent elapsed time of zero.
    for (int i = 0; i < 4; ++i) {
      g_mock_millis += 1u << 30;
      a.advance(g_mock_millis);
    }
    assert(a.allow(infra, hardware) && !a.allow(infra, hardware));
    assert(a.allow(client, hardware) && a.allow(client, hardware) && !a.allow(client, hardware));
    g_mock_millis += window;
    assert(a.allow(client, hardware) && a.allow(client, hardware) && !a.allow(client, hardware));
    assert(!a.allow(infra, hardware));
  }
}

void liveStats() {
  fs::FS disk;
  g_mock_millis = UINT32_MAX - SLICE;
  Repeater r(disk);
  r.ok(STATUS + " client 3");
  r.ok(STATUS + " infra 6");
  auto& a = r.adverts;
  Packet p = advert(ADV_TYPE_CHAT);
  p.header = (PAYLOAD_TYPE_ADVERT << PH_TYPE_SHIFT) | ROUTE_TYPE_TRANSPORT_FLOOD;
  p.path_len = (2 << 6) | 2;  // Two 3-byte hashes.
  hardware.airCalls = 0;
  assert(a.allow(p, hardware) && a.allow(p, hardware));
  assert(hardware.airCalls == 0);
  assert(!a.allow(p, hardware));
  assert(hardware.airCalls == 1 && hardware.lastLength == p.getRawLength() + 3);
  assert(r.cli(STATS).find("client active=~2 admit=2 drop=1 (33%)") != string::npos);
  assert(r.cli(STATS).find("saved=~0.5s") != string::npos);
  hardware.airtime = UINT32_MAX / 1000;  // Invalid radio estimate.
  assert(!a.allow(p, hardware));
  hardware.airtime = 500;
  Packet infra = advert(ADV_TYPE_REPEATER);
  assert(a.allow(infra, hardware));
  g_mock_millis += 12 * SLICE;
  assert(r.cli(STATS) == "advert p1\nclient active=0 admit=2 drop=2 (50%)\n"
                         "infra active=~1 admit=1 drop=0 (0%)\nsaved=~0.5s");
  g_mock_millis += 12 * SLICE;
  assert(r.cli(STATS).find("infra active=0 admit=1") != string::npos);
  r.ok(STATUS + " client off");
  assert(r.cli(STATS).find("saved=~0.0s") != string::npos);
}

void activeRounding() {
  // Fixed public keys with a single admission let us check the rounded
  // occupancy estimate against -bits * ln(zeros / bits) / 6.
  fs::FS disk;
  Repeater r(disk);
  r.ok(STATUS + " client 12 1");
  r.ok(STATUS + " infra 6 1");
  r.ok(BURST + " client off");
  r.ok(BURST + " infra off");
  Packet c = advert(ADV_TYPE_CHAT), i = advert(ADV_TYPE_REPEATER);
  memset(c.payload, 0, PUB_KEY_SIZE);
  memset(i.payload, 0, PUB_KEY_SIZE);
  for (unsigned key = 0; key < 200; ++key) {
    c.payload[0] = i.payload[0] = key;
    if (key < 44) r.adverts.allow(c, hardware);
    r.adverts.allow(i, hardware);
  }
  // 185 of 344 client bits and 780 of 1368 infra bits are set.
  string stats = r.cli(STATS);
  assert(stats.find("client active=~44 ") != string::npos);  // 44.2463
  assert(stats.find("infra active=~193 ") != string::npos);  // 192.5182
}

void saturatedSlice() {
  fs::FS disk;
  Repeater r(disk);
  r.ok(STATUS + " client 12");
  r.ok(BURST + " client off");
  Packet p = advert(ADV_TYPE_CHAT);
  for (uint32_t key = 0; key < 2048; ++key) {
    memcpy(p.payload, &key, sizeof(key));
    r.adverts.allow(p, hardware);
  }
  assert(r.cli(STATS).find("client active=? ") != string::npos);
  g_mock_millis += 48 * SLICE;
  assert(r.cli(STATS).find("client active=0 ") != string::npos);
}

void commandsAndProfiles() {
  fs::FS disk;
  Repeater r(disk);
  for (const char* suffix : {" client", " client 0", " client 03", " client 24", " client +6",
                             " client off 3", " client 3 6", " client 3h", " infra 3", " infra 48",
                             " infra 24 extra", " infra off 24", " client 256", " stats extra",
                             " other off", "s", " client 12.0", " infra 12 6"}) {
    r.error(STATUS + suffix);
  }
  r.error("3 ratelimit advert client 3");
  r.error("ratelimit");
  assert(disk.files.empty());
  r.ok("1  ratelimit\tADVERT  client  6  ");
  r.ok(STATUS + " infra 24");
  Packet client = advert(ADV_TYPE_CHAT), infra = advert(ADV_TYPE_REPEATER);
  auto& a = r.adverts;
  assert(a.allow(client, hardware) && a.allow(infra, hardware));
  r.ok("2 " + STATUS + " infra 6");
  assert(r.cli("2 " + STATS) == "advert p2 inactive");
  assert(r.cli("2 " + STATUS) == "advert p2 client=off infra=1/6h storage=ok");
  assert(r.cli(STATUS) == "advert p1* client=2/6h infra=1/24h storage=ok");
  auto unchanged = disk.files;
  disk.writeLimit = 0;
  r.ok(STATUS + " client 6");
  r.ok("2 " + STATUS + " client off");
  assert(disk.files == unchanged);
  disk.writeLimit = SIZE_MAX;
  r.ok("set profile 1");
  assert(a.allow(client, hardware) && !a.allow(client, hardware) && !a.allow(infra, hardware));
  r.ok(STATUS + " client off");
  assert(a.allow(client, hardware) && a.allow(client, hardware) && a.allow(client, hardware));
  assert(r.cli(STATS) == "advert p1\nclient active=0 admit=0 drop=0 (0%)\ninfra active=~1 admit=1 drop=1 (50%)\nsaved=~0.5s");
  assert(!a.allow(infra, hardware));
  r.ok(STATUS + " client 3");
  assert(a.allow(client, hardware) && !a.allow(infra, hardware));

  r.ok("set profile 2");
  assert(r.cli(STATS) == "advert p2\nclient active=0 admit=0 drop=0 (0%)\ninfra active=0 admit=0 drop=0 (0%)\nsaved=~0.0s");
  assert(a.allow(infra, hardware) && !a.allow(infra, hardware));
  r.ok("add drop payload eq advert");
  r.ok("enable 0");
  const auto rules = disk.files.at(FILTER_RULES_FILE);
  r.ok(STATUS + " client 12");
  assert(disk.files.at(FILTER_RULES_FILE) == rules);
  assert(!a.allow(infra, hardware));
  Repeater reboot(disk);
  assert(reboot.cli(STATUS) == "advert p2* client=2/12h infra=1/6h storage=ok");
  assert(reboot.filter.evaluate(&infra, -40));
  assert(reboot.adverts.allow(infra, hardware));
  reboot.ok("set profile 1");
  assert(reboot.cli(STATUS) == "advert p1* client=2/3h infra=1/24h storage=ok");
  assert(!reboot.filter.evaluate(&infra, -40));
  assert(reboot.cli(STATS) == EMPTY);
  assert(reboot.adverts.allow(infra, hardware));
}

void remoteProfileChanges() {
  fs::FS disk;
  g_mock_millis = UINT32_MAX - FILTER_CONFIRM_TIMEOUT_MS / 2;
  Repeater r(disk);
  const string first = "advert p1* client=2/12h infra=off storage=ok";
  const string second = "advert p2* client=off infra=1/6h storage=ok";
  assert(r.remote(STATUS + " client 12") == "OK");
  assert(r.remote("2 " + STATUS + " infra 6") == "OK");
  assert(!r.filter.isPending() && !disk.exists(FILTER_RULES_FILE));
  assert(r.remote("confirm") == "Err - nothing to confirm");
  assert(Repeater(disk).cli(STATUS) == first);

  // The pending profile applies to adverts, but saving a limit must neither
  // confirm the switch nor extend the deadline, even across millis() wrap.
  assert(r.remote("set profile 2").find("filter confirm") != string::npos);
  assert(r.filter.isPending() && r.remote(STATUS) == second);
  g_mock_millis += FILTER_CONFIRM_TIMEOUT_MS - 1;
  disk.writeLimit = 0;
  assert(r.remote(STATUS + " infra off") == "Err - advert save failed");
  assert(r.filter.isPending() && r.remote(STATUS) == second);
  disk.writeLimit = SIZE_MAX;
  assert(r.remote(BURST + " infra 3 15") == "OK");
  r.pollFilters();
  assert(r.filter.isPending() && r.remote(STATUS) == second);
  assert(!disk.exists(FILTER_RULES_FILE) && Repeater(disk).cli(STATUS) == first);
  ++g_mock_millis;
  r.pollFilters();
  assert(!r.filter.isPending() && r.remote(STATUS) == first);
  assert(Repeater(disk).cli("2 " + BURST).find("infra=3/15s idle") != string::npos);

  // Confirming changes only the saved profile. Keep the live allowance.
  assert(r.remote("set profile 2").find("filter confirm") != string::npos);
  assert(r.repeats(advert(ADV_TYPE_REPEATER)));
  const auto limits = disk.files.at("/advert.bin");
  assert(r.remote("confirm") == "OK - filter changes saved");
  assert(disk.files.at("/advert.bin") == limits && Repeater(disk).cli(STATUS) == second);
  assert(!r.repeats(advert(ADV_TYPE_REPEATER)));
  assert(r.remote(BURST).find("infra=3/15s left=2") != string::npos);
  r.remote("set profile 1");
  assert(r.remote(STATUS) == first);
  g_mock_millis += FILTER_CONFIRM_TIMEOUT_MS;
  r.pollFilters();
  assert(!r.filter.isPending() && r.remote(STATUS) == second);
  assert(r.remote(BURST).find("infra=3/15s left=3") != string::npos);
}

void remoteRuleRollback() {
  fs::FS disk;
  g_mock_millis = 0;
  Repeater r(disk);
  r.ok(STATUS + " client 12 1");
  Packet sensor = advert(ADV_TYPE_SENSOR);
  char id[7];
  Utils::toHex(id, sensor.payload, 3);
  r.ok(string("add drop advtype eq sensor and source 0x") + id);
  r.ok("enable 0");
  const auto saved = disk.files;
  assert(!r.repeats(sensor) && r.received == 0 && r.cli(STATS) == EMPTY);
  Packet other = sensor;
  other.payload[2] ^= 1;
  assert(!r.filter.evaluate(&other, -40));  // Only the third byte of the source ID differs.
  assert(r.remote("edit 0 allow advtype eq sensor").find("filter confirm") != string::npos);
  g_mock_millis += FILTER_CONFIRM_TIMEOUT_MS - 1;  // Leave no time for token refill.
  assert(r.repeats(sensor) && !r.repeats(advert(ADV_TYPE_SENSOR)));
  assert(r.received == 2 && r.cli(BURST).find("left=9") != string::npos);
  const auto stats = r.cli(STATS);
  ++g_mock_millis;
  r.pollFilters();
  assert(!r.filter.isPending() && disk.files == saved);
  assert(!r.filter.evaluate(&other, -40));
  assert(!r.repeats(advert(ADV_TYPE_SENSOR)) && r.received == 2);
  assert(r.cli(STATS) == stats && r.cli(BURST).find("left=9") != string::npos);
  assert(!r.repeats(advert(ADV_TYPE_CHAT)) && r.received == 3);  // Same key, still limited.
}

void quotasAndMigration() {
  fs::FS disk;
  // Original MAT v1 file with two profiles, four window indices and an 8-byte digest.
  string old("MAT\1\2\3\1\1", 8);
  old.resize(16);
  Utils::sha256((uint8_t*)old.data() + 8, 8, (const uint8_t*)old.data() + 4, 4);
  disk.files["/advert.bin"] = old;
  Repeater r(disk);
  assert(r.cli(STATUS) == "advert p1* client=2/6h infra=1/24h storage=ok");
  assert(r.cli("2 " + STATUS) == "advert p2 client=2/3h infra=1/6h storage=ok");
  assert(disk.files.at("/advert.bin") == old);
  r.ok(STATUS + " client 6 1");
  assert(disk.files.at("/advert.bak") == old);
  assert(disk.files.at("/advert.bin").substr(0, 4) == "MAT\3");
  assert(r.cli(BURST) == "burst p1*\nclient=10/30s left=10 drop=0\ninfra=16/15s left=16 drop=0");
  r.ok(STATUS + " infra 24 2");
  r.ok("2 " + STATUS + " infra 6 2");
  Repeater reboot(disk);
  assert(reboot.cli(STATUS) == "advert p1* client=1/6h infra=2/24h storage=ok");
  assert(reboot.cli("2 " + STATUS) == "advert p2 client=2/3h infra=2/6h storage=ok");
  assert(reboot.repeats(advert(ADV_TYPE_CHAT)) && !reboot.repeats(advert(ADV_TYPE_SENSOR)));
  assert(reboot.repeats(advert(ADV_TYPE_REPEATER)) && reboot.repeats(advert(ADV_TYPE_ROOM)));
  assert(!reboot.repeats(advert(ADV_TYPE_REPEATER)));

  // Omitting the count restores the group default even at the same window length.
  reboot.ok(STATUS + " client 6");
  assert(reboot.cli(STATS) == "advert p1\nclient active=0 admit=0 drop=0 (0%)\n"
                              "infra active=~2 admit=2 drop=1 (33%)\nsaved=~0.5s");
  assert(!reboot.repeats(advert(ADV_TYPE_ROOM)));
  assert(reboot.repeats(advert(ADV_TYPE_CHAT)) && reboot.repeats(advert(ADV_TYPE_SENSOR)));
  reboot.ok(STATUS + " infra 24");
  assert(!reboot.repeats(advert(ADV_TYPE_CHAT)));
  assert(reboot.repeats(advert(ADV_TYPE_ROOM)) && !reboot.repeats(advert(ADV_TYPE_REPEATER)));
  assert(Repeater(disk).cli(STATUS) == "advert p1* client=2/6h infra=1/24h storage=ok");
}

void manualResets() {
  fs::FS disk;
  Repeater r(disk);
  r.ok("add drop payload eq advert");
  r.ok(STATUS + " client 12 1");
  r.ok(STATUS + " infra 12 2");
  const auto files = disk.files;
  auto& a = r.adverts;
  Packet c = advert(ADV_TYPE_CHAT), i = advert(ADV_TYPE_REPEATER);
  assert(a.allow(c, hardware) && !a.allow(c, hardware));
  assert(a.allow(i, hardware) && a.allow(i, hardware) && !a.allow(i, hardware));
  const string before = r.cli(STATS);
  for (const char* suffix : {" client 12 0", " infra 12 3", " client 12 01", " client off 1",
                             " infra off 2", " infra 12 1 2", " clear other", " clear client infra",
                             " stats reset client", " stats reset extra"}) r.error(STATUS + suffix);
  for (const char* suffix : {" clear", " clear infra", " stats reset"})
    assert(r.cli("2 " + STATUS + suffix) == "advert p2 inactive");
  assert(r.cli(STATS) == before);

  r.ok(STATUS + " clear client");
  assert(r.cli(STATS) == "advert p1\nclient active=0 admit=1 drop=1 (50%)\n"
                         "infra active=~2 admit=2 drop=1 (33%)\nsaved=~1.0s");
  assert(a.allow(c, hardware) && !a.allow(i, hardware));
  r.ok(STATUS + " clear infra");
  assert(!a.allow(c, hardware) && a.allow(i, hardware) && a.allow(i, hardware));
  r.ok(STATS + " reset");
  assert(r.cli(STATS) == "advert p1\nclient active=~1 admit=0 drop=0 (0%)\n"
                         "infra active=~2 admit=0 drop=0 (0%)\nsaved=~0.0s");
  assert(!a.allow(c, hardware) && !a.allow(i, hardware));
  r.ok("1 " + STATUS + " clear");
  assert(r.cli(STATS) == "advert p1\nclient active=0 admit=0 drop=1 (100%)\n"
                         "infra active=0 admit=0 drop=1 (100%)\nsaved=~1.0s");
  assert(a.allow(c, hardware) && a.allow(i, hardware));
  assert(disk.files == files);
}

void sharedBuckets() {
  const uint32_t start = UINT32_MAX - 1000;
  g_mock_millis = start;
  fs::FS disk;
  Repeater r(disk);
  assert(r.cli(BURST) == "burst p1*\nclient=10/30s idle\ninfra=16/15s idle");
  r.ok(STATUS + " client 12 1");
  r.ok(STATUS + " infra 12");
  r.ok(BURST + " client 2 3");
  r.ok(BURST + " infra 1 4");
  const auto files = disk.files;
  auto& a = r.adverts;
  Packet client = advert(ADV_TYPE_CHAT), infra = advert(ADV_TYPE_REPEATER);
  auto check = [&](Packet p, uint8_t id) {
    p.payload[0] = id;
    return a.allow(p, hardware);
  };
  assert(check(client, 1));
  assert(!check(client, 1));  // A per-key drop must not consume the last token.
  client.payload[DATA] = ADV_TYPE_SENSOR;
  assert(check(client, 2));
  assert(!check(client, 3));
  assert(check(infra, 1));
  assert(!check(infra, 2));
  assert(r.cli(BURST) == "burst p1*\nclient=2/3s left=0 drop=1\ninfra=1/4s left=0 drop=1");
  assert(r.cli(STATS).find("client active=~2 admit=2 drop=2 (50%)") != string::npos);
  assert(r.cli(STATS).find("saved=~1.5s") != string::npos);
  r.ok(STATS + " reset");
  r.ok(BURST + " client 2 3"); // No-op edits preserve credit, counters and history.
  assert(r.cli(BURST) == "burst p1*\nclient=2/3s left=0 drop=0\ninfra=1/4s left=0 drop=0");
  g_mock_millis = start + 2999;  // millis() wrapped, one millisecond short.
  assert(!check(client, 3));
  ++g_mock_millis;
  assert(check(client, 3));  // Earlier bucket drops left no Bloom entries.
  assert(!check(client, 4) && !check(infra, 2));
  g_mock_millis = start + 4500;
  assert(check(infra, 2));
  assert(r.cli(BURST).find("client=2/3s left=0 drop=2") != string::npos);
  g_mock_millis = start + 6000;
  assert(check(client, 4));  // Reading status preserved the partial refill.
  r.ok(STATUS + " clear client");
  assert(check(client, 4) && check(client, 5) && !check(client, 6));
  assert(!check(infra, 3));
  assert(r.cli(BURST).find("client=2/3s left=0 drop=3") != string::npos);
  for (int i = 0; i < 4; ++i) {
    g_mock_millis += 1u << 30;
    a.advance(g_mock_millis);
  }
  assert(r.cli(BURST).find("client=2/3s left=2 drop=3") != string::npos);
  assert(check(client, 1) && check(client, 2) && !check(client, 3));
  assert(check(infra, 1) && !check(infra, 2));
  r.ok(STATUS + " clear");
  assert(check(client, 1) && check(infra, 1));
  assert(disk.files == files);
}

void defaultBurstLimits() {
  fs::FS disk;
  g_mock_millis = 0;
  Repeater r(disk);
  r.ok(STATUS + " client 12 2");
  r.ok(STATUS + " infra 12 1");
  auto& a = r.adverts;
  Packet client = advert(ADV_TYPE_CHAT), infra = advert(ADV_TYPE_REPEATER);
  unsigned clients = 0, repeaters = 0;
  // Distinct keys every four seconds for a quarter hour. The two groups
  // share no tokens and no time slice has expired at the last decision.
  for (uint32_t key = 0; key < 225; ++key) {
    g_mock_millis = key * 4000;
    memcpy(client.payload, &key, sizeof(key));
    memcpy(infra.payload, &key, sizeof(key));
    clients += a.allow(client, hardware);
    repeaters += a.allow(infra, hardware);
  }
  assert(clients == 39 && repeaters == 75);
  assert(r.cli(BURST) == "burst p1*\nclient=10/30s left=0 drop=186\ninfra=16/15s left=0 drop=150");
  g_mock_millis += 300000;
  assert(r.cli(BURST) == "burst p1*\nclient=10/30s left=10 drop=186\ninfra=16/15s left=16 drop=150");
}

void burstSettings() {
  fs::FS disk;
  // Both profiles from a MAT2 record, including non-default quotas.
  string old("MAT\2\3\6\0\1", 8);
  old.resize(16);
  Utils::sha256((uint8_t*)old.data() + 8, 8, (const uint8_t*)old.data(), 8);
  disk.files["/advert.bin"] = old;
  Repeater r(disk);
  assert(r.cli(STATUS) == "advert p1* client=1/12h infra=2/12h storage=ok");
  assert(r.cli(BURST) == "burst p1*\nclient=10/30s left=10 drop=0\ninfra=16/15s left=16 drop=0");
  assert(r.cli("2 " + BURST) == "burst p2\nclient=10/30s idle\ninfra=16/15s idle");
  for (const char* suffix : {" client", " infra 3", " bogus off", " client 0 1", " infra 1 0",
                             " client off 1", " client 256 1", " infra 1 256", " infra 1s 2",
                             " client 03 1", " client 1 2 extra", " client -1 1", " infra 1 2.5",
                             " client 9999999999999999999999 1"}) r.error(BURST + suffix);
  assert(disk.files.size() == 1 && disk.files.at("/advert.bin") == old);
  assert(r.repeats(advert(ADV_TYPE_CHAT)));
  disk.writeLimit = 12;
  r.error(BURST + " client 1 2");
  assert(r.cli(BURST).find("client=10/30s left=9") != string::npos);
  disk.writeLimit = SIZE_MAX;
  r.ok("2 " + BURST + " infra 255 255");
  assert(disk.files.at("/advert.bak") == old);
  assert(r.cli(BURST).find("client=10/30s left=9") != string::npos);
  r.ok(BURST + " client off");
  assert(!r.repeats(advert(ADV_TYPE_SENSOR))); // Per-key history survives rate edits.
  r.ok(BURST + " infra 1 15");
  assert(r.repeats(advert(ADV_TYPE_ROOM)) && !r.repeats(advert(ADV_TYPE_REPEATER)));
  assert(r.cli(BURST) == "burst p1*\nclient=off drop=0\ninfra=1/15s left=0 drop=1");
  r.ok("set profile 2");
  assert(r.cli(STATUS) == "advert p2* client=off infra=1/6h storage=ok");
  assert(r.cli(BURST) == "burst p2*\nclient=10/30s idle\ninfra=255/255s left=255 drop=0");
  assert(r.repeats(advert(ADV_TYPE_ROOM)));
  assert(r.cli(BURST).find("infra=255/255s left=254") != string::npos);
  Repeater reboot(disk);
  assert(reboot.cli(BURST).find("infra=255/255s left=255") != string::npos);
  reboot.ok("set profile 1");
  assert(reboot.cli(BURST) == "burst p1*\nclient=off drop=0\ninfra=1/15s left=1 drop=0");
  reboot.ok(STATUS + " infra off");
  assert(reboot.repeats(advert(ADV_TYPE_ROOM)) && reboot.repeats(advert(ADV_TYPE_ROOM)));
  assert(reboot.cli(BURST).find("infra=1/15s idle") != string::npos);
}

void recovery() {
  fs::FS disk;
  Repeater r(disk);
  r.ok(STATUS + " infra 12");
  assert(disk.files.size() == 1 && disk.files.at("/advert.bin").size() == 24);
  Packet p = advert(ADV_TYPE_REPEATER);
  assert(r.adverts.allow(p, hardware));
  for (size_t limit : {0, 7, 15, 16, 23}) {
    disk.writeLimit = limit;
    r.error(STATUS + " infra off");
    assert(!r.adverts.allow(p, hardware));
    assert(Repeater(disk).cli(STATUS) == "advert p1* client=off infra=1/12h storage=ok");
  }
  disk.writeLimit = SIZE_MAX;
  disk.failRename = "/advert.bin";
  r.error(STATUS + " infra 24");
  assert(Repeater(disk).cli(STATUS) == "advert p1* client=off infra=1/12h storage=ok");
  disk.failRename = "/advert.tmp";
  r.error(STATUS + " infra 24");
  assert(!r.adverts.allow(p, hardware));
  assert(r.cli(STATS) == "advert p1\nclient active=0 admit=0 drop=0 (0%)\ninfra active=~1 admit=1 drop=6 (86%)\nsaved=~3.0s");
  Repeater fallback(disk);
  assert(fallback.cli(STATUS) == "advert p1* client=off infra=1/12h storage=backup");
  disk.failRename.clear();
  fallback.ok(STATUS + " infra 6");
  assert(Repeater(disk).cli(STATUS) == "advert p1* client=off infra=1/6h storage=ok");
  auto& bytes = disk.files.at("/advert.bin");
  const string valid = bytes;
  for (int i : {0, 3, 5, 12, 15, 23}) {
    bytes = valid;
    bytes[i] ^= 1;
    assert(Repeater(disk).cli(STATUS) == "advert p1* client=off infra=1/12h storage=backup");
  }
  // Double allowance without a window or unknown bits, both with a valid checksum.
  for (uint8_t option : {4, 0xff}) {
    bytes = valid;
    bytes[6] = option;
    Utils::sha256((uint8_t*)bytes.data() + 16, 8, (const uint8_t*)bytes.data(), 16);
    assert(Repeater(disk).cli(STATUS) == "advert p1* client=off infra=1/12h storage=backup");
  }
  // A bucket needs both capacity and refill time, or neither.
  for (int i : {8, 11, 12, 15}) {
    bytes = valid;
    bytes[i] = 0;
    Utils::sha256((uint8_t*)bytes.data() + 16, 8, (const uint8_t*)bytes.data(), 16);
    assert(Repeater(disk).cli(STATUS) == "advert p1* client=off infra=1/12h storage=backup");
  }
  // A damaged primary must not replace the good backup during another save.
  fallback.error(STATUS + " infra 12");
  Repeater repair(disk);
  repair.ok(STATUS + " client 6");
  assert(Repeater(disk).cli(STATUS) == "advert p1* client=2/6h infra=1/12h storage=ok");
  disk.files.at("/advert.bin").resize(8);
  disk.files.at("/advert.bak").push_back(0);
  Repeater damaged(disk);
  assert(damaged.cli(STATUS) == "advert p1* client=off infra=off storage=error");
  assert(damaged.adverts.allow(p, hardware) && damaged.adverts.allow(p, hardware));
  damaged.ok(STATUS + " client 12");
  assert(Repeater(disk).cli(STATUS) == "advert p1* client=2/12h infra=off storage=ok");
}
} // namespace

int main() {
  routing();
  timeWindows();
  liveStats();
  activeRounding();
  saturatedSlice();
  commandsAndProfiles();
  remoteProfileChanges();
  remoteRuleRollback();
  quotasAndMigration();
  manualResets();
  sharedBuckets();
  defaultBurstLimits();
  burstSettings();
  recovery();
  printf("Advert throttle tests passed (sizeof(AdvertThrottle)=%zu)\n", sizeof(AdvertThrottle));
}
