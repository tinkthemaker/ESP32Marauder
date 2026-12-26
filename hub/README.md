# Pi hub

A service for a Raspberry Pi Zero WH that's cabled to the Cardputer. It answers
questions through Claude, OpenRouter or Mistral, runs network checks you approve, and keeps the history.

**Status:** tested on a PC against a simulated Cardputer, a local stand-in for
the Claude, OpenRouter and Mistral services, and real nmap on a private test network.
On a Pi Zero WH the hub has run as a service and completed a first network check from
an SSH console (real nmap, ranked by the real Mistral service), and the TFT status
screen renders on a Mini PiTFT 1.3. Not yet done: the Cardputer cabled to the Pi (the
Ask firmware is flashed; it needs a micro-USB OTG adapter) and the Claude, OpenRouter
and vulners.com services end-to-end. The Cardputer needs firmware with the Ask screen
(`Space` opens it).

## Try it without a Pi

Needs Linux or WSL, and Python 3.11 or newer.

```bash
cd hub
python3 -m venv .venv && .venv/bin/pip install -r requirements.txt
export ANTHROPIC_API_KEY=...   # optional; without it, questions report a missing key
# or: export NEURAL_HUB_PROVIDER=openrouter OPENROUTER_API_KEY=...
# or: export NEURAL_HUB_PROVIDER=mistral MISTRAL_API_KEY=...
.venv/bin/python -m neural_hub --simulate --console
```

The simulated Cardputer's network and device names are made up. `/check` is real:
it scans the Wi-Fi network the computer is on, once you've recorded it with `/mine`.

## Set up the Pi

1. Write Raspberry Pi OS Lite (32-bit) to an SD card with Raspberry Pi Imager 2 or
   newer. In its settings, add a user and your 2.4 GHz Wi-Fi, and turn on SSH. The
   first boot takes several minutes on a Zero.
