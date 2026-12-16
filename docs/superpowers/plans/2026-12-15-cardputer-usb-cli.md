# Cardputer USB Serial CLI Build — Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** A Marauder build for M5Stack Cardputer whose full serial CLI runs over USB-C, extended with agent-oriented file management, host→device upload, and autorun-on-boot.

**Architecture:** Fork of `justcallmekoko/ESP32Marauder` (tinkthemaker/ESP32Marauder, cloned at `E:\Projects\ESP32Marauder-Cardputer`). The stock Cardputer FQBN gains `CDCOnBoot=cdc` so Arduino `Serial` binds to the USB-CDC peripheral — moving the existing `CommandLine` interface onto the USB port. New CLI commands are added in `CommandLine.cpp` following its existing `*_CMD`/`HELP_*` constants pattern and the `@MARAUDER:{...}` JSON framing used by `sdstream`.

**Tech Stack:** arduino-cli, esp32:esp32 core 3.3.4 (dev-index URL), C++/Arduino sketch, esptool, pyserial (host verification via `uv run --with pyserial`).

**Spec:** `docs/superpowers/specs/2026-12-15-cardputer-usb-cli-design.md`

## Global Constraints

- Exact FQBN: `esp32:esp32:esp32s3:CDCOnBoot=cdc,PartitionScheme=min_spiffs,FlashSize=8M,PSRAM=disabled`
- Build flag: `--build-property "compiler.cpp.extra_flags='-DMARAUDER_CARDPUTER'"`
- Platform: `esp32:esp32@3.3.4` via `https://github.com/espressif/arduino-esp32/releases/download/3.3.4/package_esp32_dev_index.json`
- platform.txt patch (matches upstream CI): append `-Wl,-zmuldefs` to `compiler.c.elf.extra_flags=`; in every `esp32-arduino-libs` `cpp_flags` file replace `-fexceptions` with `-fno-exceptions`
- TFT_eSPI pinned at Bodmer V2.5.34 with repo `User_Setup_marauder_m5cardputer.h` selected in `User_Setup_Select.h`
- Flash offsets: bootloader 0x0, partition-table 0x8000, ota-data 0xE000, app 0x10000; `--flash-mode dio --flash-freq 80m --flash-size 8MB`
- Host serial notes: opening COM3 resets the device (`rst:0x15`); wait ~6s for boot before writing; 115200 baud
- New framed-protocol output must use `@MARAUDER:` JSON envelopes like the existing `sdstream`

## Review Focus

- Serial open-resets-device: every host-side check must sleep ≥6s after open before writing (device mid-boot eats commands silently)
- A running sniffer must be `stopscan`'d before `sdstream`/`sdwrite` (device returns BUSY otherwise)
- `sdwrite` must reject a CRC mismatch and not leave a corrupt file looking successful
- `autorun` must not brick boot when SD is absent (StartScan without SD must fail soft, not loop-boot)
- CLI writes during heavy promiscuous traffic: chunked base64 must not be truncated under load (verify CRC on a large pcap, not just a small file)

---

### Task 1: arduino-cli toolchain + unmodified baseline build

**Files:**
- Create: `tools/build_cardputer_usb.sh`

**Interfaces:**
- Produces: `./esp32_marauder/build/esp32.esp32.esp32s3/esp32_marauder.ino.bin` and companion `*.bootloader.bin`, `*.partitions.bin`, `boot_app0.bin` (from the esp32 arduino core tools dir).

- [ ] **Step 1: Install arduino-cli and esp32 core**

```bash
curl -fsSL https://downloads.arduino.cc/arduino-cli/arduino-cli_latest_Windows_64bit.zip -o /tmp/acli.zip
# unzip to a tools dir on PATH
arduino-cli config init --additional-urls "https://github.com/espressif/arduino-esp32/releases/download/3.3.4/package_esp32_dev_index.json"
arduino-cli core update-index
arduino-cli core install esp32:esp32@3.3.4
```
Expected: `arduino-cli core list` shows `esp32:esp32 3.3.4`.

