# Fork changes vs upstream (justcallmekoko/ESP32Marauder v1.21.2)

Branch `cardputer-usb-cli`, base commit `4a03269` (upstream merge v1.21.2).
Scope: M5Stack Cardputer v1.0 target (`-DMARAUDER_CARDPUTER`). All changes are
additive or scoped under `MARAUDER_CARDPUTER`; no upstream target is broken.

## Identity & Hardware Unlocks (`NEURAL MARAUDER v1.21.2-NM1`)

- **Tactical Amber Theme & Branding** (`configs.h`, `Display.cpp`, `lang_var.h`,
  `CommandLine.h`, `MenuFunctions.cpp`):
  - Custom `NEURAL MARAUDER` vector boot splash on the 240×135 ST7789 display
    with neural-hex emblem, Tactical Amber (`0xFD20` / `0xFEA0` / `0x7A40`)
    palette, dark-amber status bar (`0x20E0`), and compact serial ASCII banner.
- **Cardputer v1.0 Onboard Hardware Unlocks** (`configs.h`, `MenuFunctions.cpp`):
  - Enabled `HAS_BATTERY` (`BATTERY_ADC_PIN 10`) and `HAS_NEOPIXEL_LED` (`PIN 21`)
    for `MARAUDER_CARDPUTER` (previously gated to `MARAUDER_CARDPUTER_ADV` only).
  - Updated `MenuFunctions::battery()` so ADC battery readings render in the
    status bar without requiring an I2C fuel gauge.

## `NeuralCore` Subsystem (`esp32_marauder/NeuralCore.h`, `NeuralCore.cpp`)

- **NS4168 I2S Speaker (`GPIO41/43/42`)**: Short-tone synthesizer (`playTone`,
  `playChime`, `playBeep`, `playAlert`, `playSiren`) that shuts down I2S after
  each tone to eliminate idle hiss and respects the persisted `StealthAudio`
  setting.
- **IR Transmitter (`GPIO44`)**: 38 kHz NEC (`ir nec <addr> <cmd>`) and raw
  timing sequence transmitter (`ir raw <freq_hz> <us,...>`) via ESP32 LEDC.
- **State-Driven NeoPixel Status LED**: Throttled non-blocking LED status
  (breathing amber idle, pulsing amber/cyan scanning, green sync flash, red
  alert blink) without interfering with manual `led -s` / `led -p rainbow`.
- **Lock-Free Event Queue & Watchdogs**: Fixed-size POD ring buffer fed from
  Wi-Fi/NimBLE callbacks (`WiFiScan.cpp`) and drained safely on `loop()`:
  - **BLE JSONL SD Logger** (`/ble/ble_<N>.jsonl`) with 64-entry 5 s MAC
    deduplication LRU.
  - **Deauth Burst Watchdog** (alerts on >=5 deauth/disassoc frames in 5 s).
  - **Persistent Watchlist** (`/neural_watchlist.json` on SPIFFS, up to 16 MAC
    prefix or SSID substring rules).
  - **NDJSON Live Stream** (`stream on|off` -> `@MARAUDER:{"event":...}`).
- **Field Profiles & Timed Missions**: `probe`, `ble`, `watchdog`, `wardrive`,
  and `stealth` profiles; `mission start <spec> [--loop]` with SD low-space
  guard (<16 MB free).
- **Cardputer Home screen** (`CardputerMenu.*`, `CardputerUI.*`,
  `MenuFunctionsCardputer.cpp`, original Cardputer only): six numbered sections in
  place of the nested Marauder menus, one set of keys on every screen, key help on
  `?`, and a typing page that reads the keyboard. Sections launch the shared
  Marauder tools by name, so upstream tools stay where they are.
  `tools/test_cardputer_menu.py` fails when a shared tool has no place in them.
