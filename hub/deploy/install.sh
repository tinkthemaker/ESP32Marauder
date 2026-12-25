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
  read -rp "Which AI service is your key from? [claude/openrouter/mistral] " provider
  case "${provider:-claude}" in claude|openrouter|mistral) ;; *) echo "Type claude, openrouter or mistral." >&2; exit 1;; esac
  install -m 600 "$here/deploy/settings.env" "$settings"
  sed -i "s/^NEURAL_HUB_PROVIDER=.*/NEURAL_HUB_PROVIDER=${provider:-claude}/" "$settings"
  read -rp "Is a Waveshare 2.13 inch V2 e-paper screen fitted? [y/N] " screen
  case "$screen" in y|Y|yes) sed -i "s/^NEURAL_HUB_DISPLAY=.*/NEURAL_HUB_DISPLAY=waveshare-2.13-v2/" "$settings";; esac
fi

# Each service has its own key file. The unused ones stay empty.
(umask 077; touch /etc/neural-hub/anthropic_api_key /etc/neural-hub/openrouter_api_key /etc/neural-hub/mistral_api_key)
name=Claude key_file=/etc/neural-hub/anthropic_api_key
if grep -Eq '^NEURAL_HUB_PROVIDER="?openrouter"?[[:space:]]*$' "$settings"; then
  name=OpenRouter key_file=/etc/neural-hub/openrouter_api_key
elif grep -Eq '^NEURAL_HUB_PROVIDER="?mistral"?[[:space:]]*$' "$settings"; then
  name=Mistral key_file=/etc/neural-hub/mistral_api_key
fi
if [ ! -s "$key_file" ]; then
  read -rsp "$name API key for this Pi (it won't be shown): " key; echo
  printf '%s\n' "$key" > "$key_file"
fi

install -m 644 "$here/deploy/neural-hub.service" /etc/systemd/system/neural-hub.service
systemctl daemon-reload
systemctl enable neural-hub
systemctl restart neural-hub

# The screen is a separate service, so nothing here can stop the hub from running
last_picture=/usr/lib/systemd/system-shutdown/neural-hub-display
if grep -Eq '^NEURAL_HUB_DISPLAY="?waveshare-2.13-v2"?[[:space:]]*$' "$settings"; then
  if apt-get install -y --no-install-recommends python3-pil python3-spidev python3-lgpio fonts-dejavu-core; then
    # SPI is the connection to the screen. It may be on already
    if [ ! -e /dev/spidev0.0 ] && command -v raspi-config >/dev/null; then raspi-config nonint do_spi 0 || true; fi
    install -m 644 "$here/deploy/neural-hub-display.service" /etc/systemd/system/
    install -D -m 755 "$here/deploy/display-shutdown.sh" "$last_picture"
    systemctl daemon-reload
    systemctl enable neural-hub-display
    systemctl restart neural-hub-display || true
    if [ -e /dev/spidev0.0 ]; then
      echo "The e-paper screen is on. Its first picture takes about half a minute."
    else
      echo "The e-paper screen starts after a restart: sudo reboot. If it stays blank, turn on SPI in raspi-config."
    fi
  else
    echo "The screen's packages didn't install, so the screen stays off. The hub is running." >&2
  fi
elif [ -e /etc/systemd/system/neural-hub-display.service ]; then
  systemctl disable --now neural-hub-display || true
  (cd /opt/neural-hub && LG_WD=/run timeout 40 /usr/bin/python3 -B -m neural_hub.display --clear) || true
  rm -f /etc/systemd/system/neural-hub-display.service "$last_picture"
  systemctl daemon-reload
fi

systemctl --no-pager status neural-hub