- [ ] **Step 2: Materialize the library set**

`git submodule update --init esp32_marauder/libraries` (TFT_eSPI is the justcallmekoko fork). Then clone the pinned Custom* libs into `deps/` at repo root, mirroring CI: ESP32Async/ESPAsyncWebServer v3.8.1, Bodmer/TFT_eSPI V2.5.34 → `deps/CustomTFT_eSPI` (copy `User_Setup*.h` in, uncomment the m5cardputer include in `User_Setup_Select.h`), PaulStoffregen/XPT2046_Touchscreen v1.4, lvgl/lv_arduino 3.0.0, Bodmer/JPEGDecoder 1.8.0, h2zero/NimBLE-Arduino 2.3.8, adafruit/Adafruit_NeoPixel 1.12.0, bblanchon/ArduinoJson v6.18.2, ivanseidel/LinkedList v1.3.3, plerup/espsoftwareserial 8.1.0, adafruit/Adafruit_BusIO 1.15.0, adafruit/Adafruit_MAX1704X 1.0.2, marian-craciunescu/ESP32Ping 1.6, ESP32Async/AsyncTCP v3.4.8, stevemarple/MicroNMEA v2.0.6, plus `libraries/Adafruit_TCA8418` → `deps/CustomAdafruit_TCA8418`.

- [ ] **Step 3: Patch platform.txt per upstream CI**

Apply the two sed edits from Global Constraints to the installed esp32 platform files under `%LOCALAPPDATA%/Arduino15/packages/esp32/`.

- [ ] **Step 4: Write `tools/build_cardputer_usb.sh`**

Runs `arduino-cli compile` on `esp32_marauder/esp32_marauder.ino` with the FQBN, build-property flag, and `--libraries deps` (or `-libraries` flag per arg name) — parameterize FQBN so the CDC flag lives in one place at the top of the script.

- [ ] **Step 5: Baseline compile (stock FQBN, no changes)**

Run the build with the stock FQBN first.
Expected: `esp32_marauder.ino.bin` produced in `esp32_marauder/build/esp32.esp32.esp32s3/`; compile may take several minutes.

- [ ] **Step 6: Commit**

```bash
git add tools/build_cardputer_usb.sh deps/.gitkeep
git commit -m "add arduino-cli build script mirroring upstream CI"
```
(`deps/` contents gitignored — add `deps/*` to `.gitignore` except `.gitkeep`.)

---

### Task 2: CDC-on-boot build, flash, verify CLI over USB

**Files:**
- Create: `tools/serial_cmd.py` (host helper), `tools/flash_cardputer.sh`
- Modify: `tools/build_cardputer_usb.sh` (FQBN now includes `CDCOnBoot=cdc`)

**Interfaces:**
- Produces: `serial_cmd.py "<command>" [seconds]` — opens COM3, waits for boot, sends command, prints device output.

- [ ] **Step 1: Write `tools/serial_cmd.py`**

pyserial helper honoring the host-serial constraint: open port → `time.sleep(6)` → `reset_input_buffer()` → write `cmd + \r\n` → read until 4s of silence → print. Use `write_timeout=5`.

- [ ] **Step 2: Build with `CDCOnBoot=cdc` in the FQBN**

- [ ] **Step 3: Write `tools/flash_cardputer.sh` + flash**

esptool write of `*.bootloader.bin` @0x0, `*.partitions.bin` @0x8000, `boot_app0.bin` @0xE000 (from the esp32 core `tools/partitions/` dir), `*.ino.bin` @0x10000, with the Global Constraints flash args, preceded by `erase-flash`.
Expected: "Hash of data verified." then hard reset.

- [ ] **Step 4: Verify the CLI answers over USB**

Run: `python tools/serial_cmd.py "help" 15`
Expected: `COMMAND: help` echo + the command help list ending at the `>` prompt — i.e., what Bruce's CLI did but Marauder-flavored.

