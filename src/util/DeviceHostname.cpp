#include "DeviceHostname.h"

#include <cstdint>
#include <cstdio>

#if defined(ARDUINO_ARCH_ESP32) && !defined(SIMULATOR)
#include <ESPmDNS.h>
#include <WiFi.h>
#include <esp_mac.h>
#endif

namespace devicehost {

namespace {

// The fork's name, and the only place it now appears in a hostname: the two
// activities that advertise it used to hold a copy each. Spelled as a named
// HOSTNAME constant because host-tests/brand greps for exactly this shape and
// asserts it is PRESENT as well as not saying CrossPoint -- an allowlist alone
// would let a tidy-up rename ship a device that answers to nothing. The
// per-unit suffix is appended below; this is the branded half.
constexpr const char* HOSTNAME = "crossplay";

// Stock CrossPoint's name, kept only as an alias this unit delegates to its
// own address. It is not branding: nothing draws it and no QR code carries it.
// It exists because the official companion app was written against stock
// CrossPoint and still asks for this name by default; without it the app says
// "Reader not found" on a reader that is working perfectly.
constexpr const char* LEGACY_HOSTNAME = "crosspoint";

// FNV-1a over all six MAC bytes, rather than "take the low three".
//
// That shortcut is a coin flip on byte order, and losing it is catastrophic
// and silent: the first three bytes of a MAC are the OUI, identical on every
// unit of the same make. Take the wrong end and EVERY device gets the same
// name -- which is the bug this file exists to fix, reintroduced in the fix.
// ESP.getEfuseMac() returns its bytes reversed relative to esp_read_mac(), so
// there is a real ambiguity here and no reason to bet on it. Hashing all six
// makes the question moot: every byte contributes, whichever end it came from.
uint32_t hashMac(const uint8_t (&mac)[6]) {
  uint32_t h = 2166136261u;
  for (const uint8_t b : mac) {
    h ^= b;
    h *= 16777619u;
  }
  return h;
}

}  // namespace

const char* mdnsName() {
  static std::string name;
  if (!name.empty()) return name.c_str();

#if defined(ARDUINO_ARCH_ESP32) && !defined(SIMULATOR)
  uint8_t mac[6] = {};
  char buf[32];
  // esp_read_mac fills mac[0..5] in the printed order, and reads eFuse rather
  // than the radio, so it works before WiFi starts.
  if (esp_read_mac(mac, ESP_MAC_WIFI_STA) == ESP_OK) {
    std::snprintf(buf, sizeof(buf), "%s-%06x", HOSTNAME, hashMac(mac) & 0xFFFFFFu);
  } else {
    // Losing the MAC is not a reason to have no name: fall back to the old
    // fixed one, which is exactly as collision-prone as it always was and no
    // worse than refusing to advertise at all.
    std::snprintf(buf, sizeof(buf), "%s", HOSTNAME);
  }
  name = buf;
#else
  // No eFuse on the host or the simulator. A fixed, representative value keeps
  // rendered screenshots deterministic AND shows the real SHAPE of the name --
  // a bare "crossplay" here would have hidden the extra seven characters from
  // every render and every host test that measures one.
  name = std::string(HOSTNAME) + "-a1b2c3";
#endif
  return name.c_str();
}

bool addLegacyHostname() {
#if defined(ARDUINO_ARCH_ESP32) && !defined(SIMULATOR)
  // The address a client on this interface would reach. In AP mode localIP()
  // is 0.0.0.0 and the hotspot address is the one to publish; in STA mode the
  // DHCP lease is. Read at call time: the address is not known until the
  // interface is up, which is why this cannot be a one-time setup call.
  IPAddress ip = WiFi.localIP();
  if (static_cast<uint32_t>(ip) == 0) ip = WiFi.softAPIP();
  if (static_cast<uint32_t>(ip) == 0) return false;

  mdns_ip_addr_t addr = {};
  addr.addr.type = ESP_IPADDR_TYPE_V4;
  addr.addr.u_addr.ip4.addr = ESP_IP4TOADDR(ip[0], ip[1], ip[2], ip[3]);
  addr.next = nullptr;

  // A delegated hostname, not a second call to MDNS.begin(): the unique name
  // stays the host's own name and this is answered beside it. MDNS.end()
  // frees the delegation, so every begin-then-add pair is independent.
  return mdns_delegate_hostname_add(LEGACY_HOSTNAME, &addr) == ESP_OK;
#else
  return false;
#endif
}

}  // namespace devicehost
