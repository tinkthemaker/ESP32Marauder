#!/usr/bin/env bash
# Flash a built Marauder image to the Cardputer (ESP32-S3, 8MB).
# Uses the merged image produced by arduino-cli (bootloader+partitions+app in one file).
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
PORT="${PORT:-COM3}"
IMG="${1:-$REPO_ROOT/build/esp32_marauder.ino.merged.bin}"

[ -f "$IMG" ] || { echo "image not found: $IMG"; exit 1; }

esptool --chip esp32s3 --port "$PORT" --baud 921600 write-flash \
  --flash-mode dio --flash-freq 80m --flash-size 8MB \
  0x0 "$IMG"

echo "Flashed $IMG to $PORT"