2. Make a key for this Pi alone, with a spend limit: a workspace in the Claude
   Console, a key with a **Key limit** on OpenRouter, or a key with a limit under
   **Billing > Limits** in Mistral's Admin Panel. A Mistral key needs a
   [paid plan or credit](#mistral).
3. Copy this repository to the Pi and run `sudo bash hub/deploy/install.sh`. It asks
   which service to use, for its key, and whether the TFT screen is fitted.
4. Connect the Cardputer to the Pi's USB port (the one not marked PWR) with a
   micro-USB OTG adapter.

To use a terminal over SSH as the screen instead of the Cardputer:

```bash
sudo systemctl stop neural-hub
cd /opt/neural-hub
sudo env NEURAL_HUB_DB=/root/hub-test.db NEURAL_HUB_KEY_FILE=/etc/neural-hub/anthropic_api_key \
  venv/bin/python -m neural_hub --console
```

For another service, change the key file to `openrouter_api_key` or `mistral_api_key`
and add `NEURAL_HUB_PROVIDER=openrouter` or `NEURAL_HUB_PROVIDER=mistral`.

## Claude, OpenRouter or Mistral

Set `NEURAL_HUB_PROVIDER` to `claude` (the default), `openrouter` or `mistral` in
`/etc/neural-hub/settings.env`, then run `install.sh` again. Each service keeps its
own key file, so switching back needs no new key.

The permission records, the approval screen and the checks on every tool call are the
hub's own code. They're the same for every service and every model.

### OpenRouter

- The default is `anthropic/claude-opus-5.6`. `NEURAL_HUB_MODEL` picks another. It has
  to support tools, and reports also need structured output. OpenRouter only
  guarantees this message format with Anthropic's own service, and weaker models may
  use the tools badly. The Cardputer then says "The AI" where it would say "Claude".
- Your questions and results pass through OpenRouter as well as the company that runs
  the model. OpenRouter [says](https://openrouter.ai/docs/guides/privacy/data-collection)
  it stores token counts and timing, and stores prompts only if you turn logging on,
  apart from content flagged as child abuse material.
- The hub asks it to skip companies that may keep prompts and train on them. Some
  may still keep them for a while to prevent abuse. For
  [zero retention](https://openrouter.ai/docs/guides/features/zdr), turn it on in your
  OpenRouter settings and choose a model that allows it. Claude Opus 5.6 needs 30 days.
- A question that Claude refuses isn't retried on another model, as it is directly.

### Mistral

- The default is [Mistral Large 4](https://docs.mistral.ai/models/mistral-large-4-0)
  (`mistral-large-4-0`), at $0.70 in and $2.10 out per million tokens in December 2026.
  `NEURAL_HUB_MODEL` picks another that supports function calling and structured output.
- A key from a free account can be created, but its questions fail:
  [free mode has no API use](https://docs.mistral.ai/admin/billing-usage/usage-limits).
  Turn on pay-as-you-go with prepaid credit, or use a Pro, Max or Team plan. The
  Cardputer says when credit is the problem.
- Mistral may train on what you send unless you
  [opt out](https://help.mistral.ai/en/articles/455207-can-i-opt-out-of-my-input-or-output-data-being-used-for-training):
  Admin Panel > Privacy, then turn off **Anonymous improvement data** for the API. The
  switch for Vibe is a separate one. Do this before the first check, because the hub
  can't set it or see it.
- After that, Mistral [keeps requests for 30 days](https://legal.mistral.ai/terms/privacy-policy/)
  to look for abuse, unless it has granted your account zero retention.
- It uses Mistral's own message format, translated in `mistral.py` with nothing extra to
  install.

## TFT status screen (optional)

An Adafruit Mini PiTFT 1.3 inch (ST7789, 240x240) on the GPIO header can show the
network and its permission, a running check, how many findings need fixing, and when
the Cardputer needs your OK. Fit it with the Pi switched off. It uses SPI0 with chip
select on CE0, D/C on GPIO25 and the backlight on GPIO22.

Set `NEURAL_HUB_DISPLAY` to `minipitft-1.3` or `off` in
`/etc/neural-hub/settings.env` **before** running `install.sh` again — the installer
sets the screen up only for that value and removes it for any other. It turns on SPI,
the screen's connection, if it isn't on yet, and says when a restart is needed.

- The screen is a separate service that only reads a status file. If it's missing or
  broken, the hub carries on.
- It redraws as soon as the page changes and keeps its picture in its own memory. An
  unchanged page is redrawn every minute so the corner clock keeps ticking. Pages are
  drawn in the Cardputer's amber on near-black.
- The backlight is the screen's only real power draw; `--clear` switches it off.
- After `sudo poweroff` it says **Safe to unplug** once the disks can't be written any
  more, and holds the page for a few seconds. Unlike an e-paper, a TFT loses its
  picture the moment power goes, so watch it while the Pi powers down.
- Anyone nearby can read it. It shows the network's name and counts, with no addresses,
  device names or details of findings.

If a different panel's picture is shifted or cropped, its geometry lives in
`/etc/neural-hub/tft.env`: `NEURAL_HUB_TFT_CASET_START/END`, `NEURAL_HUB_TFT_RASET_START/END`
and `NEURAL_HUB_TFT_MADCTL` (rotation and mirroring). `NEURAL_HUB_TFT_INVON=0` if the
colours look washed out or negative, `NEURAL_HUB_TFT_BGR=1` if red and blue are swapped.
The defaults fit the 1.3 inch panel: 240x240, window rows 0..239, inversion on.

To see why it's blank: `journalctl -u neural-hub-display`.

## What it will and won't do

- A network is checked only if it has a permission record. Someone else's needs who
  gave permission, how, and an end date.
- The network's name and its router's hardware address must both match, before and
  during a check. This prevents mistakes. It can't tell whether permission was
  really given, and a router's address can be copied.
- nmap runs in three fixed profiles, on private addresses in the joined network. It
  never guesses passwords or runs exploits.
- The model can read freely. Starting, stopping or changing anything waits for your
  approval. It has no tool for attacks, settings, files or permission records.
- The model receives your question, nearby network and device names, local addresses,
  open ports and software versions. Hardware addresses are shortened. vulners.com
  receives software names and versions.
- The hub opens no network port.

A Pi has no clock battery. Without internet its date can be behind, and a visit's
permission would then last longer than intended, so check the date on the visit form.

## Settings

Environment variables, or lines in `settings.env` on the Pi: `NEURAL_HUB_PROVIDER`
(`claude`), `NEURAL_HUB_MODEL` (Claude Opus 5.6, or Mistral Large 4 on Mistral;
Anthropic keeps Opus 5.6 requests for 30 days), `NEURAL_HUB_EFFORT` (`medium` on those two), `NEURAL_HUB_DEVICE`
(`auto`), `NEURAL_HUB_DISPLAY` (`off`, or `minipitft-1.3` when the TFT is fitted), `NEURAL_HUB_DB`, `NEURAL_HUB_KEY_FILE`.
Screen geometry overrides live in `/etc/neural-hub/tft.env` (`NEURAL_HUB_TFT_*`).

## Tests

```bash
cd hub && python -m unittest discover -s tests -t .
```

The real-nmap test builds a private network from Linux namespaces. It needs root and
is skipped without it. The screen's drawing tests need Pillow.
