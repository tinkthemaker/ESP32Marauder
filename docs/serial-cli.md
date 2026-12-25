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
| `alerts` | Alert history since power-on, one entry per device with counts and times |
| `clock [<unix-seconds>]` | Get or set the wall clock used in captures |
| `say <text>` | Show a message on the HUD for a minute |
| `blelog <start\|stop\|status>` | Structured BLE inventory JSONL logger (`/ble/ble_N.jsonl`) |
| `profile <list\|run <name>>` | Run `probe`, `ble`, `watchdog`, `wardrive`, `stealth`, or `patrol` (loops probe, BLE and watchdog) |
| `mission <start <spec> [--loop]\|stop\|status>` | Timed step rotation (e.g. `probe:120,ble:60`) with SD low-space guard |
| `watchlist <list\|add <mac\|ssid> <val>\|rm <idx>\|clear>` | Persisted SPIFFS target alert rules |
| `audio <beep\|alert\|siren\|chime\|mute\|unmute\|status>` | NS4168 I2S speaker control (`StealthAudio`) |
| `ir <nec <addr_hex> <cmd_hex>\|raw <freq_hz> <us,...>>` | GPIO44 IR transmitter |
| `hud <on\|off\|toggle>` | Show or hide the running screen (240×135 Agent HUD) |

## Cardputer screens and keys

The Cardputer starts on **Home**: six numbered sections (Monitor, Wi-Fi,
Bluetooth, GPS, Attacks, Device). The bottom line of each menu shows its keys.

| Key | What it does |
|---|---|
| Arrows (`;` `.` `,` `/`) | Move. Hold up or down to keep moving |
| `1`-`9` | Jump straight to an item |
| `Enter` | Open or start |
| `Del` or `` ` `` | Back one step |
| `H` | Home. On Home, the running screen |
| `X` | Stop what is running |
| `M` | Mute or unmute (`StealthAudio`) |
| `B` | Screen off or on |
| `Space` | Ask: type a question, or find a tool by name |
| `?` | Show the keys |
| `A` (in Monitor) | Start Patrol at power-on, on or off (sets `autorun`) |

Monitor holds the field profiles, so Patrol is `1` then `5`:

1. Wi-Fi devices (`profile run probe`)
2. Bluetooth devices (`profile run ble`)
3. Deauth alarm (`profile run watchdog`)
4. Wardrive (`profile run wardrive`), needs a GPS module
5. Patrol (`profile run patrol`): 60 s, 45 s and 30 s of the first three, looped
6. Stealth (`profile run stealth`)

A profile or mission opens the running screen when it starts (over USB too, unless
the `AgentHud` setting is off) and returns to Home when it stops. `H` leaves it
running and goes to the menus. Tools that draw their own screen, such as Packet
Monitor, stop when you press `X` or `H`.

### Ask

`Space` opens a page to type on. `Enter` sends the question to Claude, or the model
you chose on OpenRouter or Mistral, through the Pi hub, and `Tab` moves to the tools that fit the words you typed. Attacks, erasing and
updates are never in that list. Without the Pi the list still works, and `Enter`
saves the question for later.

The model can't start, stop or check anything by itself. Each request opens **Allow
this?** with what would happen, and only `Enter` on the last page allows it. `Del`
says no. `X` cancels the whole question. If you leave the page, Home says when
it needs you.

**Wi-Fi > My network > Check for weak spots** checks the network the Pi is joined
to. The first time, it asks whose network it is. For someone else's it wants to know
who gave permission, how, and for how long. On a result, `S` adds it to
`/neural_report.txt` on the SD card.

The `hub` command carries these messages. It's written for the Pi, and
[`hub/PROTOCOL.md`](../hub/PROTOCOL.md) describes it.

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

### AI agents (MCP server)

`.mcp.json` registers `tools/marauder_mcp.py` for any MCP client opened in this
folder, such as Claude Code. The Cardputer's port is found automatically, opened
on first use, and released after 20 idle seconds so other tools can use it.

For another client, use an absolute path:

```json
{
  "mcpServers": {
    "neural-marauder": {
      "command": "uv",
      "args": ["run", "--with", "pyserial", "/path/to/ESP32Marauder/tools/marauder_mcp.py"]
    }
  }
}
```

| To | Use |
|---|---|
| Look around now | `marauder_scan` (`wifi`, `ble`, `deauth`, `airtag`, `flipper`): results in one call |
| Watch unattended | `marauder_run_profile` with `patrol`, then `marauder_alerts` |
| Search past captures | `marauder_stop`, `marauder_sync` until `remaining` is 0, `marauder_query_db` |
| Tell the person something | `marauder_say` |

- **Attacks are off by default.** Network and device names are chosen by strangers,
  so they can carry text aimed at an agent. `marauder_raw_cmd` and
  `marauder_autorun` accept only passive commands unless the server is started
  with `--allow-attacks`.
- **Times are real only once the clock is set.** The MCP server and `maractl.py`
  set it when they connect; the Cardputer loses it at power-off. Captures made
  before then show no time.
- `--port` (or `MARACTL_PORT`) picks a port if several boards are connected.

## Build / Flash

```bash
bash tools/build_cardputer_usb.sh   # arduino-cli -> build/esp32_marauder.ino.merged.bin
bash tools/flash_cardputer.sh       # app only -> COM3, keeps saved settings
bash tools/flash_cardputer.sh --full  # whole image: new boards; ERASES settings
```

## Bjorn (Pi Zero W) × Cardputer Synthesis Bridge

Bjorn runs `tools/bjorn_neural_bridge.py` as `neural-bridge.service` (pure
Python 3.11 stdlib, no extra packages). It automatically detects direct USB-OTG
(`/dev/ttyACM0`) for portable rigs or connects over `tcp://127.0.0.1:7777` for
desk mode via a reverse SSH tunnel:

```powershell
# Reconnect desk link (COM3 -> reverse SSH tunnel to Bjorn)
pwsh tools/start_bjorn_link.ps1
```

- **Synthesis Dashboard:** `http://172.20.2.1:8001` (live KPIs, controls, correlations, APs, BLE, Bjorn LAN hosts)
- **API:** `GET /api/synthesis`, `POST /api/command` (`profile`, `stop`, `audio`, `brain_pause`, `brain_resume`, `cycle_now`, `raw`)
- **Bjorn E-Ink Hook:** `comment.py` reads `/home/bjorn/Bjorn/data/rf_status.json` (with `comment.py.bak` preserved)
