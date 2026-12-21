# Odelic bridge for ESP32-C5 / C6 (Matter, Zigbee or MQTT)

The story of how this project came about is in the blog post
[I taught my Bluetooth-only lights to speak Matter, Zigbee and MQTT](https://dev.to/lkay/i-taught-my-bluetooth-only-lights-to-speak-matter-zigbee-and-mqtt-2aio).

Firmware that turns an ESP32-C5 or ESP32-C6 into a bridge between your smart home and Odelic Connected Lighting
fixtures, which are controlled over Bluetooth LE. There are three firmwares to choose from; they share the Bluetooth
side and the web page used for configuration:

| Firmware | Your hub sees | Needs |
|---|---|---|
| **Matter** | one Matter colour temperature light, over **Thread** | a Thread Border Router and a Matter hub (Home Assistant, ...) |
| **Zigbee** | one Zigbee router with a colour temperature light | a Zigbee coordinator (ZHA, Zigbee2MQTT, ...) |
| **MQTT** | one Home Assistant MQTT light (MQTT discovery) | an MQTT broker |

```
 Hub (Home Assistant, ...)
        |  Matter over Thread  /  Zigbee  /  MQTT over Wi-Fi
     ESP32-C5/C6  -- Wi-Fi --  your browser (setup page)
        |  Bluetooth LE
 Odelic fixtures (up to 10)
```

All fixtures that share your lighting ID are controlled together, as one light. This is an unofficial, independent
project, not affiliated with Odelic. It builds on the work of others, see [Credits](#credits-and-related-projects).

> **Status: a hobby project, tested on a XIAO ESP32-C5 with three fixtures.** The Zigbee firmware joined a hub and was
> controlled from it; the MQTT firmware follows changes made with the Odelic remote; the Matter firmware pairs with
> Home Assistant (see [Not certified](#not-certified)). Control from a Matter hub was not checked in detail. The C6
> builds compile but were not run on hardware. Over-the-air updates are not supported: update over USB.

## Contents
[Quick start](#quick-start) · [Features](#features) · [What you need](#what-you-need) ·
[Lighting ID and fixture addresses](#before-you-start-the-lighting-id-and-the-fixtures) · [Build](#build) · [Flash](#flash) · [First setup](#first-setup) ·
[Matter](#matter) · [Zigbee](#zigbee) · [MQTT](#mqtt) · [Sharing the fixtures](#sharing-the-fixtures-with-other-controllers) ·
[Web page](#web-page) · [BOOT button](#boot-button) · [Security](#security) · [Troubleshooting](#troubleshooting) ·
[Development](#development)

## Quick start
1. Pair your fixtures in the official ConnectedLighting app, as usual, and [note the lighting ID](#the-lighting-id).
2. Build the firmware for your board and the hub you use (Matter, Zigbee or MQTT):
   `make build BOARD=xiao_esp32c5 FLAVOR=zigbee` (needs only Docker, see [Build](#build)).
3. [Flash](#flash) it over USB: `make flash-first BOARD=xiao_esp32c5 FLAVOR=zigbee`.
4. Join the board's setup hotspot and enter your Wi-Fi, the lighting ID and the fixtures (the page can
   [scan for them](#the-fixtures)): see [First setup](#first-setup).
5. Add it to your hub: [Matter](#matter), [Zigbee](#zigbee) or [MQTT](#mqtt).

## Features
- Up to 10 fixtures sharing one Odelic lighting ID, controlled as one light
- On/off, brightness (20 steps of 5%) and white colour temperature (21 fixture steps, mapped onto 2700-6500 K)
- State read back from the fixtures about twice a second, so changes made with the Odelic remote or app show up in the
  hub within about a second
- One Bluetooth connection to one fixture reaches all of them, which leaves the others to other controllers
- A web page for Wi-Fi, lighting ID and fixtures: setup hotspot, Bluetooth discovery of fixtures, and Wi-Fi with open,
  WPA2/WPA3 personal or enterprise (PEAP, TTLS-MSCHAPv2) security
- The firmware version is shown under the page title

Not supported: RGB colour, effects, scenes stored on the fixtures, over-the-air updates.

## What you need
| Item | Notes |
|---|---|
| ESP32-C5 or ESP32-C6 board | 4 MB flash or more; see the board presets under Build. Zigbee needs the IEEE 802.15.4 radio, which both have |
| Odelic lighting ID | 8 digits, see below |
| Wi-Fi network | for the web page and MQTT; the C6 supports 2.4 GHz only, the C5 also 5 GHz |
| Matter: Thread Border Router and hub | for example OpenThread Border Router and Home Assistant; a phone with Bluetooth to add the device |
| Zigbee: coordinator | ZHA, Zigbee2MQTT, ... |
| MQTT: broker | for example Mosquitto, with Home Assistant's MQTT discovery |
| Computer | macOS, Linux or Windows with Docker, to build the firmware |

## Before you start: the lighting ID and the fixtures
The bridge needs two things from your existing Odelic setup: the **lighting ID**, and the Bluetooth **address of each
fixture**. Set the fixtures up in the official ConnectedLighting app first; the bridge does not pair fixtures.

### The lighting ID
The lighting ID is the 8-digit number that identifies your lighting setup and is also the credential the bridge logs
in with, so treat it like a password. It cannot be read over Bluetooth; take it from the app:
1. Open the ConnectedLighting app (Android package `jp.co.odelic.smt.remote10`) that already controls your lights.
2. Select the lighting setup you want to control.
3. Tap the dash at the bottom of the screen to open the menu.
4. Choose **ID** and note all 8 digits, including leading zeroes.

Do not create or reset an ID just to read it. The ID is not the Home Assistant API key or a Bluetooth address. The same steps are described by
[odelic-esphome](https://github.com/derrickhayashi/odelic-esphome) and
[odelic-re-connected](https://github.com/ryuuji/odelic-re-connected).

### The fixtures
Each fixture has a Bluetooth address of the form `EC:C5:7F:xx:xx:xx`. Ways to get them:

1. **The firmware's own scanner** (the easiest). In setup mode the web page has a **Scan for Odelic lights** button. It
   lists nearby devices whose address starts with `EC:C5:7F`, and records the address type for you. Pick one in each
   fixture's dropdown. See [First setup](#first-setup). A fixture that is connected to another controller at that
   moment (the app, another bridge) may not show up: close the app or stop the other bridge first.
2. **Telling fixtures apart.** Neighbouring or similar fixtures can advertise alike, so an address alone does not say
   which light it is. Scan with the light you want switched off at its wall switch, then switch it on and scan again:
   the address that appears is that light. (This is the method described in the
   [AlpinePrefix write-up](https://alpineprefix.com/technology/odelic-home-assistant/).) The wall switch matters because
   a light without power does not advertise.
3. **Home Assistant.** If Home Assistant has a Bluetooth adapter or Bluetooth proxy, the Bluetooth integration lists
   the devices it hears; its advertisement monitor shows addresses and signal strength, which helps to match an
   address with a light by the switch-on method above. The fixtures used to develop this advertised names starting with
   `tigerkin`; yours may differ.
4. **Type the address** in the web page if you know it. A typed address is assumed to be a public one; if the fixture
   never connects, scan for it instead.

All fixtures on one lighting ID can be controlled together; the bridge keeps one connection to one of them and reaches
the others through the mesh, see [Sharing the fixtures](#sharing-the-fixtures-with-other-controllers).

## Build
### Boards
| Preset | Board | BOOT button | Status LED |
|---|---|---|---|
| `xiao_esp32c5` | Seeed Studio XIAO ESP32C5 | GPIO28 | GPIO27 |
| `xiao_esp32c6` | Seeed Studio XIAO ESP32C6 | GPIO9 | GPIO15 |
| `esp32c5_devkitc` | ESP32-C5-DevKitC-1 | GPIO28 | none (RGB LED not supported) |
| `esp32c6_devkitc` | ESP32-C6-DevKitC-1 | GPIO9 | none (RGB LED not supported) |

To add a board, copy a file in `config/boards/` and adjust it.

### With Docker
Nothing but Docker is needed (Docker Desktop on macOS or Windows, Docker Engine on Linux). Give Docker about 8 GB of
memory and 20 GB of free disk.

| System | Command |
|---|---|
| macOS, Linux | `scripts/docker-build.sh xiao_esp32c5 "FLAVOR=zigbee"` or `make build BOARD=xiao_esp32c5 FLAVOR=zigbee` |
| Windows | `scripts\docker-build.cmd xiao_esp32c5 "FLAVOR=zigbee"` |

`FLAVOR` is `matter` (the default), `mqtt` or `zigbee`. The second argument holds space separated `NAME=value`
settings; use `all` instead of a board to build every board. The firmware appears in `dist/`. How long it takes
(Apple Silicon Mac):

| Build | Time |
|---|---|
| Very first run: creates the builder image ([docker/Dockerfile.builder](docker/Dockerfile.builder): ESP-IDF and esp-matter) | about 8 minutes extra, once; Docker reuses it until that file changes |
| One board, compiler cache empty | about 6 minutes |
| Same chip again, or a repeat build | much less: the compiler cache is kept between builds in a Docker volume |

A board of the other chip (C5 versus C6) compiles everything again once.

**Firmware version.** It is in [version.txt](version.txt), which the release workflow updates; do not edit it by
hand. For a single build the environment variable `ODELIC_VERSION` overrides it, for example
`ODELIC_VERSION=0.1.0 scripts/docker-build.sh xiao_esp32c5`. It is stored in the image and shown on the web page.

### Without Docker
Needs ESP-IDF v6.0.2 and, for the Matter firmware, esp-matter at the commit this firmware was written against. The
downloads are large. On macOS, `scripts/setup-macos.sh [board]` installs both and builds.

```sh
git clone -b v6.0.2 --recursive https://github.com/espressif/esp-idf.git
./esp-idf/install.sh esp32c5,esp32c6 && . ./esp-idf/export.sh

git clone https://github.com/espressif/esp-matter.git && cd esp-matter
git checkout da68a3c654132ddd7f394594d9e71bc18abe5094
git submodule update --init --depth 1
./connectedhomeip/connectedhomeip/scripts/checkout_submodules.py --platform esp32 darwin --shallow  # Linux: linux
./install.sh && . ./export.sh && cd ..

git clone git@github.com:LKay/odelic-bridge.git && cd odelic-bridge
scripts/build.sh xiao_esp32c5       # or: scripts/build.sh xiao_esp32c5 FLAVOR=mqtt
```

In a new terminal, run both `export.sh` scripts again before building. The MQTT and Zigbee firmwares do not need
esp-matter. The Zigbee build downloads `espressif/esp-zigbee-lib` 2.x through the component manager.

### Results
Every build method puts its files in `dist/` (`<name>` is `odelic-<flavor>-<version>-<board>`, for example `odelic-matter-0.1.0-xiao_esp32c5`):

| File | Use |
|---|---|
| `<name>.bin` | first install, at `0x0` (also erases the settings) |
| `<name>-update.bin` | update, at `0x20000` (keeps the settings) |
| `<name>-bootloader.bin`, `<name>-partition-table.bin` | the other two parts, at `0x2000` (C5; `0x0` on C6) and `0xC000` |
| `<name>-flasher-args.json` | every part and its offset |

### Make targets
| Command | Does |
|---|---|
| `make` | list the commands and boards |
| `make build BOARD=<board> [FLAVOR=...]` | build in Docker; `BOARD=all` for every board |
| `make flash BOARD=<board> [FLAVOR=...]` | flash the update file, keeping settings; add `PORT=...` if needed. Needs [uv](https://docs.astral.sh/uv/) |
| `make flash-first BOARD=<board> [FLAVOR=...]` | first install: writes the whole firmware at `0x0`, replacing settings |
| `make monitor PORT=<port>` | show the serial log |
| `make erase BOARD=<board>` | erase the whole flash, including settings and pairings |
| `make test`, `make preview` | host tests; web page preview (`MODE=normal` for normal mode) |
| `make clean` | delete build output |

Use `OPTIONS` to change settings for one build, for example
`make build BOARD=xiao_esp32c6 OPTIONS="ODELIC_EXTERNAL_ANTENNA=y ODELIC_HOTSPOT_PASSWORD=my-secret-pass"`. Values
cannot contain spaces with Docker; for one that does, build without Docker and quote the pair:
`scripts/build.sh xiao_esp32c6 'ODELIC_HOTSPOT_PASSWORD=two words'`. The configuration is regenerated on every run from
`sdkconfig.defaults`, the flavor's file in `config/`, the board preset and these options.

### Build options
| Option | Default | Meaning |
|---|---|---|
| `ODELIC_BUTTON_GPIO` | from the preset | the BOOT button |
| `ODELIC_LED_GPIO` | from the preset | status LED; `-1` disables it |
| `ODELIC_LED_ACTIVE_LOW` | `y` | the LED lights when the pin is low |
| `ODELIC_EXTERNAL_ANTENNA` | `n` | XIAO ESP32C6: use the U.FL antenna instead of the built-in one |
| `ODELIC_HOTSPOT_PASSWORD` | `odeliclight` | 8-63 characters |
| `ODELIC_STATE_POLL_MS` | `500` | how often each fixture is read; raise it if Wi-Fi or Thread suffers |
| `ODELIC_BLE_RELEASE_AFTER_S` | `0` | seconds without a command before the Bluetooth connection is released so other controllers can use the fixture; `0` keeps it open. See [Sharing the fixtures](#sharing-the-fixtures-with-other-controllers) |
| `ODELIC_BLE_RELEASED_POLL_S` | `30` | with release mode on: seconds between reconnections to read the fixtures |

The XIAO presets send the log to the native USB port (USB Serial/JTAG).

### On GitHub
Two workflows in [.github/workflows/](.github/workflows/) build and release the firmware:

- **ci** runs for every pull request into `main` and every push to `main`. It checks formatting (clang-format 18.1.3),
  runs shellcheck and the host tests, and builds every XIAO board and firmware, with the firmware as workflow
  artifacts. The DevKit presets are not built there, to save build time; they build locally. It publishes nothing. The
  first run builds the builder image (kept in the GitHub Container Registry, reused until `docker/Dockerfile.builder`
  changes), which takes a long time.
- **release** is started by hand (Actions > release > Run workflow). It picks the next version from the commit
  messages, builds everything, and only if every build passed commits the new version, tags it and creates the GitHub
  release with the flashable files and a changelog. See [CONTRIBUTING.md](.github/CONTRIBUTING.md#releasing).

Artifacts of a public repository can be downloaded by others, so never add real credentials to presets.

## Flash
With the board connected over USB: `make flash BOARD=xiao_esp32c5` (add `FLAVOR=...`), then
`make monitor PORT=<port>`. If it does not connect, hold **BOOT** while plugging the board in.

**Switching between Zigbee and another firmware.** The Zigbee firmware has a different partition table (`zb_storage`
instead of Matter's `fctry`), so `-update.bin` alone is not enough. To keep the saved Wi-Fi, lighting ID and fixtures,
flash the three parts `-bootloader.bin`, `-partition-table.bin` and `-update.bin` at their offsets (see
`-flasher-args.json`); they leave the settings at `0x10000` alone. The merged `.bin` at `0x0` erases them. Matter and MQTT
share a partition table, so an update file is enough between those two.

### Browser flashing
No tools to install: open Espressif's web flasher, **<https://espressif.github.io/esptool-js/>**, in desktop Chrome or
Edge (it needs Web Serial; Safari is not supported).

**First install:** connect the board with a USB data cable and close any serial monitor. Pick a baud rate (`115200` if
a faster one fails), click **Connect**, choose the port, set **Flash Address** to `0x0`, choose `<name>.bin`, click
**Program**, then reset the board.

**Update, keeping settings and pairing:** the same, but write `<name>-update.bin` at `0x20000` and leave **Erase all**
off. Do not use the first-install file or `0x0`: that overwrites the saved settings.

## First setup
1. Power the board. It starts the hotspot **`odelic-setup-XXXX`**; its password is **`odeliclight`**.
2. Open **http://192.168.1.100/**.
3. Enter your Wi-Fi details and **Save and restart**. You can add the lights now or in the next step.
4. The device joins your network. Find its address in your router's device list (name `odelic-XXXX`) or on the
   serial console, and open it.
5. Enter the [lighting ID](#the-lighting-id), press **Scan for Odelic lights**, pick a light in each fixture's dropdown
   and save. You can also type a MAC address, see [The fixtures](#the-fixtures).
6. With a lighting ID and at least one fixture saved, it restarts into **normal mode**, ready to pair. (MQTT: enter the
   broker as well.)

The hotspot uses gateway `192.168.1.1` and gives clients `192.168.1.101`-`.110`. If your home network also uses
`192.168.1.x`, disconnect other interfaces while using the hotspot.

| Mode | When | What runs |
|---|---|---|
| Setup hotspot | no usable network yet, or requested with the button | Wi-Fi access point, web page, Bluetooth scan |
| Setup on your network | Wi-Fi saved, lighting ID or fixtures missing, or a scan was requested | Wi-Fi, web page, Bluetooth scan |
| Normal | configuration complete | the firmware's own network (Thread, Zigbee or MQTT), Bluetooth to the fixtures, Wi-Fi web page |

If the saved network cannot be joined in setup mode, the hotspot returns after 20 seconds. In normal mode the device
keeps retrying instead; use the button to get the hotspot. An unused setup session with a complete configuration
returns to normal mode after 10 minutes.

## Matter
1. Make sure the Thread Border Router and hub are working, and that Home Assistant's Matter Server accepts test
   certificates (see [Not certified](#not-certified)).
2. Open the device's web page in normal mode to see its **QR code and 11-digit code**.
3. In the hub app choose to add a Matter device, then scan the QR code or type the digits. The phone connects over
   Bluetooth and hands the device your Thread network credentials. There is no list of Matter networks to join.
4. The light appears in the hub. The fixtures connect over Bluetooth only after pairing has finished, and the light
   shows as unavailable until their state has been read.

- **What the hub sees:** one Matter colour temperature light (vendor name `ODELIC`, product name `Matter Bridge`). The
  fixtures are not exposed one by one.
- **The pairing window** is always open: the device opens it again whenever it closes, and the web page always shows
  the QR code and the code. The LED blinks slowly until the first hub is paired and stays off after that. Before a hub
  is paired the device advertises over Bluetooth; once it has one, the window is on the network only and Bluetooth
  belongs to the fixtures. Light control pauses while a hub is pairing.
- **More hubs.** Scan the same QR code, or use the first hub's "share device" function. Home Assistant is such a second
  hub when you pair with the phone app first: the app commissions the device, then opens a window for the Matter
  Server.
- **The pairing code** is generated on first boot and kept across restarts, reflashing without erase and removal from
  the last hub. Seven quick BOOT clicks create a new one (and forget all hubs).
- **Memory** is tight with Matter, Thread, Bluetooth and Wi-Fi together: the free heap dipped to about 20 KB while
  pairing. The log prints the free heap regularly.

### Not certified
The device certificates and the vendor and product ID (`0xFFF1`/`0x8000`) are Matter test values. The name reported to
hubs is `ODELIC`, but the IDs cannot be Odelic's: a certified product needs certificates from a registered vendor.
Consequences:
- **Home Assistant** rejects the device with "This device uses a test/development certificate". Turn on the **test-net
  DCL** option of the Matter Server app and restart it; pairing then completes.
- Apple Home and Google Home show an "uncertified accessory" warning; Google Home needs the test IDs registered in its
  developer console first. Other ecosystems were not tried.
- Apple Home shows a generic "Matter Accessory" on the pairing screen, because that screen only knows the vendor and
  product ID. After pairing, the device type (a light) decides what is shown.

### Network notes
Two things made pairing fail on a network with a separate Thread Border Router; both are handled in the firmware
(`main/thread_route.cpp` and `sync_thread_addresses` in `main/matter_bridge.cpp`):
- replies to a hub's global IPv6 address found no route, because Wi-Fi, the default interface, has no IPv6 address
  here: they are now sent out through the Thread interface;
- the address derived from the border router's prefix, which hubs are told to use, was sometimes missing from the
  network stack: it is now added when missing.

## Zigbee
A firmware variant that exposes the fixtures to a Zigbee coordinator. Built for ESP32-C5 and ESP32-C6 boards.

- **What the coordinator sees:** one Zigbee router, manufacturer `ODELIC`, model `Zigbee Bridge`, with a Home
  Automation light (on/off, level, colour temperature in mireds, 154-370 mireds = 6500-2700 K). It is the SDK's "color
  dimmable light" (device ID 0x0102) restricted to colour temperature: no hue, saturation or XY. All fixtures are
  controlled together.
- **Join a network:** the device does not look for a network by itself. Put the coordinator in permit-join mode,
  then press **Start pairing** on the web page or hold BOOT for 3-8 seconds (the LED blinks slowly while it looks, up
  to 10 minutes). The page shows the PAN ID and channel once joined. A device that is already on a network rejoins it
  after a restart.
- **Leave the network:** press BOOT 7 times quickly (the LED blinks 7 times), or remove the device in the coordinator.
  The 10-second factory reset also forgets the network.
- **Changes made with the Odelic remote** are sent to the coordinator as attribute reports to address `0x0000`,
  endpoint 1, because the coordinator does not poll.
- **Build:** the Zigbee SDK is `espressif/esp-zigbee-lib` 2.1.1 (the "ezb_" API), the line that supports the ESP32-C5
  as well as the C6. Espressif recommends ESP-IDF 5.5; the builder image uses 6.0, which works but is not what the SDK
  documents. The partition table is `config/partitions.zigbee.csv`.
- **Not checked:** whether Zigbee2MQTT needs a converter for this model; how a coordinator's colour temperature
  transitions reach the fixtures (each intermediate value becomes a Bluetooth command); behaviour of the single
  radio shared by Zigbee, Bluetooth and Wi-Fi under load.

## MQTT
A firmware variant for Home Assistant through an MQTT broker. It uses MQTT discovery: one device, **Odelic MQTT
Bridge**, with a light (on/off, brightness, colour temperature) and a connectivity sensor. The MQTT section of the web
page takes the broker host, port, user and password, and the security mode: none, TLS verifying the broker (a pasted
CA certificate, or the built-in public CAs when blank), or TLS with a client certificate. **Test connection** tries the
typed values before saving.

- **Topics** (`odelic-XXXX` is the device name): `odelic/odelic-XXXX/light/set` (commands, JSON), `.../light/state`
  (retained state), `.../light/available` (at least one fixture reachable) and `odelic/odelic-XXXX/status` (the
  bridge, with a last will).
- Only confirmed readings are published, and only changes.
- Seven quick BOOT clicks clear the broker settings; Wi-Fi, lighting ID and fixtures are kept.
- At startup it also clears retained discovery messages from early versions that announced every fixture as a device
  of its own.

## Sharing the fixtures with other controllers
The fixtures form a Bluetooth mesh, and a connection to any one fixture reaches all of them: the connected fixture
relays discovery, readback and commands for the others. So the bridge keeps **one** connection, to one of the
configured fixtures, and addresses the others through the mesh. A bridge that keeps a connection to every fixture locks
a second bridge out completely: its connection attempts all time out. With one connection per bridge, the other
fixtures stay free for other bridges, the Odelic app or a second board. If a fixture is busy or goes away, the bridge
tries the next configured fixture. This applies to all three firmwares. Whether one fixture can ever hold two
connections was not established: in one test a fixture accepted the board while a laptop appeared to hold it.

- **How many controllers:** one per fixture. With three fixtures, three bridges can run at the same time, each
  connected to a different fixture and each controlling all three lights. Genuine Odelic remotes work in parallel.
- **Release mode (optional, off by default):** `ODELIC_BLE_RELEASE_AFTER_S` lets the bridge let go of its connection
  after that many seconds without a command, and reconnect every `ODELIC_BLE_RELEASED_POLL_S` seconds to read the
  fixtures (or at once when a command arrives). That lets more controllers share the same fixtures, at a price: a
  command that finds the connection released takes about 3-4 seconds, and a change made with the remote shows up at the
  next reconnection.
- **Tested on hardware** (three fixtures, a C5 board running the Zigbee firmware, and a second C5 board running the
  MQTT firmware): discovery of all three fixtures through one connection; readback and ON/OFF commands for the other
  two fixtures through the connected one; failover to the next fixture when one refused the connection; and release
  mode, including a command that arrived while the connection was released. A bridge running an older firmware keeps
  a connection to every fixture and locks the others out: update it too.
- **Dropped connections:** a board that restarts leaves its session open on the fixture for a while, so the first
  connection attempts after a restart can time out (`connect failed (13)` in the log). The bridge then tries the other
  fixtures and backs off, and connects as soon as one is free.

## Web page
| Section | What it does |
|---|---|
| Title | the firmware version (from [version.txt](version.txt)) |
| Pairing | Matter: QR code, pairing code, number of paired hubs and the pairing window button. Zigbee: the network, and the button that looks for one. Not shown for MQTT |
| MQTT | MQTT firmware: the broker and its security |
| Wi-Fi | network name, security type, password, and for enterprise networks username, optional anonymous identity and CA certificate |
| Odelic lights | lighting ID and the fixture list (one MAC address per line) |

- **Saving always restarts** the device.
- The saved password and lighting ID are filled in but masked; tap the **eye** to show them.
- The saved **CA certificate** is shown for PEAP and TTLS. Paste a new one over it, or empty the box to remove it.
- Leaving the network name empty turns Wi-Fi off, and with it the web page in normal mode.
- **Fixtures:** add or remove them in either mode. A saved MAC address is read-only; remove the fixture and add it
  again to change it.
- **Scanning** lists devices whose address starts with `EC:C5:7F`. It runs in setup mode: in normal mode the scan
  button restarts into it first (save other changes before pressing it). A light that is already connected to
  something else may not appear.
- A scanned fixture records its Bluetooth address type automatically; a typed address is assumed to be public.

## BOOT button
On the Seeed Studio XIAO ESP32C5 this is the button marked **B**; the other one (**R**) resets the board.
Press **after** the device has started (holding it during reset enters the ROM downloader).

| Action | Result |
|---|---|
| 7 quick clicks, LED flashes 7 times | Matter: new pairing code and QR code, every hub forgotten, restart. Zigbee: the Zigbee network forgotten, restart. MQTT: broker address, credentials and certificates cleared, restart. Wi-Fi, lighting ID and fixtures are kept |
| Hold 3-8 s, release | Zigbee: search for a network to join (10 minutes, the LED blinks slowly). Matter, setup mode and MQTT: open the setup hotspot, keeping all settings (Matter pairing needs no button: it is always on) |
| Hold 10 s, LED blinks slowly 3 times | factory reset of every firmware: everything erased (Wi-Fi, fixtures, MQTT, Matter, Zigbee network), restart into setup mode |

Other durations do nothing. After a reset, remove the old device from your hub. After a factory reset, let go of the
button once the slow blinking ends; the restart waits for that.

**Status LED:** a slow blink (1 s on, 1 s off) means setup mode, or that Matter pairing or the Zigbee search is on; off
means normal mode.

## Security
The setup is deliberately simple. Know what that means:

- **The web page has no login.** Anyone on your network or setup hotspot who can reach it can change settings, read
  the saved Wi-Fi password, CA certificate, lighting ID and pairing code, allow pairing, and so add their own hub.
- **Masking is only on screen.** The values are part of the page, sent over plain HTTP.
- **The default hotspot password is public.** Set your own with the `ODELIC_HOTSPOT_PASSWORD` build option.
- Form posts coming from other websites are rejected; open the page by IP address or `odelic-XXXX`.
- Enterprise Wi-Fi **without a CA certificate** does not verify the login server, so a fake access point could
  capture your credentials.
- Settings in flash are **not encrypted**, and a flash backup contains them.

Use it only on a network whose users you trust, and never commit real IDs, passwords or certificates.

## Troubleshooting
| Symptom | Try |
|---|---|
| No hotspot | hold BOOT 3-8 s after start-up and release; check the button GPIO |
| Cannot find the page on your network | check the router's device list or the serial console |
| Scan finds nothing | move closer; close the ConnectedLighting app; stop other bridges; power-cycle the light |
| A typed fixture never connects | scan for it instead, so its address type is detected |
| Fixture stays unavailable | check the lighting ID. `connect failed (13)` in the log means every configured fixture refused: other controllers (bridges, the Odelic app) may be holding them; see [Sharing the fixtures](#sharing-the-fixtures-with-other-controllers) |
| Home Assistant: "test/development certificate" | turn on the Matter Server's test-net DCL option, see [Not certified](#not-certified) |
| Matter pairing stops after "Joined the Thread network" | check that the hub can reach the device's address through the border router; the Matter Server log and the device's serial log show where it stops |
| Hub cannot add the device | allow pairing again; check phone Bluetooth and the Thread Border Router |
| A Zigbee hub does not follow changes made with the remote | the device sends attribute reports to the coordinator; check that it is still joined and the page shows the PAN ID |
| Colour temperature looks off | all fixtures are assumed to span 2700-6500 K (`KELVIN_WARM`/`KELVIN_COOL` in `main/protocol.h`) |
| Settings gone after an update | settings from an incompatible version are discarded; the merged binary also overwrites them |

## Development
See [CONTRIBUTING.md](.github/CONTRIBUTING.md) for the tools to install, the development loop, commit rules (Conventional
Commits, signed), agent skills, how to add a board or firmware, and how to release.

### Preview the web page without a board
Needs Python 3 and a C++17 compiler.

```sh
make preview                             # setup mode, http://localhost:8080
make preview MODE=normal                 # normal mode
python3 preview/serve.py --host 0.0.0.0  # reachable from a phone on your network
```

It runs the firmware's real page and form checks. Scan results are made up, nothing is written to disk, and the
pairing code is a sample without a QR image. Restart the script after editing `main/form.h`.

### Tests
`make test` runs the host tests (`test/host_test.cpp`: protocol, settings, forms, payloads, scheduling rules) with
sanitizers. They need no ESP-IDF. Format C++ with `clang-format -style=file -i` using the repository's `.clang-format`.

### Layout
| Path (in `main/`) | Contents |
|---|---|
| `app_main.cpp`, `button.h` | start-up, mode selection, button gestures |
| `led.*`, `board.*` | status LED patterns, antenna switch setup |
| `settings.h`, `config.*` | stored configuration (NVS); keep the layout, changing it discards saved settings |
| `wifi_net.*` | hotspot and network connection |
| `form.h`, `web_ui.*`, `text.h` | page, form checks, HTTP handlers, string helpers |
| `ble_scan.*` | fixture discovery in setup mode |
| `odelic_ble.*`, `ble_share.h`, `protocol.h` | the gateway Bluetooth connection, its scheduling rules (host-tested) and the Odelic protocol |
| `group.h` | the fixtures' states as one group, shared by the three firmwares |
| `matter_bridge.*`, `pairing.*`, `matter_payload.h`, `thread_route.cpp` | Matter endpoint, pairing window and code, route fix for replies to global addresses |
| `zigbee_bridge.*`, `zigbee_payload.h` | Zigbee light and joining (the SDK comes from `components/zigbee_sdk/`) |
| `mqtt_bridge.*`, `mqtt_payload.h` | MQTT client, Home Assistant discovery and message formats |

Repository layout:

| Path | Contents |
|---|---|
| `main/` | the firmware (table above) |
| `components/zigbee_sdk/` | brings the Zigbee SDK into the Zigbee build only |
| `config/` | `sdkconfig.<flavor>.defaults` (one per firmware), the partition tables, and `boards/` (one preset per board) |
| `docker/` | `Dockerfile` (builds the firmware) and `Dockerfile.builder` (ESP-IDF and esp-matter image) |
| `scripts/` | `build.sh`, `docker-build.sh` and `.cmd`, `docker-entry.sh` (runs inside Docker), `setup-macos.sh`, `release-version.sh` |
| `preview/`, `test/` | web page preview server, host tests |
| `.github/` | the workflows (`ci.yml`, the reusable `build.yml`, `release.yml`), `cliff.toml` (version and changelog rules) and `CONTRIBUTING.md` |
| `skills-lock.json` | the pinned agent skills; the installed copies are not committed (see CONTRIBUTING.md) |
| `CMakeLists.txt`, `sdkconfig.defaults`, `Makefile`, `version.txt` | the ESP-IDF project and the settings shared by all firmwares, shortcuts for the commands above, the firmware version |

## Credits and related projects
This project stands on the work of others, who worked out how the fixtures speak:
- **[derrickhayashi/odelic-esphome](https://github.com/derrickhayashi/odelic-esphome)**: an ESPHome component for
  the same fixtures (MIT). The Odelic protocol, the login and the command planning in `main/protocol.h` and
  `main/odelic_ble.cpp` are adapted from it.
- **[ryuuji/odelic-re-connected](https://github.com/ryuuji/odelic-re-connected)**: a Raspberry Pi toolkit with a
  Bluetooth daemon and a Matter bridge, and a detailed write-up of the protocol (MIT). A guide for understanding the
  mesh and the packet formats.
- **[AlpinePrefix: Odelic and Home Assistant](https://alpineprefix.com/technology/odelic-home-assistant/)**: a
  reverse-engineering write-up of an Odelic ceiling light, including how to identify a fixture's Bluetooth address.

None of these is an official Odelic product, and neither is this one.

## Licence
MIT, see [LICENSE](LICENSE). The copyright notice there is kept from the code this project adapts.

## Manufacturer name
Every firmware reports the manufacturer as `ODELIC` (upper case): Matter vendor name, the MQTT discovery device, and
the Zigbee Basic cluster (ManufacturerName). Keep it identical when adding a variant.
