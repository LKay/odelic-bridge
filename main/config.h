#pragma once
#include <string>
#include <esp_err.h>
#include "settings.h"

extern AppConfig g_config;
inline bool fixture_configured(size_t slot) { return g_config.fixtures[slot].used; }

enum class SetupRequest : uint8_t { NONE, HOTSPOT, NETWORK };

void config_load();
esp_err_t config_save();  // saves g_config
esp_err_t config_save(const AppConfig &config);
std::string config_load_ca();                      // empty when none is stored
esp_err_t config_save_ca(const std::string &pem);  // empty removes it
// MQTT firmware: settings and PEM files, in NVS keys of their own (see MqttConfig).
enum class MqttPem { CA, CLIENT_CERT, CLIENT_KEY };
MqttConfig config_load_mqtt();
esp_err_t config_save_mqtt(const MqttConfig &config);
std::string config_load_mqtt_pem(MqttPem which);                        // empty when none is stored
esp_err_t config_save_mqtt_pem(MqttPem which, const std::string &pem);  // empty removes it
bool config_complete();                                                 // lighting ID and at least one fixture
void config_request_setup(SetupRequest request);                        // next boot enters setup mode
SetupRequest config_take_setup_request();                               // reads and clears the request
