#!/usr/bin/env bash
# macOS: installs ESP-IDF and esp-matter under ~/esp (Python from uv), then builds one board.
# Usage: scripts/setup-macos.sh [board]     default board: xiao_esp32c5
# Safe to run again; finished installs are skipped.
set -eo pipefail

BOARD=${1:-xiao_esp32c5}
ROOT=${ESP_ROOT:-$HOME/esp}
PROJECT=$(cd "$(dirname "$0")/.." && pwd)
IDF_VERSION=v6.0.2
ESP_MATTER_COMMIT=da68a3c654132ddd7f394594d9e71bc18abe5094  # keep in step with README.md

for tool in git brew uv; do
  command -v "$tool" >/dev/null || { echo "Install $tool first" >&2; exit 1; }
done
[ -f "$PROJECT/config/boards/$BOARD.defaults" ] || { echo "Unknown board: $BOARD" >&2; exit 1; }

echo "== System packages"
brew install cmake ninja dfu-util ccache pkg-config openssl

echo "== Python from uv"
unset VIRTUAL_ENV
uv python install 3.12
python=$(uv python find --python-preference only-managed 3.12)
python_dir=$(dirname "$python")
export PATH="$python_dir:$PATH"
python3 --version

mkdir -p "$ROOT"
export IDF_PATH=$ROOT/esp-idf-$IDF_VERSION
export ESP_MATTER_PATH=$ROOT/esp-matter

echo "== ESP-IDF $IDF_VERSION"
[ -d "$IDF_PATH/.git" ] || git clone --depth 1 -b "$IDF_VERSION" https://github.com/espressif/esp-idf.git "$IDF_PATH"
if [ ! -f "$IDF_PATH/.odelic-installed" ]; then
  git -C "$IDF_PATH" submodule update --init --recursive --depth 1
  "$IDF_PATH/install.sh" esp32c5,esp32c6
  touch "$IDF_PATH/.odelic-installed"
fi
. "$IDF_PATH/export.sh"

echo "== esp-matter"
if [ ! -f "$ESP_MATTER_PATH/.odelic-installed-$ESP_MATTER_COMMIT" ]; then
  [ -d "$ESP_MATTER_PATH/.git" ] || git init -q "$ESP_MATTER_PATH"
  git -C "$ESP_MATTER_PATH" fetch --depth 1 https://github.com/espressif/esp-matter.git "$ESP_MATTER_COMMIT"
  git -C "$ESP_MATTER_PATH" checkout -q FETCH_HEAD
  git -C "$ESP_MATTER_PATH" submodule update --init --depth 1
  (cd "$ESP_MATTER_PATH/connectedhomeip/connectedhomeip" &&
    ./scripts/checkout_submodules.py --platform esp32 darwin --shallow)
  (cd "$ESP_MATTER_PATH" && ./install.sh --no-host-tool)
  touch "$ESP_MATTER_PATH/.odelic-installed-$ESP_MATTER_COMMIT"
fi
. "$ESP_MATTER_PATH/export.sh"

echo "== Build $BOARD"
"$PROJECT/scripts/build.sh" "$BOARD"
