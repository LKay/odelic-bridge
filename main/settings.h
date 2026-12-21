// Stored settings (plain data, host-testable).
#pragma once
#include <cstddef>
#include <cstdint>

constexpr size_t MAX_FIXTURES = 10;
constexpr size_t MAX_CA_CERT = 3500;    // PEM bytes, stored separately from AppConfig
constexpr uint8_t FIXTURE_UNIT = 0;     // Odelic unit number addressed in setting commands
constexpr uint32_t CONFIG_VERSION = 4;  // other versions are discarded on load

enum class WifiSecurity : uint8_t { OPEN, PERSONAL, ENTERPRISE_PEAP, ENTERPRISE_TTLS };

struct FixtureConfig {
  bool used;
  // The reserved fields are unused (an old per-fixture name and Matter endpoint). They stay so that the stored layout,
  // and with it CONFIG_VERSION, is unchanged and an update keeps the saved settings.
  char reserved_name[25];
  uint8_t addr[6];      // BLE address, least significant byte first (NimBLE order)
  uint8_t addr_random;  // address type, taken from the scan
  uint16_t reserved_endpoint_id;
};

struct AppConfig {
  uint32_t version;
  char lighting_id[9];
  char wifi_ssid[33];
  WifiSecurity wifi_security;
  char wifi_pass[65];
  char wifi_user[65];      // enterprise only
  char wifi_identity[65];  // enterprise outer identity; empty = username
  // Unused. The colour range used to be a setting; it is now the constants KELVIN_WARM/KELVIN_COOL in protocol.h. The
  // two fields stay so the stored layout, and with it CONFIG_VERSION, is unchanged and a firmware update keeps the
  // saved settings.
  uint16_t reserved_kelvin[2]{};
  FixtureConfig fixtures[MAX_FIXTURES];
};

// MQTT firmware only. Stored under its own NVS keys, apart from AppConfig, so that the Matter firmware (which
// ignores them) never rewrites them and a switch between the two firmwares keeps both sets of settings.
enum class MqttTls : uint8_t { OFF, SERVER, CLIENT_CERT };  // plain TCP; TLS verifying the broker; TLS + client cert
constexpr uint32_t MQTT_CONFIG_VERSION = 1;                 // other versions are discarded on load
constexpr uint16_t MQTT_PORT_PLAIN = 1883, MQTT_PORT_TLS = 8883;  // IANA registered ports

struct MqttConfig {
  uint32_t version;
  char host[65];  // empty = MQTT not configured
  uint16_t port;  // 0 = the default for the TLS mode
  char user[65];
  char pass[65];
  MqttTls tls;
};

inline bool is_enterprise(WifiSecurity s) {
  return s == WifiSecurity::ENTERPRISE_PEAP || s == WifiSecurity::ENTERPRISE_TTLS;
}
