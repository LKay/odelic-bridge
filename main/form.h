// Setup page rendering and form validation (host-testable).
#pragma once
#include <cstring>
#include <map>
#include <string>
#include <string_view>
#include "settings.h"
#include "text.h"

namespace form {
using Fields = std::map<std::string, std::string>;

struct Result {
  std::string error;  // empty = accepted
  AppConfig config;
  std::string ca;  // certificate to store; empty = none
};

inline void copy(char *out, size_t size, const std::string &in) {
  memset(out, 0, size);
  memcpy(out, in.data(), in.size() < size ? in.size() : size - 1);
}

inline std::string apply_wifi(Fields &in, const AppConfig &current, Result &r) {
  AppConfig &next = r.config;
  const std::string ssid = in["ssid"], pass = in["pass"], user = in["user"], identity = in["identity"];
  long security;
  if (!text::parse_number(in["security"], 0, 3, security))
    return "Choose a Wi-Fi security type";
  const auto type = static_cast<WifiSecurity>(security);
  // A blank password reuses the saved one only for the same network, security type and user.
  const bool same =
      ssid == current.wifi_ssid && type == current.wifi_security && (!is_enterprise(type) || user == current.wifi_user);
  const std::string password = !pass.empty() ? pass : same ? std::string(current.wifi_pass) : std::string();
  if (ssid.empty()) {  // Wi-Fi switched off
    next.wifi_security = WifiSecurity::OPEN;
    copy(next.wifi_ssid, sizeof(next.wifi_ssid), "");
    copy(next.wifi_pass, sizeof(next.wifi_pass), "");
    copy(next.wifi_user, sizeof(next.wifi_user), "");
    copy(next.wifi_identity, sizeof(next.wifi_identity), "");
    return "";
  }
  if (ssid.size() > 32)
    return "Wi-Fi name is too long";
  if (password.size() > 64 || user.size() > 64 || identity.size() > 64)
    return "Wi-Fi credentials are too long (64 characters)";
  if (type == WifiSecurity::PERSONAL && password.size() < 8)
    return "Wi-Fi password needs at least 8 characters";
  if (is_enterprise(type) && (user.empty() || password.empty()))
    return "Enterprise Wi-Fi needs a username and password";
  next.wifi_security = type;
  copy(next.wifi_ssid, sizeof(next.wifi_ssid), ssid);
  copy(next.wifi_pass, sizeof(next.wifi_pass), type == WifiSecurity::OPEN ? "" : password);
  copy(next.wifi_user, sizeof(next.wifi_user), is_enterprise(type) ? user : "");
  copy(next.wifi_identity, sizeof(next.wifi_identity), is_enterprise(type) ? identity : "");
  std::string ca;
  for (char c : in["ca"])
    if (c != '\r')  // browsers submit CRLF line ends
      ca += c;
  if (is_enterprise(type) && ca.find_first_not_of(" \n\t") != std::string::npos) {
    if (ca.size() > MAX_CA_CERT || ca.find("-----BEGIN CERTIFICATE-----") == std::string::npos ||
        ca.find("-----END CERTIFICATE-----") == std::string::npos)
      return "CA certificate must be PEM text (up to 3500 bytes)";
    r.ca = ca;
  }
  return "";
}

// One MAC address per line in "macs". "random" lists the addresses (as format_mac prints them) whose Bluetooth
// address type is random: only a scan can tell, so the page script fills it in and a typed address stays public.
inline std::string apply_fixtures(Fields &in, AppConfig &next) {
  size_t count = 0;
  memset(next.fixtures, 0, sizeof(next.fixtures));
  const std::string &lines = in["macs"], &random = in["random"];
  for (size_t pos = 0; pos < lines.size();) {
    size_t end = lines.find('\n', pos);
    if (end == std::string::npos)
      end = lines.size();
    std::string mac = lines.substr(pos, end - pos);
    pos = end + 1;
    const size_t first = mac.find_first_not_of(" \t\r"), last = mac.find_last_not_of(" \t\r");
    if (first == std::string::npos)
      continue;
    mac = mac.substr(first, last - first + 1);
    const std::string where = "Fixture " + std::to_string(count + 1) + ": ";
    if (count == MAX_FIXTURES)
      return "At most " + std::to_string(MAX_FIXTURES) + " fixtures";
    FixtureConfig &f = next.fixtures[count];
    if (!text::parse_mac(mac, f.addr))
      return where + "invalid MAC address \"" + mac + "\"";
    for (size_t j = 0; j < count; j++)
      if (!memcmp(next.fixtures[j].addr, f.addr, 6))
        return where + "duplicate MAC address";
    f.used = true;
    f.addr_random = random.find(text::format_mac(f.addr)) != std::string::npos;
    count++;
  }
  return "";
}

// A partial configuration is accepted, so Wi-Fi can be set up first.
inline Result apply(Fields &in, const AppConfig &current) {
  Result r;
  r.config = current;
  const std::string id = in["lighting_id"];
  if (!id.empty()) {
    if (!text::valid_lighting_id(id)) {
      r.error = "Lighting ID must be 8 digits";
      return r;
    }
    copy(r.config.lighting_id, sizeof(r.config.lighting_id), id);
  }
  r.error = apply_wifi(in, current, r);
  if (r.error.empty())
    r.error = apply_fixtures(in, r.config);
  return r;
}

// MQTT firmware only. Results for the separately stored MQTT settings.
struct MqttResult {
  std::string error;  // empty = accepted
  MqttConfig config;
  std::string ca, cert, key;  // PEM to store; empty = none. key empty with keep_key set = leave the saved one
  bool keep_key = false;
};

inline std::string normalise_pem(const std::string &in) {
  std::string pem;
  for (char c : in)
    if (c != '\r')  // browsers submit CRLF line ends
      pem += c;
  return pem.find_first_not_of(" \n\t") == std::string::npos ? "" : pem;
}

inline bool pem_has(const std::string &pem, const char *begin_marker, const char *end_marker) {
  return pem.size() <= MAX_CA_CERT && pem.find(begin_marker) != std::string::npos &&
         pem.find(end_marker) != std::string::npos;
}

// key_saved: a client key is already stored. The page never shows it, so a blank field keeps it.
inline MqttResult apply_mqtt(Fields &in, const MqttConfig &current, bool key_saved) {
  MqttResult r;
  MqttConfig &next = r.config;
  next = current;
  const std::string host = in["mqtt_host"], user = in["mqtt_user"], pass = in["mqtt_pass"];
  if (host.empty()) {  // MQTT switched off
    copy(next.host, sizeof(next.host), "");
    return r;
  }
  long tls, port = 0;
  if (!text::parse_number(in["mqtt_tls"], 0, 2, tls)) {
    r.error = "Choose an MQTT security mode";
    return r;
  }
  // A blank port means the registered default of the chosen mode.
  if (!in["mqtt_port"].empty() && !text::parse_number(in["mqtt_port"], 1, 65535, port)) {
    r.error = "MQTT port must be 1-65535";
    return r;
  }
  if (host.size() > 64 || host.find_first_of(" \t/@") != std::string::npos) {
    r.error = "MQTT broker must be a host name or IP address only (no scheme or path)";
    return r;
  }
  if (user.size() > 64 || pass.size() > 64) {
    r.error = "MQTT credentials are too long (64 characters)";
    return r;
  }
  next.tls = static_cast<MqttTls>(tls);
  next.port = static_cast<uint16_t>(port);
  copy(next.host, sizeof(next.host), host);
  copy(next.user, sizeof(next.user), user);
  copy(next.pass, sizeof(next.pass), user.empty() ? "" : pass);  // a password needs a user name
  if (next.tls == MqttTls::OFF)
    return r;
  // Empty CA = the firmware's built-in list of public CAs; a private broker needs its own.
  r.ca = normalise_pem(in["mqtt_ca"]);
  if (!r.ca.empty() && !pem_has(r.ca, "-----BEGIN CERTIFICATE-----", "-----END CERTIFICATE-----")) {
    r.error = "MQTT CA certificate must be PEM text (up to 3500 bytes)";
    return r;
  }
  if (next.tls != MqttTls::CLIENT_CERT)
    return r;
  r.cert = normalise_pem(in["mqtt_cert"]);
  r.key = normalise_pem(in["mqtt_key"]);
  r.keep_key = r.key.empty() && key_saved;
  if (!pem_has(r.cert, "-----BEGIN CERTIFICATE-----", "-----END CERTIFICATE-----")) {
    r.error = "MQTT client certificate must be PEM text (up to 3500 bytes)";
  } else if (r.key.empty() ? !r.keep_key : !pem_has(r.key, "-----BEGIN", "PRIVATE KEY-----")) {
    r.error = "MQTT client private key must be PEM text (up to 3500 bytes)";
  }
  return r;
}

inline std::string input(const std::string &label, const std::string &name, const std::string &value,
                         const char *type = "text", const char *extra = "") {
  return "<label>" + label + "<input type=\"" + type + "\" name=\"" + name + "\" value=\"" + text::html_escape(value) +
         "\" " + extra + "></label>";
}
// A plain eye; the slash is shown (by CSS) while the value is visible.
static const char *const EYE =
    "<svg class=\"eye\" viewBox=\"0 0 24 24\" aria-hidden=\"true\"><path d=\"M2 12q10-14 20 0-10 14-20 0z\"/>"
    "<circle cx=\"12\" cy=\"12\" r=\"3\"/><path class=\"slash\" d=\"M4 20 20 4\"/></svg>";

// Masked, with a button that reveals it. new-password stops the browser from filling in some other saved login.
inline std::string secret(const std::string &label, const std::string &name, const std::string &value,
                          const char *extra) {
  return "<label for=\"" + name + "\">" + label + "</label><div class=\"secret\"><input type=\"password\" id=\"" +
         name + "\" name=\"" + name + "\" value=\"" + text::html_escape(value) + "\" autocomplete=\"new-password\" " +
         extra + "><button type=\"button\" class=\"reveal\" data-for=\"" + name + "\" aria-label=\"Show\">" + EYE +
         "</button></div>";
}
inline std::string option(int value, int selected, const char *label) {
  return "<option value=\"" + std::to_string(value) + "\"" + (value == selected ? " selected" : "") + ">" + label +
         "</option>";
}
static const char *const STYLE =
    "body{font:16px system-ui;max-width:32rem;margin:auto;padding:1rem}label{display:block;margin:.5rem 0}"
    "input,select,textarea,button{display:block;width:100%;box-sizing:border-box;font:inherit;padding:.5rem}"
    "input[type=checkbox]{display:inline;width:auto}fieldset{margin:1rem 0;min-width:0}button{margin:.5rem 0}"
    "svg{display:block;width:100%;max-width:16rem;margin:1rem auto}[hidden]{display:none}"
    "input[readonly]{background:#eee;color:#555}"
    "textarea{font:12px monospace}"
    ".secret{display:flex;gap:.5rem;margin-bottom:.5rem}.secret input{flex:1;min-width:0}"
    ".secret button{width:3rem;flex:none;margin:0;display:flex;align-items:center;justify-content:center}"
    "svg.eye{width:1.4rem;height:1.4rem;margin:0;fill:none;stroke:currentColor;stroke-width:2}"
    "svg.eye .slash{display:none}.shown svg.eye .slash{display:inline}"
    ".code{font-size:1.5rem;text-align:center;letter-spacing:.1em}";

static const char *const SCRIPT = R"JS(
const $ = s => document.querySelector(s);
function wifiFields() {
  const v = +$('[name=security]').value;
  $('#pw').hidden = v == 0;
  $('#ent').hidden = v < 2;
}
for (const b of document.querySelectorAll('.reveal')) b.onclick = () => {
  const field = $('[name=' + b.dataset.for + ']'), show = field.type == 'password';
  field.type = show ? 'text' : 'password';
  b.classList.toggle('shown', show);
  b.setAttribute('aria-label', show ? 'Hide' : 'Show');
};
$('[name=security]').onchange = wifiFields;
wifiFields();
const tls = $('[name=mqtt_tls]');
if (tls) {
  const mqttFields = () => { $('#mtls').hidden = +tls.value < 1; $('#mcert').hidden = +tls.value < 2; };
  tls.onchange = mqttFields;
  mqttFields();
}
// Matter pairing: the device reports progress through /status, which is polled only while pairing is on. The QR code
// and pairing code come from /qr, which answers only while pairing is on, and are removed again afterwards.
const pairState = $('#pairstate'), pairButton = $('#pair'), pairMsg = $('#pairmsg'), qrBox = $('#qrbox');
let pairLeft = pairState ? +pairState.dataset.left : 0, pairOpen = pairState ? pairState.dataset.open == '1' : false;
let pairPoll = 0, qrShown = false;
function showPair() {
  if (!pairState) return;
  const m = Math.floor(pairLeft / 60), s = String(pairLeft % 60).padStart(2, '0');
  pairState.textContent = pairLeft > 0 ? 'Pairing is on: ' + m + ':' + s + ' left.'
    : pairOpen ? 'Pairing is on.' : 'Pairing is off: press Start pairing.';
  if (pairButton) pairButton.textContent = pairOpen ? 'Stop pairing' : 'Start pairing (10 minutes)';
}
async function syncQr() {
  if (!qrBox) return;
  if (!pairOpen) { qrBox.replaceChildren(); qrShown = false; return; }
  if (qrShown) return;
  qrShown = true;
  try {
    const r = await fetch('/qr', {cache: 'no-store'});
    if (r.ok) qrBox.innerHTML = await r.text(); else qrShown = false;
  } catch (e) { qrShown = false; }
}
async function pollPairing() {
  try {
    const d = await (await fetch('/status', {cache: 'no-store'})).json();
    pairOpen = d.open;
    pairLeft = d.left;
    pairMsg.textContent = d.msg;
  } catch (e) { pairMsg.textContent = 'The device did not answer, retrying...'; }
  showPair();
  syncQr();
  if (!pairOpen && pairPoll) { clearInterval(pairPoll); pairPoll = 0; }
}
function startPolling() { if (!pairPoll) pairPoll = setInterval(pollPairing, 2000); }
if (pairState) {
  showPair();
  setInterval(() => { if (pairLeft > 0 && --pairLeft == 0) showPair(); }, 1000);
  if (pairOpen) { pollPairing(); startPolling(); }
}
if (pairButton) pairButton.onclick = async () => {
  pairButton.disabled = true;
  try {
    const r = await fetch('/pair', {method: 'POST', body: new URLSearchParams({action: pairOpen ? 'close' : 'open'})});
    if (!r.ok) throw new Error(await r.text());
    const d = await r.json();
    pairOpen = d.open;
    pairLeft = d.left;
    pairMsg.textContent = d.msg;
    showPair();
    syncQr();
    if (pairOpen) startPolling();
  } catch (e) { pairMsg.textContent = 'Could not change pairing: ' + e.message; }
  pairButton.disabled = false;
};
const mqttTest = $('#mqtttest');
if (mqttTest) mqttTest.onclick = async () => {
  const result = $('#mqtttestresult');
  mqttTest.disabled = true;
  result.textContent = 'Testing, this takes up to 12 seconds...';
  try {
    const r = await fetch('/mqtt-test', {method: 'POST', body: new URLSearchParams(new FormData($('#settings')))});
    result.textContent = await r.text();
  } catch (e) { result.textContent = 'FAILED: the device did not answer (' + e.message + ').'; }
  mqttTest.disabled = false;
};
const macs = $('#macs'), random = $('#random');
// Adds each found light as a new line (unless already listed) and remembers the random-type ones.
function addFound(devices) {
  const have = macs.value.toUpperCase();
  let added = 0;
  for (const d of devices) {
    if (have.includes(d.mac)) continue;
    macs.value = (macs.value && !macs.value.endsWith('\n') ? macs.value + '\n' : macs.value) + d.mac + '\n';
    if (d.type == 1) random.value += ' ' + d.mac;
    added++;
  }
  return added;
}
const scan = $('#scan');
if (scan) scan.onclick = async () => {
  const status = $('#scanstatus');
  scan.disabled = true;
  try {
    let start = '1', data;
    do {
      const r = await fetch('/scan', {method: 'POST', body: new URLSearchParams({start})});
      if (!r.ok) throw new Error(await r.text());
      data = await r.json();
      start = '0';
      status.textContent = data.scanning ? 'Scanning...' : data.devices.length + ' Odelic device(s) found, ' +
        addFound(data.devices) + ' added to the list. Press Save to keep them.';
      if (data.scanning) await new Promise(done => setTimeout(done, 1000));
    } while (data.scanning);
  } catch (e) { status.textContent = 'Scan failed: ' + e.message; }
  scan.disabled = false;
};
// Normal mode cannot scan: restart into setup mode, wait for that page, and start scanning there.
const rescan = $('#rescan');
if (rescan) rescan.onclick = async () => {
  const status = $('#rescanstatus'), pause = ms => new Promise(done => setTimeout(done, ms));
  rescan.disabled = true;
  try {
    const r = await fetch('/setup-mode', {method: 'POST', body: new URLSearchParams({restart: '1'})});
    if (!r.ok) throw new Error(await r.text());
    status.textContent = 'Restarting in setup mode, this takes up to a minute...';
    for (let i = 0; i < 30; i++) {
      await pause(3000);
      try {
        const page = await (await fetch('/', {cache: 'no-store', signal: AbortSignal.timeout(3000)})).text();
        if (new DOMParser().parseFromString(page, 'text/html').querySelector('#scan')) {
          location.href = '/?scan=1';
          return;
        }
      } catch (e) {}  // still restarting
    }
    status.textContent = 'No answer. Reload this page, or join the odelic-setup hotspot if your Wi-Fi was not reached.';
  } catch (e) { status.textContent = 'Could not restart: ' + e.message; }
  rescan.disabled = false;
};
if (scan && location.search == '?scan=1') {
  history.replaceState(null, '', '/');
  scan.click();
}
)JS";

