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
# A part built for a newer chip installs fine on a Pi Zero, then crashes when it's used
/opt/neural-hub/venv/bin/python -c 'import anthropic' || {
  echo "The Claude library doesn't run on this Pi. Nothing was started." >&2; exit 1; }

install -d -m 700 /etc/neural-hub
settings=/etc/neural-hub/settings.env
if [ ! -f "$settings" ]; then
  read -rp "Use Claude directly, or through OpenRouter? [claude/openrouter] " provider
  case "${provider:-claude}" in claude|openrouter) ;; *) echo "Type claude or openrouter." >&2; exit 1;; esac
  install -m 600 "$here/deploy/settings.env" "$settings"
  sed -i "s/^NEURAL_HUB_PROVIDER=.*/NEURAL_HUB_PROVIDER=${provider:-claude}/" "$settings"
fi

# Each service has its own key file. The unused one stays empty.
(umask 077; touch /etc/neural-hub/anthropic_api_key /etc/neural-hub/openrouter_api_key)
name=Claude key_file=/etc/neural-hub/anthropic_api_key
if grep -Eq '^NEURAL_HUB_PROVIDER="?openrouter"?[[:space:]]*$' "$settings"; then
  name=OpenRouter key_file=/etc/neural-hub/openrouter_api_key
fi
if [ ! -s "$key_file" ]; then
  read -rsp "$name API key for this Pi (it won't be shown): " key; echo
  printf '%s\n' "$key" > "$key_file"
fi

install -m 644 "$here/deploy/neural-hub.service" /etc/systemd/system/neural-hub.service
systemctl daemon-reload
systemctl enable neural-hub
systemctl restart neural-hub
systemctl --no-pager status neural-hub