- [ ] **Step 5: Verify a scan + file round trip**

`serial_cmd.py "sniffprobe" 10` (expect "Starting Probe sniff. Stop with stopscan"), wait ~20s of real capture, `serial_cmd.py "stopscan" 8`, `serial_cmd.py "ls" 8` — expect a pcap filename; then `serial_cmd.py "sdstream <file>" 30` — expect `@MARAUDER:...begin` / `DATA:` lines / `...success...crc32`.

- [ ] **Step 6: Commit**

```bash
git add tools/serial_cmd.py tools/flash_cardputer.sh tools/build_cardputer_usb.sh
git commit -m "enable USB-CDC serial CLI for Cardputer build"
```

---

### Task 3: SD file-management commands (`rm`, `mkdir`, `mv`, `stat`, `md5`)

**Files:**
- Modify: `esp32_marauder/CommandLine.cpp`, `esp32_marauder/CommandLine.h`, `esp32_marauder/lang_var.h` (wherever `*_CMD`/`HELP_*` constants live — confirm at edit time)

**Interfaces:**
- Produces: CLI commands `rm <path>`, `mkdir <path>`, `mv <old> <new>`, `stat <path>`, `md5 <path>`; each prints `@MARAUDER:{...}` JSON result. `sd_obj` (SDInterface) is the file-system handle — extend it if a needed operation is missing rather than bypassing it.

- [ ] **Step 1: Add command constants + help strings** following the existing `SD_STREAM_CMD`/`HELP_SD_STREAM_CMD` pattern.

- [ ] **Step 2: Implement handlers** in `CommandLine.cpp` next to the `ls`/`sdstream` handlers; guard with `#ifdef HAS_SD`, return framed `@MARAUDER:` success/error JSON (codes like `NOT_FOUND`, `FAILED`).

- [ ] **Step 3: Build + flash** (Tasks 1–2 scripts).

- [ ] **Step 4: On-device verify**

`mkdir /agent_test`, `stat /agent_test` (expect dir exists), `mv`, `md5` on a known file, `rm` cleanup — each returning framed JSON.
Expected: every command echoes `COMMAND:` then a `@MARAUDER:{...,"status":"success"}` line.

- [ ] **Step 5: Commit**

```bash
git commit -am "cli: add rm/mkdir/mv/stat/md5 SD management commands"
```

---

### Task 4: `sdwrite <path>` — host→device base64 upload

**Files:**
- Modify: `esp32_marauder/CommandLine.cpp`, `esp32_marauder/CommandLine.h` (+ same constants file), and reuse `marauder::sdStreamCrc32Update/Finish` from `SdStreamProtocol.h` and `UploadStreamBuffer` from `UploadStreamBuffer.h`

**Interfaces:**
- Consumes: `marauder::sdStreamCrc32Update(uint32_t, const uint8_t*, size_t)` / `sdStreamCrc32Finish`
- Produces: `sdwrite <path>` — device replies `@MARAUDER:...begin`, reads `@MARAUDER:DATA:<b64>` lines from serial until `END:<crc32hex>` line, writes SD file, validates CRC, replies framed success/error (`CRC_MISMATCH`, `SD_NOT_READY`, `BUSY`).

- [ ] **Step 1: Define wire format** — symmetric with sdstream: host sends `SDWRITE <path>` then `@MARAUDER:DATA:<base64>` lines then `@MARAUDER:END:<crc32>`. Document in `docs/serial-cli.md` (Task 6 refines full doc; record format now).

- [ ] **Step 2: Implement** — line-buffered read loop using `Serial.readStringUntil('\n')` with a timeout, `mbedtls_base64_decode` per line, append via `SDInterface` file handle, CRC32 over received bytes, compare vs `END` value; on mismatch delete the partial file and return error.

- [ ] **Step 3: Build + flash + verify round trip**

