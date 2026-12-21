#include <cassert>
#include <cstdio>
#include <cstring>
#include "../main/ble_share.h"
#include "../main/button.h"
#include "../main/form.h"
#include "../main/group.h"
#include "../main/matter_payload.h"
#include "../main/mqtt_payload.h"
#include "../main/protocol.h"
#include "../main/text.h"
#include "../main/zigbee_payload.h"
using namespace odelic::protocol;
int main() {
  assert(matter_to_level(1) == 1 && matter_to_level(254) == 20 && matter_to_level(127) == 10);
  for (int l = 1; l <= 20; l++)
    assert(matter_to_level(level_to_matter(l)) == l);
  for (int s = 0; s <= 20; s++)
    assert(mireds_to_step(step_to_mireds(s)) == s && kelvin_to_step(step_to_kelvin(s)) == s);
  assert(mireds_to_step(500) == 0 && mireds_to_step(100) == COLOR_STEP_MAX);
  assert(step_to_kelvin(0) == KELVIN_WARM && step_to_kelvin(COLOR_STEP_MAX) == KELVIN_COOL);
  Status off{true, false, false, POWER_OFF_LEVEL, POWER_OFF_LEVEL};
  assert(plan(off, {Kind::LIGHT, true, 10, 0, false}).action == Action::POWER_ON);
  Status on{true, true, true, 5, 0};
  Plan p = plan(on, {Kind::LIGHT, true, 10, 0, false});
  assert(p.action == Action::SET && p.color == 5 && p.dimming == 10);
  uint8_t a[6];
  assert(text::parse_mac("AA:BB:CC:DD:EE:0f", a) && a[0] == 0x0f && a[5] == 0xAA);
  assert(text::format_mac(a) == "AA:BB:CC:DD:EE:0F");
  assert(!text::parse_mac("AA:BB", a) && !text::parse_mac("GG:BB:CC:DD:EE:FF", a));
  auto f = text::parse_form("name0=Living+room&mac0=AA%3ABB&x=%zz");
  assert(f["name0"] == "Living room" && f["mac0"] == "AA:BB" && f["x"] == "%zz");
  assert(text::html_escape("<\"a'&>") == "&lt;&quot;a&#39;&amp;&gt;");
  assert(text::valid_lighting_id("01234567") && !text::valid_lighting_id("1234567a"));
  long n;
  assert(text::parse_number("255", 0, 255, n) && !text::parse_number("256", 0, 255, n) &&
         !text::parse_number("-1", 0, 255, n));
  using button::Gesture;
  assert(button::on_release(100) == Gesture::NONE && button::on_release(3000) == Gesture::HOTSPOT);
  assert(button::on_release(9000) == Gesture::NONE && button::on_release(12000) == Gesture::NONE);
  AppConfig current{};
  form::Fields in{{"security", "1"},
                  {"ssid", "home"},
                  {"pass", "password1"},
                  {"lighting_id", "00010007"},
                  {"macs", "\n ec:c5:7f:01:02:03 \r\n"}};
  form::Result r = form::apply(in, current);
  assert(r.error.empty() && r.config.fixtures[0].used && !r.config.fixtures[1].used);
  assert(text::odelic_address(r.config.fixtures[0].addr));
  // blank password keeps the saved one only for the same network
  AppConfig saved = r.config;
  in["pass"] = "";
  r = form::apply(in, saved);
  assert(r.error.empty() && !strcmp(r.config.wifi_pass, "password1"));
  in["ssid"] = "other";
  assert(!form::apply(in, saved).error.empty());
  in = {{"security", "2"}, {"ssid", "corp"}, {"user", "me"}, {"pass", "x"}, {"ca", "junk"}};
  assert(!form::apply(in, saved).error.empty());
  in["ca"] = "-----BEGIN CERTIFICATE-----\nAA\n-----END CERTIFICATE-----";
  r = form::apply(in, saved);
  assert(r.error.empty() && r.ca.find("BEGIN CERTIFICATE") != std::string::npos);
  in = {{"security", "1"}, {"ssid", ""}};
  r = form::apply(in, saved);
  assert(r.error.empty() && !r.config.wifi_ssid[0] && !r.config.wifi_pass[0]);
  in = {{"security", "0"}, {"ssid", "open"}, {"macs", "not a mac"}};
  assert(!form::apply(in, saved).error.empty());
  in = {{"security", "0"}, {"ssid", "open"}, {"macs", "EC:C5:7F:01:02:03\nec:c5:7f:01:02:03"}};
  assert(!form::apply(in, saved).error.empty());
  assert(text::json_string("a\"b\\\n") == "\"a\\\"b\\\\?\"");
  const std::string normal = form::page(saved, {true, "", "", ""});
  assert(normal.find("name=\"code\"") == std::string::npos && normal.find("Advanced") == std::string::npos);
  assert(text::same_site("192.168.1.100", "http://192.168.1.100") && text::same_site("odelic-AB12.local:80", ""));
  assert(!text::same_site("192.168.1.100", "http://evil.example") && !text::same_site("192.168.1.100", "null"));
  assert(!text::same_site("evil.example", "http://evil.example") && !text::same_site("odelic-x.evil.com", ""));
  AppConfig corp = saved;
  corp.wifi_security = WifiSecurity::ENTERPRISE_PEAP;
  form::copy(corp.wifi_ssid, sizeof(corp.wifi_ssid), "corp");
  form::copy(corp.wifi_user, sizeof(corp.wifi_user), "me");
  in = {{"security", "2"}, {"ssid", "corp"}, {"user", "me"}};
  assert(form::apply(in, corp).error.empty());
  in["ca"] = "-----BEGIN CERTIFICATE-----\r\nAA\r\n-----END CERTIFICATE-----";
  r = form::apply(in, corp);
  assert(r.error.empty() && r.ca == "-----BEGIN CERTIFICATE-----\nAA\n-----END CERTIFICATE-----");
  assert(form::page(corp, {true, r.ca, "", ""}).find(r.ca + "</textarea>") != std::string::npos);
  in["ca"] = "";
  r = form::apply(in, corp);
  assert(r.error.empty() && r.ca.empty());
  // published Matter test values (VID 0xFFF1, PID 0x8000, discriminator 3840, passcode 20202021)
  assert(payload::manual_code(20202021, 3840) == "34970112332");
  assert(payload::qr_payload(0xFFF1, 0x8000, 3840, 20202021) == "MT:Y.K9042C00KA0648G00");
  assert(payload::valid_passcode(1) && payload::valid_passcode(99999998));
  assert(!payload::valid_passcode(0) && !payload::valid_passcode(11111111) && !payload::valid_passcode(12345678));
  assert(!payload::valid_passcode(87654321) && !payload::valid_passcode(99999999));
  assert(form::code_text("34970112332", "MT:X").find("3497-011-2332") != std::string::npos);
  assert(form::page(saved, {true, "", "", ""}).find("name=\"lighting_id\" value=\"00010007\"") != std::string::npos);
  assert(form::page(saved, {false, "", "", ""}).find("name=\"lighting_id\" value=\"00010007\"") != std::string::npos);
  const std::string shown = form::page(saved, {true, "", "", ""});
  assert(shown.find("id=\"pass\" name=\"pass\" value=\"password1\"") != std::string::npos);
  assert(shown.find("id=\"lighting_id\" name=\"lighting_id\" value=\"00010007\"") != std::string::npos);
  assert(shown.find("EC:C5:7F:01:02:03\n</textarea>") != std::string::npos);
  in = {{"security", "0"},
        {"ssid", "open"},
        {"macs", "EC:C5:7F:01:02:04\nEC:C5:7F:01:02:03"},
        {"random", "EC:C5:7F:01:02:04"}};
  r = form::apply(in, saved);
  assert(r.error.empty() && r.config.fixtures[0].addr_random && !r.config.fixtures[1].addr_random);
  // MQTT firmware settings
  MqttConfig mq{};
  in = {{"mqtt_host", "broker.local"}, {"mqtt_tls", "0"}, {"mqtt_user", "u"}, {"mqtt_pass", "p"}};
  form::MqttResult m = form::apply_mqtt(in, mq, false);
  assert(m.error.empty() && !strcmp(m.config.host, "broker.local") && m.config.port == 0);
  assert(!strcmp(m.config.pass, "p"));
  in["mqtt_port"] = "70000";
  assert(!form::apply_mqtt(in, mq, false).error.empty());
  in["mqtt_port"] = "8883";
  in["mqtt_host"] = "mqtt://broker";
  assert(!form::apply_mqtt(in, mq, false).error.empty());
  in["mqtt_host"] = "";  // blank host switches MQTT off
  m = form::apply_mqtt(in, mq, false);
  assert(m.error.empty() && !m.config.host[0]);
  in = {{"mqtt_host", "b"},
        {"mqtt_tls", "2"},
        {"mqtt_cert", "-----BEGIN CERTIFICATE-----\r\nAA\r\n-----END CERTIFICATE-----"}};
  assert(!form::apply_mqtt(in, mq, false).error.empty());  // key missing and none saved
  m = form::apply_mqtt(in, mq, true);                      // a blank key keeps the saved one
  assert(m.error.empty() && m.keep_key && m.cert.find('\r') == std::string::npos);
  in["mqtt_key"] = "-----BEGIN PRIVATE KEY-----\nAA\n-----END PRIVATE KEY-----";
  m = form::apply_mqtt(in, mq, true);
  assert(m.error.empty() && !m.keep_key && !m.key.empty());
  in["mqtt_tls"] = "1";  // no client certificate needed: key and cert are dropped
  m = form::apply_mqtt(in, mq, true);
  assert(m.error.empty() && m.cert.empty() && m.key.empty() && !m.keep_key);
  // The two page variants
  const std::string matter_page = form::page(saved, {true, "", "", "PAIRING"});
  assert(form::page(saved, {true, "", "", "P"}).find("id=\"unpair\"") == std::string::npos);  // done with 7 clicks
  assert(matter_page.find("id=\"pair\"") == std::string::npos &&  // Matter pairing is always on: no button
         matter_page.find("action=\"/pair\"") == std::string::npos);
  assert(matter_page.find("<h2>Matter pairing") != std::string::npos &&
         matter_page.find("name=\"mqtt_host\"") == std::string::npos);
  mq.port = 8883;
  form::copy(mq.host, sizeof(mq.host), "broker.local");
  form::PageState mqtt_state{true, "", "", ""};
  mqtt_state.mqtt = &mq;
  mqtt_state.mqtt_key_saved = true;
  const std::string mqtt_page = form::page(saved, mqtt_state);
  assert(mqtt_page.find("<h2>Matter pairing") == std::string::npos &&
         mqtt_page.find("id=\"pair\"") == std::string::npos);
  assert(mqtt_page.find("name=\"mqtt_host\" value=\"broker.local\"") != std::string::npos);
  // MQTT takes the place of the pairing section at the top, ahead of Wi-Fi, and has a connection test
  assert(mqtt_page.find("<h2>MQTT</h2>") < mqtt_page.find("<h2>Wi-Fi</h2>") &&
         mqtt_page.find("id=\"mqtttest\"") != std::string::npos);
  assert(mqtt_page.find("<form id=\"settings\"") < mqtt_page.find("<h2>MQTT</h2>"));  // its fields are inside the form
  assert(mqtt_page.find("<h1>Odelic MQTT bridge</h1>") != std::string::npos);
  assert(mqtt_page.find("name=\"mqtt_port\" value=\"8883\"") != std::string::npos);
  assert(mqtt_page.find("name=\"mqtt_key\"") != std::string::npos &&
         mqtt_page.find("PRIVATE KEY") == std::string::npos);
  // MQTT messages for Home Assistant
  for (uint8_t level = 1; level <= odelic::protocol::BRIGHTNESS_STEPS; level++)
    assert(mqtt_payload::brightness_to_level(mqtt_payload::level_to_brightness(level)) == level);
  mqtt_payload::Command cmd =
      mqtt_payload::parse_command("{\"state\": \"ON\", \"brightness\": 128, \"color_temp\": 300}");
  assert(cmd.has_state && cmd.on && cmd.has_brightness && cmd.brightness == 128 && cmd.has_color && cmd.mireds == 300);
  cmd = mqtt_payload::parse_command("{\"state\":\"OFF\"}");
  assert(cmd.has_state && !cmd.on && !cmd.has_brightness && !cmd.has_color);
  cmd = mqtt_payload::parse_command("{\"brightness\":255}");
  assert(!cmd.has_state && cmd.has_brightness && cmd.brightness == 255);
  assert(!mqtt_payload::parse_command("garbage").has_state);
  odelic::protocol::Status st{};
  assert(mqtt_payload::state_json(st).empty());  // nothing confirmed yet
  st.known = true;
  st.on = true;
  assert(mqtt_payload::state_json(st) == "{\"state\":\"ON\"}");  // power-only readback: no colour or brightness
  st.levels = true;
  st.color = 0;
  st.dimming = 0;  // wire dimming 0 = 100 %
  const std::string json = mqtt_payload::state_json(st);
  assert(json.find("\"brightness\":255") != std::string::npos && json.find("\"color_temp\":370") != std::string::npos);
  mqtt_payload::Topics topics{"odelic/odelic-6446"};
  assert(topics.set() == "odelic/odelic-6446/light/set" && topics.state() == "odelic/odelic-6446/light/state");
  const uint8_t addr[6] = {0xe6, 0x52, 0xb3, 0x7f, 0xc5, 0xec};
  assert(mqtt_payload::mac_hex(addr) == "ecc57fb352e6");
  // one light for the whole bridge, inside one device, with no fixture devices
  const std::string light = mqtt_payload::light_config(topics, "odelic-6446");
  assert(light.find("\"unique_id\":\"odelic_bridge_odelic-6446_light\"") != std::string::npos &&
         light.find("\"command_topic\":\"odelic/odelic-6446/light/set\"") != std::string::npos &&
         light.find("\"min_kelvin\":2700") != std::string::npos &&
         light.find("\"max_kelvin\":6500") != std::string::npos &&
         light.find("\"identifiers\":[\"odelic_bridge_odelic-6446\"]") != std::string::npos &&
         light.find("via_device") == std::string::npos);
  const std::string bridge = mqtt_payload::bridge_config(topics, "odelic-6446");
  assert(bridge.find("Odelic MQTT Bridge") != std::string::npos &&
         bridge.find("\"identifiers\":[\"odelic_bridge_odelic-6446\"]") != std::string::npos);
  // the group state: on if any reachable fixture is on; levels from the first fixture that is on
  odelic::protocol::Status fixtures[3] = {};
  bool reachable[3] = {true, true, true}, used[3] = {true, true, false};
  fixtures[0] = {true, false, true, 5, 3};   // known, off, levels
  fixtures[1] = {true, true, true, 12, 10};  // known, on, levels: its levels win
  odelic::Group group = odelic::aggregate(fixtures, reachable, used, 3);
  assert(group.reachable && group.status.known && group.status.on && group.status.color == 12 &&
         group.status.dimming == 10);
  reachable[1] = false;  // that fixture drops out of Bluetooth
  group = odelic::aggregate(fixtures, reachable, used, 3);
  assert(group.reachable && !group.status.on && group.status.color == 5);
  reachable[0] = false;
  assert(!odelic::aggregate(fixtures, reachable, used, 3).reachable);  // nothing reachable: unavailable
  // the tracker: a configured fixture that has not reported yet is left out; an unconfigured one never counts
  odelic::GroupTracker<3> tracker;
  const auto configured = [](size_t slot) { return slot < 2; };
  assert(!tracker.current(configured).reachable);
  group = tracker.update(2, true, fixtures[1], configured);  // slot 2 is not configured
  assert(!group.reachable);
  group = tracker.update(0, true, fixtures[0], configured);
  assert(group.reachable && !group.status.on);
  group = tracker.update(1, true, fixtures[1], configured);
  assert(group.status.on && tracker.current(configured).status.color == 12);
  // seven quick clicks start over; holds, slow clicks and fewer clicks do not
  button::Clicks clicks;
  uint32_t at = 10000;
  for (int i = 0; i < 6; i++, at += 400)
    assert(!clicks.on_release(100, at));
  assert(clicks.on_release(100, at));         // the seventh
  assert(!clicks.on_release(100, at + 400));  // the count starts over
  for (int i = 0; i < 6; i++)
    assert(!clicks.on_release(100, at += 3000));  // too slow: never reaches seven
  assert(!clicks.on_release(100, at + 3000));
  button::Clicks hold;
  for (int i = 0; i < 7; i++)
    assert(!hold.on_release(600, 1000 * (i + 1)));  // a 0.6 s press is not a click
  // Zigbee firmware: how Home Automation values map onto the fixtures
  assert(zigbee_payload::level_to_step(0) == 0 && zigbee_payload::level_to_step(255) == 0);  // not usable levels
  assert(zigbee_payload::level_to_step(1) == 1);
  assert(zigbee_payload::level_to_step(254) == odelic::protocol::BRIGHTNESS_STEPS);
  // what we report reads back as the same step
  for (int level = 1; level <= odelic::protocol::BRIGHTNESS_STEPS; level++)
    assert(zigbee_payload::level_to_step(odelic::protocol::level_to_matter(level)) == level);
  const zigbee_payload::MiredRange range = zigbee_payload::mired_range();
  assert(range.cool < range.warm && range.cool == 154 && range.warm == 370);  // 6500 K and 2700 K
  assert(zigbee_payload::valid_mireds(range.cool) && zigbee_payload::valid_mireds(range.warm));
  assert(!zigbee_payload::valid_mireds(0) && !zigbee_payload::valid_mireds(0xFFFF));
  for (int step = 0; step <= odelic::protocol::COLOR_STEP_MAX; step++)  // a reported colour reads back as the same step
    assert(odelic::protocol::mireds_to_step(odelic::protocol::step_to_mireds(step)) == step);
  char zcl[1 + zigbee_payload::ZCL_STRING_MAX_CHARS];
  assert(zigbee_payload::zcl_string("ODELIC", zcl, sizeof(zcl)) && zcl[0] == 6 && !memcmp(zcl + 1, "ODELIC", 6));
  assert(zigbee_payload::zcl_string("Odelic Light", zcl, sizeof(zcl)) && zcl[0] == 12);
  char tiny[6] = {'x', 'x', 'x', 'x', 'x', 'x'};
  assert(!zigbee_payload::zcl_string("ODELIC", tiny, sizeof(tiny)) && tiny[0] == 'x');  // no room for the length byte
  assert(!zigbee_payload::zcl_string("0123456789012345678901234567890123", zcl, sizeof(zcl)));  // over 32 characters
  // the Zigbee page: joining a network, no code or QR, MQTT section absent
  form::PageState zigbee_state{true, "", "", "NETWORK"};
  zigbee_state.zigbee = true;
  const std::string zigbee_page = form::page(saved, zigbee_state);
  assert(zigbee_page.find("<h1>Odelic Zigbee bridge</h1>") != std::string::npos);
  assert(zigbee_page.find("<h2>Zigbee network</h2>NETWORK") != std::string::npos);
  assert(zigbee_page.find("id=\"pair\"") != std::string::npos && zigbee_page.find("permit-join") != std::string::npos);
  assert(zigbee_page.find("<h2>Matter pairing") == std::string::npos);
  assert(zigbee_page.find("QR code appear") == std::string::npos);
  assert(zigbee_page.find("name=\"mqtt_host\"") == std::string::npos);
  assert(zigbee_page.find("name=\"lighting_id\" value=\"00010007\"") != std::string::npos);
  zigbee_state.matter_running = false;  // setup mode: no pairing button, scanning instead
  assert(form::page(saved, zigbee_state).find("id=\"pair\"") == std::string::npos);
  // the other firmwares' pages did not change
  assert(matter_page.find("<h1>Odelic Matter bridge</h1>") != std::string::npos);
  assert(mqtt_page.find("Zigbee") == std::string::npos);
  // Bluetooth gateway scheduling: which fixture to try next, retry backoff, staleness and release
  {
    namespace share = odelic::share;
    const bool none[4] = {false, false, false, false}, two[4] = {false, true, false, true};
    const bool one[4] = {false, false, true, false};
    assert(share::next_used(none, 4, 0) == 4);  // nothing configured
    assert(share::next_used(two, 4, 0) == 1 && share::next_used(two, 4, 1) == 3);
    assert(share::next_used(two, 4, 3) == 1);                                      // wraps around
    assert(share::next_used(one, 4, 2) == 2 && share::next_used(one, 4, 0) == 2);  // comes back to itself
    uint32_t backoff = share::BACKOFF_START_MS;
    for (int i = 0; i < 8; i++)
      backoff = share::next_backoff_ms(backoff);
    assert(backoff == share::BACKOFF_MAX_MS);  // never above the maximum
    assert(share::next_backoff_ms(2000) == 4000 && share::next_backoff_ms(20000) == 30000);
    assert(!share::stale(1000, 900, 500) && share::stale(1000, 400, 500));
    assert(!share::stale(5, 4294967290u, 100));              // across the 32-bit wrap
    assert(!share::may_release(0, 999999, true, true));      // release mode off
    assert(!share::may_release(10000, 9999, true, true));    // not idle long enough
    assert(!share::may_release(10000, 10000, false, true));  // a fixture has not been read
    assert(!share::may_release(10000, 10000, true, false));  // something is pending
    assert(share::may_release(10000, 10000, true, true));
  }
  puts("all host tests passed");
}
