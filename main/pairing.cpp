#include "pairing.h"
#include <cstring>
#include <bootloader_random.h>
#include <esp_err.h>
#include <esp_random.h>
#include <nvs.h>
#include <sdkconfig.h>
#include <crypto/CHIPCryptoPAL.h>
#include <platform/CommissionableDataProvider.h>
#include "matter_payload.h"

static const char *NS = "odelic_pair";  // separate from the settings, so a layout change keeps the code
static constexpr uint32_t ITERATIONS = chip::Crypto::kSpake2p_Min_PBKDF_Iterations;

struct Stored {
  uint32_t passcode;
  uint16_t discriminator;
  uint8_t salt[chip::Crypto::kSpake2p_Max_PBKDF_Salt_Length];
};
static Stored s_data;

static bool valid(const Stored &s) {
  return payload::valid_passcode(s.passcode) && s.discriminator <= payload::MAX_DISCRIMINATOR;
}

static Stored generate() {
  Stored s = {};
  // The radios are not running yet, so mix in the bootloader RNG source explicitly.
  bootloader_random_enable();
  do
    s.passcode = esp_random() & 0x7FFFFFF;  // 27 bits; out-of-range values are drawn again
  while (!payload::valid_passcode(s.passcode));
  s.discriminator = esp_random() & payload::MAX_DISCRIMINATOR;
  esp_fill_random(s.salt, sizeof(s.salt));
  bootloader_random_disable();
  return s;
}

void pairing_load() {
  nvs_handle_t h;
  ESP_ERROR_CHECK(nvs_open(NS, NVS_READWRITE, &h));
  size_t size = sizeof(s_data);
  const esp_err_t err = nvs_get_blob(h, "data", &s_data, &size);
  if (err != ESP_OK || size != sizeof(s_data) || !valid(s_data)) {
    s_data = generate();
    ESP_ERROR_CHECK(nvs_set_blob(h, "data", &s_data, sizeof(s_data)));
    ESP_ERROR_CHECK(nvs_commit(h));
  }
  nvs_close(h);
}

void pairing_regenerate() {
  nvs_handle_t h;
  ESP_ERROR_CHECK(nvs_open(NS, NVS_READWRITE, &h));
  s_data = generate();
  ESP_ERROR_CHECK(nvs_set_blob(h, "data", &s_data, sizeof(s_data)));
  ESP_ERROR_CHECK(nvs_commit(h));
  nvs_close(h);
}

std::string pairing_manual_code() { return payload::manual_code(s_data.passcode, s_data.discriminator); }

std::string pairing_qr_payload() {
  return payload::qr_payload(CONFIG_DEVICE_VENDOR_ID, CONFIG_DEVICE_PRODUCT_ID, s_data.discriminator, s_data.passcode);
}

namespace {
class Provider : public chip::DeviceLayer::CommissionableDataProvider {
 public:
  CHIP_ERROR GetSetupDiscriminator(uint16_t &out) override {
    out = s_data.discriminator;
    return CHIP_NO_ERROR;
  }
  CHIP_ERROR SetSetupDiscriminator(uint16_t) override { return CHIP_ERROR_NOT_IMPLEMENTED; }
  CHIP_ERROR GetSpake2pIterationCount(uint32_t &out) override {
    out = ITERATIONS;
    return CHIP_NO_ERROR;
  }
  CHIP_ERROR GetSpake2pSalt(chip::MutableByteSpan &out) override {
    if (out.size() < sizeof(s_data.salt))
      return CHIP_ERROR_BUFFER_TOO_SMALL;
    memcpy(out.data(), s_data.salt, sizeof(s_data.salt));
    out.reduce_size(sizeof(s_data.salt));
    return CHIP_NO_ERROR;
  }
  // Derived from the passcode when Matter asks, which is after its crypto layer is ready.
  CHIP_ERROR GetSpake2pVerifier(chip::MutableByteSpan &out, size_t &length) override {
    length = chip::Crypto::kSpake2p_VerifierSerialized_Length;
    if (out.size() < length)
      return CHIP_ERROR_BUFFER_TOO_SMALL;
    chip::Crypto::Spake2pVerifier verifier;
    const CHIP_ERROR err = verifier.Generate(ITERATIONS, chip::ByteSpan(s_data.salt), s_data.passcode);
    return err == CHIP_NO_ERROR ? verifier.Serialize(out) : err;
  }
  CHIP_ERROR GetSetupPasscode(uint32_t &out) override {
    out = s_data.passcode;
    return CHIP_NO_ERROR;
  }
  CHIP_ERROR SetSetupPasscode(uint32_t) override { return CHIP_ERROR_NOT_IMPLEMENTED; }
};
}  // namespace

chip::DeviceLayer::CommissionableDataProvider *pairing_provider() {
  static Provider provider;
  return &provider;
}
