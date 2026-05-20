#!/usr/bin/env bash
set -euo pipefail

ZEPHYR_REF="${ZEPHYR_REF:-v4.4.0}"

if [[ -d .west ]]; then
  echo "Zephyr west workspace already exists. Skipping west init."
else
  west init -m https://github.com/zephyrproject-rtos/zephyr --mr "$ZEPHYR_REF" .
fi

west update
west zephyr-export
