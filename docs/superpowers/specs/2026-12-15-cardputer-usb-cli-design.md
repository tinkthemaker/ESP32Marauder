# Cardputer USB Serial CLI Build — Design

## Intent

Run ESP32 Marauder on the M5Stack Cardputer with a **fully agent-drivable
serial CLI over the USB-C port**. The host (a coding agent on the PC) must be
able to start/stop sniffers, manage captured pcaps on the SD card, and pull
files off the device — no on-device button presses required.

Why: this is the capture front-end for a pcap → database → OSINT-enrichment
pipeline on the PC. The CLI is the primary interface; the screen is incidental.

## Background (verified facts)

- The stock Marauder Cardputer build (v1.21.1) routes `Serial` to UART0
  (GPIO43/44), not the USB port: its CI FQBN is
  `esp32:esp32:esp32s3:PartitionScheme=min_spiffs,FlashSize=8M,PSRAM=disabled`
  with **no `CDCOnBoot` flag** (defaults to disabled on ESP32-S3). Confirmed:
  writes to the device's CDC port time out; the firmware never drains it.
- Marauder's `CommandLine.cpp` uses the Arduino `Serial` object everywhere.
  With `CDCOnBoot=cdc_enabled`, `Serial` binds to the USB-CDC peripheral —
  **no source changes needed** for the CLI to work over USB-C.
- The CLI already contains the agent-oriented pieces we wanted to add:
  - `ls <dir>` — list SD files
  - `sdstream <path>` — streams an SD file over serial as framed
    `@MARAUDER:DATA:<base64>` chunks with CRC32 (`SdStreamProtocol.h`)
  - `protocol_info [--machine]` — machine-readable capability dump
  - `recon`, `sniffprobe`, `sniffbeacon`, `sniffraw`, `wardrive`,
    `stopscan`, `save`, `load`, `select`, `list`, `info`, `settings` — the
    full capture command surface
- Flash layout (from the official installer manifest): bootloader @ 0x0,
  partition table @ 0x8000, ota-data @ 0xE000, app @ 0x10000; 8MB flash,
  dio/80m. `min_spiffs` partition scheme gives a ~3MB app slot (stock table
  only had 1.28MB — this is why the full install set matters).

## Approaches considered

1. **Rebuild Marauder with `CDCOnBoot=cdc_enabled` (chosen).** One build-flag
   change on an existing compile; every CLI command plus the sdstream
   protocol moves to USB. No new code to maintain.
2. Fork Bruce instead: its USB CLI already works, but its `sniffer` command
   crashes on Cardputer (v1.17) and it lacks Marauder's probe/station modes —
   more porting work for less capability.
3. Purpose-built minimal firmware: cleanest fit for the pipeline but
   reimplements channel hopping, IE parsing, and pcap writing that Marauder
   already ships.

## What gets built

- This fork (`tinkthemaker/ESP32Marauder`) as the project repo.
- `tools/build_cardputer_usb.sh` — arduino-cli build of the `esp32_marauder`
  sketch for `esp32s3` with the stock FQBN **plus** `CDCOnBoot=cdc_enabled`,
  pinned to the dependency set from upstream CI (esp32 core 3.3.4,
  TFT_eSPI + `User_Setup_marauder_m5cardputer.h`, NimBLE 2.3.8,
  ESPAsyncWebServer fork).
- `tools/flash_cardputer.sh` — esptool write of the produced
  bootloader/partitions/app at the documented offsets.
- `docs/serial-cli.md` — the agent-facing CLI contract: framed
  `@MARAUDER:` protocol, command list, sdstream usage, host-side pyserial
  client quirks (open-resets-device → wait for boot before sending).
- If source edits turn out to be needed (e.g., `Serial` init ordering),
  they land as a minimal patch, documented in `FORK_CHANGES.md`.

## Added features (chosen over Bruce/other-firmware ports)

Surveyed Bruce, Nemo, Ghost ESP, VANGUARD, M5Launcher. Everything else
they offer is either already in Marauder's CLI or out of scope. These
three additions complete the agent-facing interface:

1. **SD file management commands** — `rm`, `mkdir`, `mv`/`rename`,
   `stat`, `md5`. Thin wrappers over the existing `SDInterface`, so the
   host can delete old pcaps and organize capture dirs. Output follows
   the existing `@MARAUDER:` JSON-framed style.
2. **`sdwrite <path>`** — host→device file upload, the symmetric twin of
   `sdstream`: host sends framed `@MARAUDER:DATA:<base64>` chunks, device
   writes to SD and validates CRC32. For pushing config/SSID lists.
3. **Autorun setting** — persisted flag (e.g. `settings autorun recon`)
   that launches a chosen capture on power-up for headless field runs:
   plug into a power bank, it sniffs.

## Deferred

- Structured BLE device inventory → file logging: neither firmware does
  this well; real feature add, candidate follow-up.

## Non-goals

- No new sniffing features or UI work.
- No WiFi/WebUI remote control (USB serial is the interface).
- No changes to upstream behavior for other targets.

## Risks / open questions

- `CDCOnBoot` changes which USB endpoint enumerates; esptool flashing may
  need a manual download-mode entry (hold G0-style) afterwards. To verify.
- Boot ROM output over the new endpoint may interleave with CLI traffic;
  the host client must wait for boot before sending commands.
- arduino-cli + library setup on Windows is the bulk of the work; if the
  exact CI toolchain fights back, fallback is arduino-cli install of
  matching library versions from upstream's workflow file.
