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

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
# Any subsequent 'west update' may reset modules/hal/espressif; reapply cleanly.
python3 "$SCRIPT_DIR/prepare-hal-espressif.py" --apply