Host side: `serial_cmd.py`-style python sends a known-size binary; on device `md5 <path>` must match the host file's MD5. Also test a deliberate wrong CRC → expect `CRC_MISMATCH` and no file.

- [ ] **Step 4: Commit**

```bash
git commit -am "cli: add sdwrite base64 upload command"
```

---

### Task 5: `autorun` setting — boot into a capture mode

**Files:**
- Modify: `esp32_marauder/esp32_marauder.ino` (setup tail), `CommandLine.cpp` (settings passthrough is generic — likely no change needed since `settings -s <name> <value>`/`enable|disable` already persist arbitrary keys via `settings_obj.saveSetting` — confirm and only add the reader)

**Interfaces:**
- Consumes: `settings_obj.saveSetting<String>(key, value)` / `loadSetting` (check actual API names at edit time — Settings class is JSON-over-SPIFFS)
- Produces: on boot, if `autorun` setting is non-empty, call `wifi_scan_obj.StartScan(<mode const>, TFT_MAGENTA)` for modes `probe`→`WIFI_SCAN_PROBE`, `recon`→`WIFI_SCAN_RECON` (verify const names in `WiFiScan.h`), `wardrive`→`WIFI_SCAN_WAR_DRIVE` if it exists.

- [ ] **Step 1: Find the boot sequence end** in `esp32_marauder.ino` `setup()` where settings/SD are initialized; insert autorun check there (after SD mount, before main loop).

- [ ] **Step 2: Implement** — read `autorun` string setting; map to scan-mode constant; guard: skip if `!sd_obj.supported` (log to Serial instead); call StartScan.

- [ ] **Step 3: Build + flash + verify**

`serial_cmd.py "settings -s autorun probe"` then `power reboot` (or unplug/replug + reopen port); expected serial output shows probe sniff start without any command. Then `settings -r`/`settings disable autorun` to reset.

- [ ] **Step 4: Commit**

```bash
git commit -am "add autorun setting to launch a capture on boot"
```

---

### Task 6: Docs, host client polish, final release flash

**Files:**
- Create: `docs/serial-cli.md`, `FORK_CHANGES.md`, `tools/maractl.py` (proper host client: `send`, `ls`, `download`, `upload`, `sniff <mode> <secs>` subcommands)
- Modify: `README.md` (fork banner: what this fork is + pointer to docs)

**Interfaces:**
- Produces: `maractl.py` as the canonical agent entrypoint (wraps the open-wait-send-read lifecycle + `@MARAUDER:` framing + base64/CRC handling for both directions).

- [ ] **Step 1: Write `maractl.py`** implementing: `send <cmd>`, `ls [dir]`, `download <path> <local>` (sdstream + CRC verify), `upload <local> <path>` (sdwrite), `sniff probe|beacon|raw <seconds> [outfile]` (start, wait, stopscan, ls, download newest pcap).

- [ ] **Step 2: Write `docs/serial-cli.md`** — the full agent contract: connection behavior (open resets, 6s boot wait, 115200), command list incl. new commands, `@MARAUDER:` framing spec for sdstream/sdwrite both directions with CRC32, error codes.

- [ ] **Step 3: Write `FORK_CHANGES.md`** — enumerate every diff vs upstream (FQBN flag, new commands, autorun) with file refs for future rebases.

- [ ] **Step 4: README fork banner** — top-of-file section: purpose, build instructions pointing at `tools/`, docs pointer. Keep upstream README intact below.

- [ ] **Step 5: Final build + flash + acceptance sweep**

Fresh build → flash → run through: `help`, `sniffprobe` 30s, `stopscan`, `ls`, `download` the pcap (CRC ok), `upload` a test file + `md5` verify, `rm` cleanup, `stat`. All green = done.

- [ ] **Step 6: Commit + push**

```bash
git add docs tools FORK_CHANGES.md README.md
git commit -m "add agent serial-cli docs, host client, and fork changelog"
git push
```
