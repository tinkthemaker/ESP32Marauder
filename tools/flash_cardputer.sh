#!/usr/bin/env bash
# Flash a built Marauder image to the Cardputer (ESP32-S3, 8MB).
#
#   flash_cardputer.sh [app.bin]            app only; keeps settings and Wi-Fi
#   flash_cardputer.sh --full [merged.bin]  bootloader+partitions+app; for a new
#                                           board. ERASES saved settings.
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
PORT="${PORT:-COM3}"

FULL=0
if [ "${1:-}" = "--full" ]; then FULL=1; shift; fi

if [ "$FULL" = 1 ]; then
  IMG="${1:-$REPO_ROOT/build/esp32_marauder.ino.merged.bin}"
else
  IMG="${1:-$REPO_ROOT/build/esp32_marauder.ino.bin}"
  case "$IMG" in
    *merged*) echo "$IMG is a full image; use --full (erases saved settings)" >&2; exit 1 ;;
  esac
fi

[ -f "$IMG" ] || { echo "image not found: $IMG" >&2; exit 1; }

flash() {
  esptool --chip esp32s3 --port "$PORT" --baud 921600 write-flash \
    --flash-mode dio --flash-freq 80m --flash-size 8MB "$@"
}

if [ "$FULL" = 1 ]; then
  flash 0x0 "$IMG"
else
  # A blank otadata (0xe000) makes the bootloader pick app0, even if an SD
  # update last booted app1.
  OTADATA="$(mktemp)"
  trap 'rm -f "$OTADATA"' EXIT
  head -c 8192 /dev/zero | tr '\0' '\377' > "$OTADATA"
  flash 0xe000 "$OTADATA" 0x10000 "$IMG"
fi

echo "Flashed $IMG to $PORT"
