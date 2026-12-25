# Pi hub

A service for a Raspberry Pi Zero WH that's cabled to the Cardputer. It answers
questions through Claude, runs network checks you approve, and keeps the history.

**Status:** tested on a PC against a simulated Cardputer, a local stand-in for
Claude, and real nmap on a private test network. It hasn't run on a Pi, with a
real Cardputer or against the real Claude and vulners.com services yet. The
Cardputer's Ask screen doesn't exist yet: see [PROTOCOL.md](PROTOCOL.md).

## Try it without a Pi

Needs Linux or WSL, and Python 3.11 or newer.

```bash
cd hub
python3 -m venv .venv && .venv/bin/pip install -r requirements.txt
export ANTHROPIC_API_KEY=...   # optional; without it, questions report a missing key
.venv/bin/python -m neural_hub --simulate --console
```

The simulated Cardputer's network and device names are made up. `/check` is real:
it scans the Wi-Fi network the computer is on, once you've recorded it with `/mine`.

## Set up the Pi

1. Write Raspberry Pi OS Lite (32-bit) to an SD card. In the Imager's settings, add
   your Wi-Fi and turn on SSH.
2. In the Claude Console, create a workspace with a spend limit and a key for this
   Pi alone.
3. Copy this repository to the Pi and run `sudo bash hub/deploy/install.sh`. It asks
   for the key.
4. Connect the Cardputer to the Pi's USB port (the one not marked PWR) with a
   micro-USB OTG adapter.

Until the Cardputer has its Ask screen, use a terminal over SSH as the screen:

```bash
sudo systemctl stop neural-hub
cd /opt/neural-hub
sudo env NEURAL_HUB_DB=/root/hub-test.db NEURAL_HUB_KEY_FILE=/etc/neural-hub/anthropic_api_key \
  venv/bin/python -m neural_hub --console
```

## What it will and won't do

- A network is checked only if it has a permission record. Someone else's needs who
  gave permission, how, and an end date.
- The network's name and its router's hardware address must both match, before and
  during a check. This prevents mistakes. It can't tell whether permission was
  really given, and a router's address can be copied.
- nmap runs in three fixed profiles, on private addresses in the joined network. It
  never guesses passwords or runs exploits.
- Claude can read freely. Starting, stopping or changing anything waits for your
  approval. It has no tool for attacks, settings, files or permission records.
- Claude receives your question, nearby network and device names, local addresses,
  open ports and software versions. Hardware addresses are shortened. vulners.com
  receives software names and versions.
- The hub opens no network port.

A Pi has no clock battery. Without internet its date can be behind, and a visit's
permission would then last longer than intended, so check the date on the visit form.

## Settings

Environment variables: `NEURAL_HUB_MODEL` (default `claude-opus-5-6`; Anthropic keeps
its requests for 30 days), `NEURAL_HUB_EFFORT` (`medium`), `NEURAL_HUB_DEVICE`
(`auto`), `NEURAL_HUB_DB`, `NEURAL_HUB_KEY_FILE`.

## Tests

```bash
cd hub && python -m unittest discover -s tests -t .
```

The real-nmap test builds a private network from Linux namespaces. It needs root and
is skipped without it.
