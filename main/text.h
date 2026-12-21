// Pure string helpers for the setup form (host-testable).
#pragma once
#include <cstdint>
#include <cstdio>
#include <map>
#include <string>

namespace text {
inline int hex(char c) {
  if (c >= '0' && c <= '9')
    return c - '0';
  if (c >= 'a' && c <= 'f')
    return c - 'a' + 10;
  if (c >= 'A' && c <= 'F')
    return c - 'A' + 10;
  return -1;
}
inline std::string url_decode(const std::string &in) {
  std::string out;
  for (size_t i = 0; i < in.size(); i++) {
    if (in[i] == '+') {
      out += ' ';
    } else if (in[i] == '%' && i + 2 < in.size() && hex(in[i + 1]) >= 0 && hex(in[i + 2]) >= 0) {
      out += static_cast<char>(hex(in[i + 1]) * 16 + hex(in[i + 2]));
      i += 2;
    } else {
      out += in[i];
    }
  }
  return out;
}
inline std::map<std::string, std::string> parse_form(const std::string &body) {
  std::map<std::string, std::string> out;
  size_t start = 0;
  while (start < body.size()) {
    size_t end = body.find('&', start);
    if (end == std::string::npos)
      end = body.size();
    const std::string pair = body.substr(start, end - start);
    const size_t eq = pair.find('=');
    if (eq != std::string::npos)
      out[url_decode(pair.substr(0, eq))] = url_decode(pair.substr(eq + 1));
    start = end + 1;
  }
  return out;
}
inline std::string html_escape(const std::string &in) {
  std::string out;
  for (char c : in) {
    if (c == '&')
      out += "&amp;";
    else if (c == '<')
      out += "&lt;";
    else if (c == '>')
      out += "&gt;";
    else if (c == '"')
      out += "&quot;";
    else if (c == '\'')
      out += "&#39;";
    else
      out += c;
  }
  return out;
}
// "AA:BB:CC:DD:EE:FF" -> addr[0]=FF ... addr[5]=AA
inline bool parse_mac(const std::string &s, uint8_t addr[6]) {
  if (s.size() != 17)
    return false;
  for (int i = 0; i < 6; i++) {
    const int hi = hex(s[i * 3]), lo = hex(s[i * 3 + 1]);
    if (hi < 0 || lo < 0 || (i < 5 && s[i * 3 + 2] != ':' && s[i * 3 + 2] != '-'))
      return false;
    addr[5 - i] = hi * 16 + lo;
  }
  return true;
}
inline std::string format_mac(const uint8_t a[6]) {
  char s[18];
  snprintf(s, sizeof(s), "%02X:%02X:%02X:%02X:%02X:%02X", a[5], a[4], a[3], a[2], a[1], a[0]);
  return s;
}
inline bool parse_number(const std::string &s, long min, long max, long &out) {
  if (s.empty() || s.size() > 6)
    return false;
  long v = 0;
  for (char c : s) {
    if (c < '0' || c > '9')
      return false;
    v = v * 10 + c - '0';
  }
  if (v < min || v > max)
    return false;
  out = v;
  return true;
}
inline bool valid_lighting_id(const std::string &s) {
  return s.size() == 8 && s.find_first_not_of("0123456789") == std::string::npos;
}
// Address prefix observed on Odelic fixtures (see docs/runtime-setup.md). addr is in NimBLE order.
inline bool odelic_address(const uint8_t addr[6]) { return addr[5] == 0xEC && addr[4] == 0xC5 && addr[3] == 0x7F; }
inline std::string json_string(const std::string &in) {
  std::string out = "\"";
  for (unsigned char c : in) {
    if (c == '"' || c == '\\')
      out += '\\', out += c;
    else
      out += (c >= 0x20 && c < 0x7f) ? static_cast<char>(c) : '?';
  }
  return out + "\"";
}
// Rejects form posts made by other websites. Browsers send Origin with a post; it must be this page. The Host must
// be an IPv4 address or the device's own name, so a foreign domain pointed at this address (DNS rebinding) fails too.
inline bool same_site(const std::string &host, const std::string &origin) {
  const std::string name = host.substr(0, host.find(':'));
  const bool ipv4 = !name.empty() && name.find_first_not_of("0123456789.") == std::string::npos;
  const bool own =
      name.rfind("odelic-", 0) == 0 && (name.find('.') == std::string::npos || name.find(".local") == name.find('.'));
  return (ipv4 || own) && (origin.empty() || origin == "http://" + host);
}
}  // namespace text
