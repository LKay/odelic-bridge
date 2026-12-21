#include "config.h"
#include <cstring>
#include <nvs.h>

AppConfig g_config;
static const char *NS = "odelic_cfg";

void config_load() {
  nvs_handle_t h;
  ESP_ERROR_CHECK(nvs_open(NS, NVS_READWRITE, &h));
  size_t size = sizeof(g_config);
  if (nvs_get_blob(h, "config", &g_config, &size) != ESP_OK || size != sizeof(g_config) ||
      g_config.version != CONFIG_VERSION) {
    g_config = AppConfig{};
    g_config.version = CONFIG_VERSION;
  }
  nvs_close(h);
}

esp_err_t config_save() { return config_save(g_config); }

esp_err_t config_save(const AppConfig &config) {
  nvs_handle_t h;
  esp_err_t err = nvs_open(NS, NVS_READWRITE, &h);
  if (err != ESP_OK)
    return err;
  err = nvs_set_blob(h, "config", &config, sizeof(config));
  if (err == ESP_OK)
    err = nvs_commit(h);
  nvs_close(h);
  return err;
}

bool config_complete() {
  if (strlen(g_config.lighting_id) != 8)
    return false;
  for (const auto &f : g_config.fixtures)
    if (f.used)
      return true;
  return false;
}

static std::string load_pem(const char *key) {
  nvs_handle_t h;
  if (nvs_open(NS, NVS_READONLY, &h) != ESP_OK)
    return "";
  size_t size = 0;
  std::string pem;
  if (nvs_get_blob(h, key, nullptr, &size) == ESP_OK && size > 0 && size <= MAX_CA_CERT) {
    pem.resize(size);
    if (nvs_get_blob(h, key, &pem[0], &size) != ESP_OK)
      pem.clear();
  }
  nvs_close(h);
  return pem;
}

static esp_err_t save_pem(const char *key, const std::string &pem) {
  nvs_handle_t h;
  esp_err_t err = nvs_open(NS, NVS_READWRITE, &h);
  if (err != ESP_OK)
    return err;
  if (pem.empty()) {
    err = nvs_erase_key(h, key);
    if (err == ESP_ERR_NVS_NOT_FOUND)
      err = ESP_OK;
  } else {
    err = nvs_set_blob(h, key, pem.data(), pem.size());
  }
  if (err == ESP_OK)
    err = nvs_commit(h);
  nvs_close(h);
  return err;
}

std::string config_load_ca() { return load_pem("ca"); }
esp_err_t config_save_ca(const std::string &pem) { return save_pem("ca", pem); }

static const char *mqtt_pem_key(MqttPem which) {
  return which == MqttPem::CA ? "mqtt_ca" : which == MqttPem::CLIENT_CERT ? "mqtt_cert" : "mqtt_key";
}
std::string config_load_mqtt_pem(MqttPem which) { return load_pem(mqtt_pem_key(which)); }
esp_err_t config_save_mqtt_pem(MqttPem which, const std::string &pem) { return save_pem(mqtt_pem_key(which), pem); }

MqttConfig config_load_mqtt() {
  MqttConfig config{};
  nvs_handle_t h;
  if (nvs_open(NS, NVS_READONLY, &h) != ESP_OK)
    return config;
  size_t size = sizeof(config);
  if (nvs_get_blob(h, "mqtt", &config, &size) != ESP_OK || size != sizeof(config) ||
      config.version != MQTT_CONFIG_VERSION)
    config = MqttConfig{};
  nvs_close(h);
  config.version = MQTT_CONFIG_VERSION;
  return config;
}

esp_err_t config_save_mqtt(const MqttConfig &config) {
  nvs_handle_t h;
  esp_err_t err = nvs_open(NS, NVS_READWRITE, &h);
  if (err != ESP_OK)
    return err;
  err = nvs_set_blob(h, "mqtt", &config, sizeof(config));
  if (err == ESP_OK)
    err = nvs_commit(h);
  nvs_close(h);
  return err;
}

void config_request_setup(SetupRequest request) {
  nvs_handle_t h;
  if (nvs_open(NS, NVS_READWRITE, &h) != ESP_OK)
    return;
  nvs_set_u8(h, "setup", static_cast<uint8_t>(request));
  nvs_commit(h);
  nvs_close(h);
}

SetupRequest config_take_setup_request() {
  nvs_handle_t h;
  if (nvs_open(NS, NVS_READWRITE, &h) != ESP_OK)
    return SetupRequest::NONE;
  uint8_t v = 0;
  nvs_get_u8(h, "setup", &v);
  if (v) {
    nvs_erase_key(h, "setup");
    nvs_commit(h);
  }
  nvs_close(h);
  return v <= static_cast<uint8_t>(SetupRequest::NETWORK) ? static_cast<SetupRequest>(v) : SetupRequest::NONE;
}
