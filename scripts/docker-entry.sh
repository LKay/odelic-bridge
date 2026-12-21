#!/usr/bin/env bash
# Runs inside the Docker build (see docker/Dockerfile): builds the board in $BOARD, or every board for "all".
set -euo pipefail
cd "$(dirname "$0")/.."

if [ "${BOARD:-}" = all ]; then
  boards=()
  for f in config/boards/*.defaults; do
    f=${f##*/}
    boards+=("${f%.defaults}")
  done
else
  boards=("${BOARD:?set BOARD}")
fi

read -r -a options <<< "${OPTIONS:-}"
for board in "${boards[@]}"; do
  bash scripts/build.sh "$board" ${options[@]+"${options[@]}"}
done
