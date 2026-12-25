#!/bin/sh
# systemd runs this last of all, after it has unmounted the disks, with "poweroff",
# "halt" or "reboot". The e-paper keeps the picture once the power is gone.
cd /opt/neural-hub || exit 0
LG_WD=/run timeout 40 /usr/bin/python3 -B -m neural_hub.display --final "$1" || true
