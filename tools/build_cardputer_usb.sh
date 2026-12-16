#!/usr/bin/env bash
# Build ESP32 Marauder for M5Stack Cardputer (original) with USB-CDC serial CLI.
# Mirrors upstream CI (build_parallel.yml): same core, same pinned libs, same patches.
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$REPO_ROOT"

# ---------- build configuration (the fork's one functional change) ----------
# Override FQBN env var to build the stock target (e.g. for a baseline build).
CDC_FLAG="CDCOnBoot=cdc"
FQBN="${FQBN:-esp32:esp32:esp32s3:${CDC_FLAG},PartitionScheme=min_spiffs,FlashSize=8M,PSRAM=disabled}"
BOARD_FLAG="MARAUDER_CARDPUTER"
SKETCH="esp32_marauder/esp32_marauder.ino"
LIBS_DIR="$REPO_ROOT/deps"

# locate arduino-cli
if ! command -v arduino-cli >/dev/null 2>&1; then
  for cand in "$REPO_ROOT/../cardputer/arduino-cli/arduino-cli.exe" "$HOME/bin/arduino-cli.exe"; do
    [ -x "$cand" ] && PATH="$(dirname "$cand"):$PATH" && break
  done
fi
command -v arduino-cli >/dev/null 2>&1 || { echo "arduino-cli not found on PATH"; exit 1; }

echo "FQBN: $FQBN"
echo "Flag: -D$BOARD_FLAG"
arduino-cli compile \
  --fqbn "$FQBN" \
  --warnings none \
  --build-property "compiler.cpp.extra_flags=-D$BOARD_FLAG" \
  --libraries "$LIBS_DIR" \
  --output-dir "$REPO_ROOT/build" \
  "$SKETCH"

echo "Build output in $REPO_ROOT/build/"
ls -la "$REPO_ROOT/build/"*.bin