- **Ask screen** (`AskScreen.*`, `CardputerAsk.*`, original Cardputer only): `Space`
  opens a typing page that finds tools by name and, with the Pi in `hub/` plugged in,
  asks Claude, or a model on OpenRouter or Mistral. It also shows approvals, the network permission form and check results.
  `tools/test_cardputer_ask.py` fails when it and `hub/PROTOCOL.md` drift apart.
- **Running screen (Agent HUD)**: What is running, time left, AP/client/probe/BLE
  counts, last alert, SD and sound. Opens when a profile or mission starts.

## Serial CLI & Settings (`CommandLine.h/.cpp`, `settings.h/.cpp`, `esp32_marauder.ino`)

- Original fork commands: `rm`, `mkdir`, `mv`, `stat`, `md5`, `sdwrite`,
  `autorun [-s <cmd>] [-c]`.
- Added AI-native framed `@MARAUDER:` commands: `ping`, `status`,
  `ls [path] [--json]`, `list -a/-c/-b/-p/-t/-f [--json]`, `stream`, `blelog`,
  `profile`, `mission`, `watchlist`, `audio`, `ir`, `hud`, and expanded
  `protocolinfo`.
- Added persisted `StealthAudio` and `AgentHud` boolean settings with
  non-destructive SPIFFS migration in `Settings::begin()`.

## Host Tooling (`tools/`)

- `tools/maractl.py` — Zero-reset USB-CDC client (holds DTR/RTS low + `ping`
  probe), structured JSON wrappers, and recursive `sync [--prune] [--ingest]`.
- `tools/marauder_ingest.py` — Pure-Python stdlib PCAP (802.11 + Radiotap), BLE
  JSONL, and Recon (`RCN1`/`PRB1`/`REL1`) ingest into SQLite with SHA-256
  idempotency and built-in OUI vendor lookup.
- `tools/marauder_mcp.py` — Zero-dependency MCP stdio server keeping a
  shared serial link to the Cardputer and exposing 18 tools for AI agents.
- `tools/bjorn_neural_bridge.py` — Pure-stdlib Pi Zero W synthesis daemon for
  Bjorn (`http://172.20.2.1:8001`). Auto-selects direct USB-OTG (`/dev/ttyACM0`,
  `termios` raw with `HUPCL` cleared) or reverse-SSH TCP bridge
  (`tcp://127.0.0.1:7777`), drives adaptive UCB1 `probe`/`ble`/`watchdog` epochs
  on the Cardputer, correlates RF/BLE observations with Bjorn's `netkb.csv` /
  `livestatus.csv` in SQLite (`neural_synthesis.db`), writes atomic
  `rf_status.json` for Bjorn's e-ink commentary hook (`comment.py`), and serves
  a live Tactical Amber web dashboard.
- `tools/marauder_tcp_bridge.py` + `tools/start_bjorn_link.ps1` — Zero-reset
  Windows `COM3` ↔ TCP relay and reverse SSH tunnel launcher for desk mode.

## Verified on device (M5Stack Cardputer v1.0 on `COM3`)

- Compiled cleanly (`esp32:esp32:esp32s3:CDCOnBoot=cdc,PartitionScheme=min_spiffs,FlashSize=8M,PSRAM=disabled`,
  `1,793,659` bytes / 91% program storage, `86,804` bytes / 26% dynamic RAM).
- An earlier, smaller build (`1,783,183` bytes) was flashed via
  `tools/flash_cardputer.sh` and verified live:
  - Zero-reset `ping` (`~880 ms` round-trip without rebooting; continuous `uptime_ms`).
  - `status` reporting `NEURAL MARAUDER`, `v1.21.2-NM1`, `battery_pct: 100`,
    `sd_ready: true`, `hud_active: true`.
  - `protocolinfo`, `ls / --json`, `watchlist` CRUD, `audio beep`, `hud on`.
  - `profile run ble` (5 s capture -> 15 live BLE devices + `/ble/ble_0.jsonl`
    written on SD) -> `maractl.py sync --ingest` -> `marauder_ingest.py summary`.
- All 131 Python host tests (`tools/test_*.py`) passing; these run without the device.