inline std::string code_text(const std::string &manual, const std::string &qr) {
  // Grouped 4-3-4, the way hub apps and printed labels show it.
  const std::string grouped =
      manual.size() == 11 ? manual.substr(0, 4) + "-" + manual.substr(4, 3) + "-" + manual.substr(7) : manual;
  return "<p class=\"code\">" + text::html_escape(grouped) + "</p><p>" + text::html_escape(qr) + "</p>";
}

struct PageState {
  bool matter_running;  // false in setup mode, where Bluetooth scanning is available instead
  std::string ca;       // saved CA certificate
  std::string message;
  std::string pairing;    // pairing code, QR and status
  std::string version{};  // firmware version, shown under the title
  // Zigbee firmware: the pairing section is about joining a Zigbee network (there is no code or QR to show).
  bool zigbee = false;
  // MQTT firmware: set mqtt to show the MQTT section in place of Matter pairing.
  const MqttConfig *mqtt = nullptr;
  std::string mqtt_ca{}, mqtt_cert{};  // saved PEM; the client key is never sent to the page
  bool mqtt_key_saved = false;
  std::string mqtt_status{};  // what the connection to the broker is doing, from the running firmware
};

// MQTT firmware only. The client private key is write-only: only whether one is saved is shown.
inline std::string mqtt_section(const MqttConfig &m, const PageState &state) {
  const int tls = static_cast<int>(m.tls);
  std::string p = "<h2>MQTT</h2>";
  if (!state.mqtt_status.empty())
    p += "<p>Status: " + text::html_escape(state.mqtt_status) + " (reload the page to refresh)</p>";
  p += input("Broker host or IP (blank = MQTT off)", "mqtt_host", m.host, "text", "maxlength=\"64\"");
  p += input("Port (blank = 1883, or 8883 with TLS)", "mqtt_port", m.port ? std::to_string(m.port) : "", "number",
             "min=\"1\" max=\"65535\"");
  p += input("Username (optional)", "mqtt_user", m.user, "text", "maxlength=\"64\"");
  p += secret("Password (optional)", "mqtt_pass", m.pass, "maxlength=\"64\"");
  p += "<label>Security<select name=\"mqtt_tls\">" + option(0, tls, "None (plain MQTT)") +
       option(1, tls, "TLS, verify the broker") + option(2, tls, "TLS with a client certificate") + "</select></label>";
  p += "<div id=\"mtls\"><label>Broker CA certificate, PEM (blank = built-in public CAs)<textarea name=\"mqtt_ca\" "
       "rows=\"6\" spellcheck=\"false\">" +
       text::html_escape(state.mqtt_ca) + "</textarea></label>";
  p += "<div id=\"mcert\"><label>Client certificate, PEM<textarea name=\"mqtt_cert\" rows=\"6\" "
       "spellcheck=\"false\">" +
       text::html_escape(state.mqtt_cert) + "</textarea></label>";
  p += std::string("<label>Client private key, PEM") +
       (state.mqtt_key_saved ? " (saved: leave blank to keep it)" : "") +
       "<textarea name=\"mqtt_key\" rows=\"6\" spellcheck=\"false\" autocomplete=\"off\"></textarea></label>"
       "</div></div>";
  // Tries the values typed above (saved or not), so a wrong host, port or login shows up before saving.
  p += "<button type=\"button\" id=\"mqtttest\">Test connection</button><p id=\"mqtttestresult\"></p>";
  return p;
}

