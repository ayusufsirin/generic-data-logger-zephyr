#!/usr/bin/env bash
set -euo pipefail

PROJECT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

# Keep the Zephyr workspace inside the project directory, like the simple
# blinky example. No Dockerfile, docker-compose, zdev wrapper, or named volumes.
docker run --rm -it \
  --privileged \
  --network host \
  -v /dev:/dev \
  -v /dev/bus/usb:/dev/bus/usb \
  -v "$PROJECT_DIR:/project" \
  -w /project \
  zephyrprojectrtos/zephyr-build:latest \
  bash
