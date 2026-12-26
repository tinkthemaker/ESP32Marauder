#!/bin/sh
# systemd runs this last of all, after it has unmounted the disks, with "poweroff",
# "halt" or "reboot". A TFT loses its picture when power goes, so --final holds the
# last page for a few seconds first (FINAL_HOLD_S in neural_hub/display.py).
cd /opt/neural-hub || exit 0
LG_WD=/run timeout 40 /usr/bin/python3 -B -m neural_hub.display --final "$1" || true