// The firmware's name in the page title and heading.
inline const char *product(const PageState &state) {
  if (state.mqtt)
    return "MQTT";
  return state.zigbee ? "Zigbee" : "Matter";
}

// Hands the page to `emit` (a callable taking std::string_view) in pieces, so that the firmware never needs one
// contiguous buffer for the whole page: with Matter, Thread, BLE and Wi-Fi running, the largest free heap block
// is only a few KB. STYLE and SCRIPT are emitted straight from flash.
template<typename Emit> void page_to(const AppConfig &c, const PageState &state, Emit &&emit) {
  std::string p = "<!doctype html><html><head><meta charset=\"utf-8\">"
                  "<meta name=\"viewport\" content=\"width=device-width\"><title>Odelic " +
                  std::string(product(state)) + " bridge</title><style>";
  emit(p);
  emit(STYLE);
  p = "</style></head><body><h1>Odelic " + std::string(product(state)) + " bridge</h1>";
  if (!state.version.empty())
    p += "<p class=\"version\">Firmware version " + text::html_escape(state.version) + "</p>";
  if (!state.message.empty())
    p += "<p><strong>" + text::html_escape(state.message) + "</strong></p>";

  if (!state.mqtt) {
    p += state.zigbee ? "<h2>Zigbee network</h2>" : "<h2>Matter pairing</h2>";
    emit(p);
    emit(state.pairing);
    p.clear();
  }
  if (state.matter_running && state.zigbee)
    p += "<button type=\"button\" id=\"pair\">Start pairing (10 minutes)</button><p id=\"pairnote\">Put your Zigbee "
         "coordinator in permit-join mode first. The device joins by itself; there is no code to enter.</p>"
         "<p>To leave the Zigbee network: press the BOOT button 7 times quickly. The LED blinks 7 times and the "
         "device restarts.</p>";
  else if (state.matter_running && !state.mqtt)
    p += "<button type=\"button\" id=\"pair\">Start pairing (10 minutes)</button><p id=\"pairnote\">The QR code and "
         "pairing "
         "code appear while pairing is on. Lights pause while a hub is pairing.</p>"
         "<p>To start over (new QR code, forget every hub): press the BOOT button 7 times quickly. The LED blinks 7 "
         "times and the device restarts.</p>";

  emit(p);
  p = "<form id=\"settings\" method=\"post\" action=\"/save\" autocomplete=\"off\">";
  if (state.mqtt) {  // the MQTT firmware has no pairing: its connection settings take that place at the top
    emit(p);
    emit(mqtt_section(*state.mqtt, state));
    p.clear();
  }
  p += "<h2>Wi-Fi</h2>";
  p += input("Network name (blank = off)", "ssid", c.wifi_ssid, "text", "maxlength=\"32\"");
  const int security = c.wifi_ssid[0] ? static_cast<int>(c.wifi_security) : 1;
  p += "<label>Security<select name=\"security\">" + option(0, security, "Open") +
       option(1, security, "WPA2/WPA3 Personal") + option(2, security, "Enterprise (PEAP)") +
       option(3, security, "Enterprise (TTLS/MSCHAPv2)") + "</select></label>";
  p += "<div id=\"ent\">" + input("Username", "user", c.wifi_user, "text", "maxlength=\"64\"") +
       input("Anonymous identity (optional)", "identity", c.wifi_identity, "text", "maxlength=\"64\"") +
       "<label>CA certificate, PEM (recommended; empty = none)<textarea name=\"ca\" rows=\"8\" spellcheck=\"false\">" +
       text::html_escape(state.ca) + "</textarea></label>";
  p += "</div><div id=\"pw\">" + secret("Password", "pass", c.wifi_pass, "maxlength=\"64\"") + "</div>";

  emit(p);
  p = "<h2>Odelic lights</h2>";
  // Saved secrets are sent to the page on purpose, so they can be checked; the page has no password.
  p += secret("Lighting ID (8 digits)", "lighting_id", c.lighting_id, "inputmode=\"numeric\" maxlength=\"8\"");
  std::string macs, random;
  for (const auto &f : c.fixtures)
    if (f.used) {
      macs += text::format_mac(f.addr) + "\n";
      if (f.addr_random)
        random += text::format_mac(f.addr) + " ";
    }
  p += "<label>Fixtures: one Bluetooth MAC address per line (at most " + std::to_string(MAX_FIXTURES) +
       ")<textarea id=\"macs\" name=\"macs\" rows=\"6\" spellcheck=\"false\" placeholder=\"EC:C5:7F:00:00:00\">" +
       text::html_escape(macs) + "</textarea></label><input type=\"hidden\" id=\"random\" name=\"random\" value=\"" +
       random + "\">";
  if (state.matter_running)
    p += "<fieldset><legend>Find new lights</legend><p>Scanning restarts the bridge in setup mode. Save other changes "
         "first.</p><button type=\"button\" id=\"rescan\">Scan for Odelic lights</button><p id=\"rescanstatus\"></p>"
         "</fieldset>";
  else
    p += "<button type=\"button\" id=\"scan\">Scan for Odelic lights</button><p id=\"scanstatus\"></p>";
  p += "<h2>Save</h2><button>Save and restart</button></form>";
  p += "<script>";
  emit(p);
  emit(SCRIPT);
  emit("</script></body></html>");
}

inline std::string page(const AppConfig &c, const PageState &state) {
  std::string out;
  page_to(c, state, [&out](std::string_view piece) { out.append(piece); });
  return out;
}
}  // namespace form
