// Matter onboarding codes (host-testable): the 11-digit manual code and the QR payload, as laid out in the
// Matter specification's onboarding payload chapter.
#pragma once
#include <cstdint>
#include <string>

namespace payload {
constexpr uint32_t MAX_PASSCODE = 99999998;
constexpr uint16_t MAX_DISCRIMINATOR = 0xFFF;
constexpr uint8_t DISCOVERY_BLE = 2;  // rendezvous capabilities bit mask

// The specification forbids trivially guessable passcodes.
inline bool valid_passcode(uint32_t p) {
  return p >= 1 && p <= MAX_PASSCODE && p % 11111111 != 0 && p != 12345678 && p != 87654321;
}

inline char verhoeff_digit(const std::string &digits) {
  static const uint8_t d[10][10] = {{0, 1, 2, 3, 4, 5, 6, 7, 8, 9}, {1, 2, 3, 4, 0, 6, 7, 8, 9, 5},
                                    {2, 3, 4, 0, 1, 7, 8, 9, 5, 6}, {3, 4, 0, 1, 2, 8, 9, 5, 6, 7},
                                    {4, 0, 1, 2, 3, 9, 5, 6, 7, 8}, {5, 9, 8, 7, 6, 0, 4, 3, 2, 1},
                                    {6, 5, 9, 8, 7, 1, 0, 4, 3, 2}, {7, 6, 5, 9, 8, 2, 1, 0, 4, 3},
                                    {8, 7, 6, 5, 9, 3, 2, 1, 0, 4}, {9, 8, 7, 6, 5, 4, 3, 2, 1, 0}};
  static const uint8_t p[8][10] = {{0, 1, 2, 3, 4, 5, 6, 7, 8, 9}, {1, 5, 7, 6, 2, 8, 3, 0, 9, 4},
                                   {5, 8, 0, 3, 7, 9, 6, 1, 4, 2}, {8, 9, 1, 6, 0, 4, 3, 5, 2, 7},
                                   {9, 4, 5, 3, 1, 2, 6, 8, 7, 0}, {4, 2, 8, 6, 5, 7, 3, 9, 0, 1},
                                   {2, 7, 9, 3, 8, 0, 6, 4, 1, 5}, {7, 0, 4, 6, 9, 1, 3, 2, 5, 8}};
  static const uint8_t inverse[10] = {0, 4, 3, 2, 1, 5, 6, 7, 8, 9};
  uint8_t c = 0;
  for (size_t i = 0; i < digits.size(); i++)
    c = d[c][p[(i + 1) % 8][digits[digits.size() - 1 - i] - '0']];
  return static_cast<char>('0' + inverse[c]);
}

inline std::string padded(uint32_t value, size_t width) {
  std::string s = std::to_string(value);
  return s.size() < width ? std::string(width - s.size(), '0') + s : s;
}

// Short form (standard commissioning flow): it carries only the top 4 bits of the discriminator.
inline std::string manual_code(uint32_t passcode, uint16_t discriminator) {
  const uint32_t short_disc = discriminator >> 8;
  std::string code = padded(short_disc >> 2, 1);
  code += padded(((short_disc & 3) << 14) | (passcode & 0x3FFF), 5);
  code += padded(passcode >> 14, 4);
  return code + verhoeff_digit(code);
}

// 88 bits, least significant first: version(3) VID(16) PID(16) flow(2) discovery(8) discriminator(12)
// passcode(27) padding(4), then Base38: three bytes become five characters, two become four.
inline std::string qr_payload(uint16_t vendor, uint16_t product, uint16_t discriminator, uint32_t passcode) {
  uint8_t bits[11] = {};
  size_t offset = 0;
  const auto put = [&](uint32_t value, size_t length) {
    for (size_t i = 0; i < length; i++, offset++)
      bits[offset / 8] |= ((value >> i) & 1) << (offset % 8);
  };
  put(0, 3);
  put(vendor, 16);
  put(product, 16);
  put(0, 2);
  put(DISCOVERY_BLE, 8);
  put(discriminator, 12);
  put(passcode, 27);
  static const char *const alphabet = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ-.";
  std::string out = "MT:";
  for (size_t at = 0; at < sizeof(bits); at += 3) {
    const size_t count = sizeof(bits) - at < 3 ? sizeof(bits) - at : 3;
    uint32_t value = 0;
    for (size_t i = 0; i < count; i++)
      value |= static_cast<uint32_t>(bits[at + i]) << (8 * i);
    for (size_t i = 0; i < (count == 3 ? 5u : count == 2 ? 4u : 2u); i++, value /= 38)
      out += alphabet[value % 38];
  }
  return out;
}
}  // namespace payload
