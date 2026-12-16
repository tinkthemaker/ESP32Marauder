# Fork changes vs upstream (justcallmekoko/ESP32Marauder v1.21.2)

Branch `cardputer-usb-cli`, base commit `4a03269` (upstream merge v1.21.2).
Scope: M5Stack Cardputer target only (`-DMARAUDER_CARDPUTER`). All changes
are additive; no upstream feature is removed or altered in behavior.

## Build

- `tools/build_cardputer_usb.sh` — arduino-cli build mirroring the upstream
  release CI (esp32 core 3.3.4, `PartitionScheme=min_spiffs,FlashSize=8M,
  PSRAM=disabled`, pinned library deps in `deps/`), plus **`CDCOnBoot=cdc`**
  in the FQBN. This single flag routes `Serial` to the USB-C port, which is
  what makes the whole CLI reachable without a UART adapter.
- `tools/flash_cardputer.sh` — esptool write of the merged image to COM3.
- `tools/serial_cmd.py` — minimal one-shot serial command helper.
- `tools/maractl.py` — full host client (sniff/ls/stat/md5/rm/download/
  upload/autorun/protocolinfo) with frame parsing and CRC verification.
- `platform.txt` in the esp32 core is patched with `-Wl,-zmuldefs`
  (same as upstream CI; required for the link to succeed).

## Source (`esp32_marauder/`)

### `CommandLine.h` / `CommandLine.cpp`
New admin commands, all with `@MARAUDER:{...}` framed-JSON output and
`wifi_scan_obj.scanning()` BUSY guards, behind `#ifdef HAS_SD` where noted:

- `rm` / `mkdir` / `mv` / `stat` / `md5` — SD file management (HAS_SD)
- `sdwrite <path>` — host→device upload; framed base64 `DATA`/`END` lines
  symmetric with upstream `sdstream`, CRC32-verified, partial files removed
  on failure, 15 s idle timeout. Enlarges the USB-CDC RX buffer to 8 KiB
  while receiving (default 256 B drops DATA lines). (HAS_SD)
- `autorun [-s <cmd>] [-c]` — persisted boot-time command

### `Settings.h` / `Settings.cpp`
- New `AutorunCmd` String setting: cache field, `_buildCache` parse,
  `loadSetting<String>` / `saveSetting` String-overload wiring, and an
  `ensureAutorunSetting()` migration in `begin()` so the entry is added to
  existing `settings.json` files without wiping them.

### `esp32_marauder.ino`
- `setup()`: after `cli_obj.RunSetup()`, loads `AutorunCmd` and runs it via
  `cli_obj.runCommand()` when non-empty.

## Verified on device

- `help`, `protocolinfo`, `recon`, `sniffprobe` → `/probe_N.pcap` capture
- `sdstream` download of a real pcap; `rm/mkdir/mv/stat/md5` incl. error paths
- `sdwrite` round trip: 1000-byte binary uploads byte-perfect (md5 match),
  corrupt CRC rejected with `CRC_MISMATCH` and no partial file
- `autorun -s sniffprobe`: reboot → `[Autorun]` fires → live capture with no
  host attached; `autorun -c` clears
