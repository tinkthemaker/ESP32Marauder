# Serial CLI — agent interface contract

The `cardputer-usb-cli` firmware build exposes Marauder's full command line
on the Cardputer's USB-C port. Everything in this document was verified on
real hardware (ESP32-S3, `USB Serial Device`, 115200 8N1).

## Connection

- **Opening the port resets the device.** Wait for the `> ` prompt in the
  boot output (~3–5 s) before sending anything, or it will be eaten mid-boot.
- Send commands as `\r\n`-terminated lines. The device echoes each command
  back prefixed with `#` before executing it.
- One command at a time. Reads from a host script block with a write timeout
  are safe; the device never initiates.

## Machine-readable framing

Structured commands emit single-line envelopes prefixed with `@MARAUDER:`:

```
@MARAUDER:{"protocol":1,"command":"<name>","status":"<begin|success|error>",...}
```

Error frames always carry `"code":"<REASON>"`. Unstructured human-readable
output (e.g. `help`, `ls`, live sniffer lines) is plain text on the same port.

## File transfer protocol (`sdstream` / `sdwrite`)

Symmetric base64 framing with a CRC32 trailer (standard zlib CRC32 of the
raw payload, hex, lowercase, zero-padded to 8 chars).

**Download** — host sends `sdstream <path>`:

```
<- @MARAUDER:{"command":"sdstream","status":"begin","encoding":"base64","bytes":N}
<- @MARAUDER:DATA:<base64>            (repeated, one line per chunk)
<- @MARAUDER:{"command":"sdstream","status":"success","bytes":N,"crc32":"xxxxxxxx"}
```

**Upload** — host sends `sdwrite <path>`:

```
<- @MARAUDER:{"command":"sdwrite","status":"begin","path":"/x"}
-> @MARAUDER:DATA:<base64>            (<=192 decoded bytes per line)
-> @MARAUDER:END:xxxxxxxx             (crc32 of entire payload)
<- @MARAUDER:{"command":"sdwrite","status":"success","bytes":N,"crc32":"xxxxxxxx"}
```

On `error`, `CRC_MISMATCH`, `TIMEOUT` or abort, the device deletes the
partial file. Idle timeout between DATA lines is 15 s. Both commands return
`BUSY` while a scan is running — `stopscan` first.

## Commands an agent will actually use

| Command | Purpose |
|---|---|
| `protocolinfo [--machine <id>]` | capability JSON (`--machine` adds a `tx` echo field) |
| `ls <dir>` | list SD directory |
| `stat <path>` | `size`, `dir`, `mtime` as framed JSON |
| `md5 <path>` | md5 hex as framed JSON |
| `rm` / `mkdir` / `mv` | SD file management, framed JSON |
| `sdstream <path>` | download (protocol above) |
| `sdwrite <path>` | upload (protocol above) |
| `sniffprobe` | probe-request capture → `/probe_N.pcap` |
| `sniffraw` / `sniffbeacon` / `sniffpwn` / `sniffpmkid` | other pcap captures |
| `recon wifi` / `recon ble` / `recon status` | AP/client/BLE survey |
| `wardrive` | WiGLE-format capture (needs GPS) |
| `stopscan` | stop any running scan |
| `autorun [-s <cmd>] [-c]` | persist a boot-time command |
| `reboot` | restart |

Sniffers stream live results to the console until `stopscan`, and log to
`.pcap` on SD when `SavePCAP` is enabled (default).

## autorun — headless deployment

`autorun -s sniffprobe` stores the command in `/settings.json` (SPIFFS).
On every subsequent boot — USB host attached or not — the device prints
`[Autorun] <cmd>` and runs it. `autorun` alone reports the current value;
`autorun -c` clears it. Field workflow: set autorun once, power the unit
from a battery bank, it captures continuously.

Safety: `-s` consumes the rest of the line (a stored command may itself
take a `-c` flag). Commands that restart the chip or block the boot path
are rejected with `UNSAFE_CMD`: `reboot`, `update`, `sdwrite`, `settings`.

## Host tooling

`tools/maractl.py` wraps all of the above:

```
uv run --with pyserial tools/maractl.py sniff -t 60        # 60 s capture
uv run --with pyserial tools/maractl.py ls /
uv run --with pyserial tools/maractl.py download /probe_0.pcap capture.pcap
uv run --with pyserial tools/maractl.py upload wordlist.txt /lists/wl.txt
uv run --with pyserial tools/maractl.py autorun set sniffprobe
uv run --with pyserial tools/maractl.py cmd "recon wifi"
```

`tools/serial_cmd.py <cmd>` is the minimal one-shot version (no framing
logic). `MARACTL_PORT` env var or `--port` selects the serial port.

## Build / flash

```
bash tools/build_cardputer_usb.sh   # arduino-cli, mirrors upstream CI + CDCOnBoot
bash tools/flash_cardputer.sh       # esptool -> COM3
```
