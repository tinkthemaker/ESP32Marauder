#!/usr/bin/env bash
# Installs or updates the hub on a Raspberry Pi. Run from a copy of this repository:
#   sudo bash hub/deploy/install.sh
set -euo pipefail

[ "$(id -u)" = 0 ] || { echo "Run this with sudo." >&2; exit 1; }
here=$(cd "$(dirname "$0")/.." && pwd)

apt-get update
apt-get install -y python3-venv nmap iw iproute2 iputils-ping

id neuralhub >/dev/null 2>&1 || useradd --system --home-dir /var/lib/neural-hub --shell /usr/sbin/nologin neuralhub

install -d -m 755 /opt/neural-hub
rm -rf /opt/neural-hub/neural_hub
cp -r "$here/neural_hub" /opt/neural-hub/
[ -d /opt/neural-hub/venv ] || python3 -m venv /opt/neural-hub/venv
/opt/neural-hub/venv/bin/pip install -r "$here/requirements.txt"

install -d -m 700 /etc/neural-hub
if [ ! -s /etc/neural-hub/anthropic_api_key ]; then
  read -rsp "Claude API key for this Pi (it won't be shown): " key; echo
  (umask 077; printf '%s\n' "$key" > /etc/neural-hub/anthropic_api_key)
fi

install -m 644 "$here/deploy/neural-hub.service" /etc/systemd/system/neural-hub.service
systemctl daemon-reload
systemctl enable neural-hub
systemctl restart neural-hub
systemctl --no-pager status neural-hub
