#!/bin/sh
# Flash the screen over Wi-Fi, from a machine on the screen's own network (default: the Mac Mini,
# over ssh), so it works when this laptop is somewhere else. The password comes from a private
# file and travels on ssh's stdin, not on a command line here; it must match OTA_PASSWORD in
# include/config.h.
# usage: tools/ota-upload.sh [screen-address] [ssh-host]   (defaults: 10.0.0.110, mini)
set -eu
cd "$(dirname "$0")/.."
HOST="${1:-${SDM_OTA_HOST:-10.0.0.110}}"
VIA="${2:-${SDM_OTA_VIA:-mini}}"
PASS_FILE="${SDM_OTA_PASSWORD_FILE:-$HOME/.config/agent-grid/ota-password}"
ESPOTA="$HOME/.platformio/packages/framework-arduinoespressif32/tools/espota.py"
# Refuse to flash a build that has no Wi-Fi/OTA settings: it would cut off every later OTA update.
CFG=include/config.h
if [ ! -f "$CFG" ]; then
  echo "error: $CFG is missing; copy include/config.example.h to $CFG and set WIFI_SSID and OTA_PASSWORD." >&2
  exit 1
fi
for K in WIFI_SSID OTA_PASSWORD; do
  if ! grep -Eq "^[[:space:]]*#[[:space:]]*define[[:space:]]+$K[[:space:]]+\"[^\"]+\"" "$CFG"; then
    echo "error: $K is missing or empty in $CFG; OTA needs it." >&2
    exit 1
  fi
done
SDM_OTA_HOST=unused SDM_OTA_PASSWORD=unused pio run -e ota >/dev/null
echo "uploading build $(git rev-parse --short=7 HEAD)$(git status --porcelain --untracked-files=no | grep -q . && echo +) (Settings shows it beside the version)"
scp -q .pio/build/ota/firmware.bin "$VIA:/tmp/sdm-ota.bin"
scp -q "$ESPOTA" "$VIA:/tmp/sdm-espota.py"
ssh "$VIA" "IFS= read -r P; python3 /tmp/sdm-espota.py -i '$HOST' -p 3232 -a \"\$P\" -f /tmp/sdm-ota.bin; rc=\$?; rm -f /tmp/sdm-ota.bin /tmp/sdm-espota.py; exit \$rc" < "$PASS_FILE"
