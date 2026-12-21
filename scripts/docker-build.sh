#!/usr/bin/env bash
# macOS and Linux: builds the firmware with Docker into dist/.
# Usage: scripts/docker-build.sh [board|all] ["NAME=value NAME=value"]
set -euo pipefail
# Bash reads a script while running it; the braces make it read this one whole first, so that
# editing the file during a long build cannot break the run.
{
cd "$(dirname "$0")/.."
command -v docker >/dev/null || { echo "Install Docker first" >&2; exit 1; }
# Everything printed here is also kept in build/docker.log, to read after a failure.
mkdir -p build
exec > >(tee build/docker.log) 2>&1
export DOCKER_BUILDKIT=1
# Instant when the builder image is unchanged: Docker reuses its cached layers.
docker build --progress=plain -f docker/Dockerfile.builder -t odelic-builder .
docker build --progress=plain -f docker/Dockerfile \
  --build-arg "BOARD=${1:-xiao_esp32c5}" --build-arg "OPTIONS=${2:-}" \
  --build-arg "VERSION=${ODELIC_VERSION:-}" --output dist .
echo "Firmware is in $PWD/dist/"
exit
}
