// MQTT message formats for Home Assistant (host-testable): MQTT discovery, state and command JSON.
// Home Assistant's "MQTT JSON light" schema: https://www.home-assistant.io/integrations/light.mqtt/#json-schema
#pragma once
#include <cmath>
#include <cstdio>
#include <string>
#include "group.h"
#include "protocol.h"
#include "text.h"

namespace mqtt_payload {
using odelic::protocol::BRIGHTNESS_STEPS;

// Home Assistant brightness is 1-255; the fixtures have 20 steps of 5 %.
inline uint8_t brightness_to_level(int brightness) {
  if (brightness < 1)
    brightness = 1;
  if (brightness > 255)
    brightness = 255;
  return odelic::protocol::quantize(brightness / 255.0f);
}
inline int level_to_brightness(uint8_t level) {
  return static_cast<int>(std::lround(level * 255.0f / BRIGHTNESS_STEPS));
}

// ---- commands: {"state":"ON","brightness":128,"color_temp":300} (any subset; Home Assistant adds spaces) ----
struct Command {
  bool has_state = false, on = false;
  bool has_brightness = false;
  int brightness = 0;
  bool has_color = false;
  int mireds = 0;
};

// Position of the value that follows "key": in a flat JSON object, or npos.
inline size_t value_start(const std::string &json, const char *key) {
  const std::string quoted = std::string("\"") + key + "\"";
  size_t at = json.find(quoted);
  if (at == std::string::npos)
    return at;
  at = json.find(':', at + quoted.size());
  if (at == std::string::npos)
    return at;
  at = json.find_first_not_of(" \t\r\n", at + 1);
  return at;
}

inline bool json_number(const std::string &json, const char *key, int &out) {
  const size_t at = value_start(json, key);
  if (at == std::string::npos)
    return false;
  const char *begin = json.c_str() + at;
  char *end = nullptr;
  const double value = std::strtod(begin, &end);
  if (end == begin)
    return false;
  out = static_cast<int>(std::lround(value));
  return true;
}

inline Command parse_command(const std::string &json) {
  Command c;
  const size_t state = value_start(json, "state");
  if (state != std::string::npos && json[state] == '"') {
    const std::string word = json.substr(state + 1, 3);
    if (word.compare(0, 2, "ON") == 0 || word.compare(0, 2, "on") == 0) {
      c.has_state = true;
      c.on = true;
    } else if (word == "OFF" || word == "off") {
      c.has_state = true;
      c.on = false;
    }
  }
  c.has_brightness = json_number(json, "brightness", c.brightness);
  c.has_color = json_number(json, "color_temp", c.mireds) && c.mireds > 0;
  return c;
}

// ---- state: published retained on every confirmed change ----
inline std::string state_json(const odelic::protocol::Status &s) {
  if (!s.known)
    return "";
  std::string out = std::string("{\"state\":\"") + (s.on ? "ON" : "OFF") + "\"";
  // Power-only readback carries no colour or brightness: leave them out so Home Assistant keeps the last values.
  if (s.levels) {
    const uint8_t level = BRIGHTNESS_STEPS - s.dimming;
    out += ",\"color_mode\":\"color_temp\",\"brightness\":" + std::to_string(level_to_brightness(level)) +
           ",\"color_temp\":" + std::to_string(odelic::protocol::step_to_mireds(s.color));
  }
  return out + "}";
}

// ---- one proxy light for all fixtures ----
// The fixtures are not exposed one by one. Home Assistant sees a single light that controls every configured fixture
// together, because the fixtures share one lighting ID and are normally used as one group.
struct Topics {
  std::string base;                                        // "odelic/<id>"
  std::string status() const { return base + "/status"; }  // the bridge: online / offline (last will)
  std::string set() const { return base + "/light/set"; }
  std::string state() const { return base + "/light/state"; }
  std::string available() const { return base + "/light/available"; }  // at least one fixture is reachable
};

inline std::string bridge_identifier(const std::string &id) { return "odelic_bridge_" + id; }

// The device every entity belongs to: one device, no per-fixture devices.
inline std::string device_json(const std::string &id) {
  return "{\"identifiers\":[" + text::json_string(bridge_identifier(id)) +
         "],\"name\":\"Odelic MQTT Bridge\",\"manufacturer\":\"ODELIC\",\"model\":\"MQTT bridge\"}";
}

inline std::string light_config(const Topics &t, const std::string &id) {
  const std::string uid = bridge_identifier(id) + "_light";
  return "{\"name\":\"Lights\",\"unique_id\":" + text::json_string(uid) +
         ",\"schema\":\"json\",\"command_topic\":" + text::json_string(t.set()) +
         ",\"state_topic\":" + text::json_string(t.state()) +
         ",\"availability_mode\":\"all\",\"availability\":[{\"topic\":" + text::json_string(t.status()) +
         "},{\"topic\":" + text::json_string(t.available()) +
         "}],\"brightness\":true,\"supported_color_modes\":[\"color_temp\"],\"min_kelvin\":" +
         std::to_string(odelic::protocol::KELVIN_WARM) +
         ",\"max_kelvin\":" + std::to_string(odelic::protocol::KELVIN_COOL) + ",\"device\":" + device_json(id) + "}";
}

// The bridge's connection state, also a diagnostic entity inside the same device.
inline std::string bridge_config(const Topics &t, const std::string &id) {
  return "{\"name\":\"Connection\",\"unique_id\":" + text::json_string(bridge_identifier(id) + "_connection") +
         ",\"device_class\":\"connectivity\",\"entity_category\":\"diagnostic\",\"state_topic\":" +
         text::json_string(t.status()) +
         ",\"payload_on\":\"online\",\"payload_off\":\"offline\",\"device\":" + device_json(id) + "}";
}

inline std::string mac_hex(const uint8_t addr[6]) {
  char out[13];
  // Stored least significant byte first (NimBLE order); the printed address is the reverse.
  snprintf(out, sizeof(out), "%02x%02x%02x%02x%02x%02x", addr[5], addr[4], addr[3], addr[2], addr[1], addr[0]);
  return out;
}

}  // namespace mqtt_payload
