#!/usr/bin/env bash
set -euo pipefail

PROJECT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
EXTRA_GROUP_ARGS=()

if getent group dialout >/dev/null; then
	EXTRA_GROUP_ARGS+=(--group-add "$(getent group dialout | cut -d: -f3)")
fi

if getent group uucp >/dev/null; then
	EXTRA_GROUP_ARGS+=(--group-add "$(getent group uucp | cut -d: -f3)")
fi

docker run --rm -it \
  --privileged \
  "${EXTRA_GROUP_ARGS[@]}" \
  -v /dev:/dev \
  -v /dev/bus/usb:/dev/bus/usb \
  -v "$PROJECT_DIR:/project" \
  -w /project \
  --network host \
  zephyrprojectrtos/zephyr-build:latest \
  bash
