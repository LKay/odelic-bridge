// Host build of the real page and form validation, driven by serve.py.
// Usage: render setup|normal [message] [matter|mqtt|zigbee]; saved form bodies (if any) are read from stdin, one per
// line.
#include <cstdio>
#include <iostream>
#include <string>
#include "form.h"
#include "matter_payload.h"

int main(int argc, char **argv) {
  const bool normal = argc > 1 && std::string(argv[1]) == "normal";
  AppConfig config{};
  std::string message = argc > 2 ? argv[2] : "";
  const bool mqtt = argc > 3 && std::string(argv[3]) == "mqtt";
  const bool zigbee = argc > 3 && std::string(argv[3]) == "zigbee";
  MqttConfig mqtt_config{};
  std::string ca, mqtt_ca, mqtt_cert;
  bool key_saved = false;
  int status = 0;
  // One saved form body per line, replayed in order so that "blank keeps saved" works as on the device.
  for (std::string body; std::getline(std::cin, body);) {
    form::Fields fields = text::parse_form(body);
    const form::Result result = form::apply(fields, config);
    const form::MqttResult mqtt_result = form::apply_mqtt(fields, mqtt_config, key_saved);
    status = result.error.empty() && (!mqtt || mqtt_result.error.empty()) ? 0 : 1;
    if (status) {
      message = result.error.empty() ? mqtt_result.error : result.error;
    } else {
      config = result.config;
      ca = result.ca;
      if (mqtt) {
        mqtt_config = mqtt_result.config;
        mqtt_ca = mqtt_result.ca;
        mqtt_cert = mqtt_result.cert;
        key_saved = mqtt_result.keep_key || !mqtt_result.key.empty();
      }
    }
  }
  // A sample code. The device draws the QR here and generates its own code on first boot.
  const uint32_t passcode = 31415926;
  const std::string pairing =
      "<p><em>Preview: sample code. The device shows its own code and QR.</em></p>" +
      form::code_text(payload::manual_code(passcode, 1234), payload::qr_payload(0xFFF1, 0x8000, 1234, passcode));
  form::PageState state{normal, ca, message, mqtt ? "" : pairing};
  state.version = "0.0.1 (preview)";
  if (zigbee) {  // the device shows the network it is on and a progress line instead of a code
    state.pairing = "<p><em>Preview: sample status.</em></p><p>Zigbee network: not on a Zigbee network yet</p>"
                    "<p id=\"pairmsg\"></p>";
    state.zigbee = true;
  }
  if (mqtt) {
    state.mqtt = &mqtt_config;
    state.mqtt_ca = mqtt_ca;
    state.mqtt_cert = mqtt_cert;
    state.mqtt_key_saved = key_saved;
  }
  fputs(form::page(config, state).c_str(), stdout);
  return status;
}
