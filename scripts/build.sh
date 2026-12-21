#!/usr/bin/env bash
# Builds the firmware for one board. Needs the ESP-IDF and esp-matter export.sh scripts sourced.
# FLAVOR=matter (default), FLAVOR=mqtt or FLAVOR=zigbee selects which of the three firmwares to build.
set -euo pipefail
cd "$(dirname "$0")/.."

usage() {
  echo "Usage: scripts/build.sh <board> [OPTION=value ...]"
  echo "Boards:"
  for f in config/boards/*.defaults; do
    f=${f##*/}
    echo "  ${f%.defaults}"
  done
  echo "Example: scripts/build.sh xiao_esp32c6 ODELIC_EXTERNAL_ANTENNA=y"
  echo "         scripts/build.sh xiao_esp32c6 FLAVOR=mqtt"
  echo "         scripts/build.sh xiao_esp32c5 FLAVOR=zigbee   (ESP32-C5 and C6 boards)"
  exit 1
}

[ $# -ge 1 ] || usage
board=$1
shift
preset=config/boards/$board.defaults
[[ $board =~ ^[a-z0-9_]+$ && -f $preset ]] || usage
target=$(sed -n 's/^CONFIG_IDF_TARGET="\(.*\)"$/\1/p' "$preset")
[ -n "$target" ] || { echo "$preset does not set CONFIG_IDF_TARGET" >&2; exit 1; }

# FLAVOR is not a Kconfig option: it decides which sources, components and sdkconfig fragment are used.
flavor=matter
options=()
for option in "$@"; do
  case $option in
    FLAVOR=*) flavor=${option#FLAVOR=} ;;
    *) options+=("$option") ;;
  esac
done
[[ $flavor == matter || $flavor == mqtt || $flavor == zigbee ]] || usage
# The Zigbee firmware needs an IEEE 802.15.4 radio and esp-zigbee-lib 2.x, which has libraries for the ESP32-C5 and C6.
if [ "$flavor" = zigbee ] && [ "$target" != esp32c5 ] && [ "$target" != esp32c6 ]; then
  echo "The Zigbee firmware is only provided for ESP32-C5 and ESP32-C6 boards ($board is $target)." >&2
  exit 1
fi

# All firmwares keep the NVS partition layout and settings keys, so flashing another one's update file keeps the
# settings. The Matter names stay as they were.
# The files carry the version they were built with (same rule as CMakeLists.txt: ODELIC_VERSION, else version.txt).
version=${ODELIC_VERSION:-$(head -n 1 version.txt)}
if [ "$flavor" = matter ]; then
  build=$PWD/build/$board
else
  build=$PWD/build/$board-$flavor
fi
name=odelic-$flavor-$version-$board
project=odelic_$flavor
dist=$PWD/dist
mkdir -p "$build"

# Options given on the command line override the board preset.
: > "$build/options.defaults"
for option in ${options[@]+"${options[@]}"}; do
  [[ $option =~ ^(CONFIG_)?([A-Z0-9_]+)=(.*)$ ]] || usage
  key=${BASH_REMATCH[2]}
  value=${BASH_REMATCH[3]}
  # Kconfig wants strings quoted; switches and numbers bare.
  if [[ $key == *_PASSWORD || ! $value =~ ^(y|n|-?[0-9]+|0x[0-9A-Fa-f]+)$ ]]; then
    value=\"$value\"
  fi
  echo "CONFIG_$key=$value" >> "$build/options.defaults"
done

# Regenerate the configuration every time, so that the preset and options are what gets built.
rm -f "$build/sdkconfig"
args=(-B "$build" -D "IDF_TARGET=$target" -D "SDKCONFIG=$build/sdkconfig" -D "ODELIC_FLAVOR=$flavor"
      -D "SDKCONFIG_DEFAULTS=sdkconfig.defaults;config/sdkconfig.$flavor.defaults;$preset;$build/options.defaults")
idf.py "${args[@]}" build
idf.py "${args[@]}" merge-bin -o merged-binary.bin

mkdir -p "$dist"
cp "$build/merged-binary.bin" "$dist/$name.bin"                # first install, flash at 0x0
cp "$build/$project.bin" "$dist/$name-update.bin"         # update, flash at 0x20000
cp "$build/flasher_args.json" "$dist/$name-flasher-args.json"  # all parts and their offsets
# The two parts besides the application, to flash them without the merged image (which also erases the settings).
cp "$build/bootloader/bootloader.bin" "$dist/$name-bootloader.bin"              # at 0x2000
cp "$build/partition_table/partition-table.bin" "$dist/$name-partition-table.bin"  # at 0xC000
echo "Firmware for $board ($target): dist/$name.bin"
