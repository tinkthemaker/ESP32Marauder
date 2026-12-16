# Serial CLI — NEURAL MARAUDER agent interface contract

The `cardputer-usb-cli` firmware build (`NEURAL MARAUDER v1.21.2-NM1`) exposes
Marauder's full command line plus AI-native JSON telemetry and hardware bolt-ons
on the M5Stack Cardputer v1.0 USB-C port (`115200 8N1`).

## Connection & Zero-Reset Behavior

- **No-reset open:** Opening the USB-CDC port with `DTR=False` and `RTS=False`
  keeps the running ESP32-S3 alive without resetting it. `tools/maractl.py`
  probes `ping` immediately (~0.9 s round-trip) and only falls back to waiting
  for boot if the device just powered on or reset.
- Send commands as `\r\n`-terminated lines. The device echoes each command
  back prefixed with `#` before executing it.

## Machine-readable framing

Structured commands emit single-line envelopes prefixed with `@MARAUDER:`:

```
@MARAUDER:{"protocol":1,"command":"<name>","status":"<begin|success|error>",...}
```

When live NDJSON streaming is enabled (`stream on`) or a watchdog/tracker alert
fires, asynchronous event lines are emitted with `"event"` in place of `"command"`:

```
@MARAUDER:{"protocol":1,"event":"ble|probe|deauth|alert",...}
```

## AI-Native & Hardware Bolt-on Commands

| Command | Purpose |
|---|---|
| `ping` | Fast framed liveness check (`uptime_ms`, `scanning`) |
| `status` | Framed telemetry JSON (battery %, temp, heap, SD MB, GPS, counts, mission, HUD) |
| `protocolinfo [--machine <id>]` | Capability JSON (`brand: "NEURAL MARAUDER"`) |
| `ls [path] [--json]` | List SD directory (framed JSON array with `--json`) |
| `list -a\|-c\|-b\|-p\|-t\|-f [--json]` | Return RAM target tables as framed JSON with `--json` |
| `stream <on\|off\|status>` | Toggle live `@MARAUDER:{"event":...}` NDJSON stream |
| `blelog <start\|stop\|status>` | Structured BLE inventory JSONL logger (`/ble/ble_N.jsonl`) |
| `profile <list\|run <name>>` | Run `probe`, `ble`, `watchdog`, `wardrive`, or `stealth` |
| `mission <start <spec> [--loop]\|stop\|status>` | Timed step rotation (e.g. `probe:120,ble:60`) with SD low-space guard |
| `watchlist <list\|add <mac\|ssid> <val>\|rm <idx>\|clear>` | Persisted SPIFFS target alert rules |
| `audio <beep\|alert\|siren\|chime\|mute\|unmute\|status>` | NS4168 I2S speaker control (`StealthAudio`) |
| `ir <nec <addr_hex> <cmd_hex>\|raw <freq_hz> <us,...>>` | GPIO44 IR transmitter |
| `hud <on\|off\|toggle>` | Toggle the 240×135 Tactical Amber Agent HUD |

## Agent HUD Hotkeys (Cardputer Keyboard)

- `1` Probe & Recon Sweep (`profile run probe`)
- `2` BLE Inventory & Tracker Watch (`profile run ble`)
- `3` Deauth Watchdog (`profile run watchdog`)
- `4` Wardrive (`profile run wardrive`)
- `X` or `Enter` Stop active scan / mission
- `M` Mute / unmute speaker (`StealthAudio`)
- `B` Blank / wake TFT backlight
- `H` (or `` ` `` / `Backspace`) Switch between Agent HUD and Marauder menus

## File Transfer & SD Management

- `stat <path>`, `md5 <path>`, `rm <path>`, `mkdir <path>`, `mv <old> <new>`
- `sdstream <path>` / `sdwrite <path>` — symmetric base64 + CRC32 transfer

## Host Tooling, SQLite Ingest & MCP Server

```bash
# CLI control & sync
uv run --with pyserial tools/maractl.py ping
uv run --with pyserial tools/maractl.py status
uv run --with pyserial tools/maractl.py profile run ble
uv run --with pyserial tools/maractl.py sync captures --ingest captures/neural_marauder.db

# Query local SQLite capture database
python tools/marauder_ingest.py --db captures/neural_marauder.db summary
python tools/marauder_ingest.py --db captures/neural_marauder.db search Apple
```

### MCP Server Configuration

Point any MCP-compatible client at `tools/marauder_mcp.py`:

```json
{
  "mcpServers": {
    "neural-marauder": {
      "command": "uv",
      "args": [
        "run", "--with", "pyserial",
        "E:/Projects/ESP32Marauder-Cardputer/tools/marauder_mcp.py",
        "--port", "COM3",
        "--db", "E:/Projects/ESP32Marauder-Cardputer/captures/neural_marauder.db"
      ]
    }
  }
}
```

## Build / Flash

```bash
bash tools/build_cardputer_usb.sh   # arduino-cli -> build/esp32_marauder.ino.merged.bin
bash tools/flash_cardputer.sh       # esptool -> COM3
```
