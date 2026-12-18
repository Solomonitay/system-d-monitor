#!/bin/sh
# Print the build the screen is running (Settings shows the same string), read from the "build" TXT
# record it advertises on _arduino._tcp, via the Mac Mini's dns-sd; confirms a flash without looking.
# usage: tools/ota-build.sh [mdns-name] [ssh-host]   (defaults: sdm-screen, mini)
set -eu
NAME="${1:-${SDM_OTA_NAME:-sdm-screen}}"
VIA="${2:-${SDM_OTA_VIA:-mini}}"
# dns-sd -L never exits, so it gets a 5 s alarm; the value holds a space ("v0.1.8 abc1234"), so it is
# cut at the next " key=" item or the end of the line.
OUT=$(ssh "$VIA" "perl -e 'alarm 5; exec @ARGV' dns-sd -L '$NAME' _arduino._tcp local 2>/dev/null" || true)
B=$(printf '%s\n' "$OUT" | sed -n 's/.*[[:space:]]build=\(.*\)$/\1/p' | sed 's/ [A-Za-z_]*=.*$//' | head -n 1)
if [ -z "$B" ]; then
  echo "error: no build record from $NAME (screen off the network, or firmware without the record)" >&2
  exit 1
fi
echo "$B"
