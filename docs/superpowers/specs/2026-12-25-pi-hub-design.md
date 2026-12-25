# Pi hub: design

**Intent.** Make the Cardputer AI-native. A Raspberry Pi Zero WH, cabled to the
Cardputer over USB and small enough to carry, talks to Claude and runs light
network checks. The Cardputer stays the keyboard, the screen and the place where
anything active is approved.

**This step** builds the hub software and the Cardputer's Ask screen, and tests them
against each other in a simulator. Nothing is flashed.

## Rules

- A network is checked only if it has a permission record: the owner's own
  network, or someone else's with their permission. Someone else's needs who gave
  permission, how, and an end date (one day by default).
- The record holds the network name, the router's hardware address and an address
  range. Name and router must both match before a scan, between stages, and while
  a stage runs. If they stop matching, or permission ends, the scan stops.
- Targets come from code, never from Claude: private IPv4 addresses, inside both
  the record and the directly joined subnet, minus excluded devices.
- nmap runs only in fixed profiles: `devices`, `ports`, `services`. No password
  guessing, exploits, denial-of-service tests or scripts chosen by the caller.
- Claude picks from a fixed tool list. Reading is free. Anything that starts,
  stops or changes something waits for Enter on the Cardputer. Attacks, deleting,
  settings, flashing and permission records are not tools at all.
- Approval text is written by the hub. Only the "Why" line is Claude's.
- Device names, banners and nearby network names are hostile input: control
  characters removed, cut short, and labelled as data.
- Hardware addresses are shortened before they go to Claude.
- Known vulnerabilities come from a version lookup. IDs Claude adds itself are
  removed.
- A scan works without internet. Its report waits, and is finished later.
- The model comes from Claude directly, through OpenRouter or from Mistral, set on the
  Pi. Mistral's format is translated at the edge. All use the same code after the reply, so these rules don't
  depend on the service or the model.
- The optional e-paper screen is a separate service that reads a status file. It can't
  ask the hub for anything, and the hub doesn't depend on it.
- The hub opens no network port. The API key is a file only the service can read.

## Approaches considered

| Approach | Trade-off |
|---|---|
| Cardputer calls Claude itself | Nothing else to carry, but the key and a TLS connection live on a device with 512 KB of memory |
| **Pi as hub (chosen)** | Needs the Pi nearby; gains nmap, history and an easy place to update |
| PC over USB | Exists today through the MCP server; not portable |

The hub is new code in `hub/` instead of an extension of
`tools/bjorn_neural_bridge.py`. The bridge waits for replies and drops requests
that start on the Cardputer, and its web API accepts commands without a password.

## Later steps

Joining Wi-Fi from the Cardputer, safe shutdown, nightly checks, a phone page.
