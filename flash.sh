#!/bin/bash
# Build and upload QUADRUM with arduino-cli.
#   ./flash.sh               -- autodetect the port
#   ./flash.sh /dev/ttyACM0  -- use this port
set -u
SKETCH="quadrum"
FQBN="Seeeduino:samd:seeed_XIAO_m0"
PORT="${1:-}"
if [ -z "$PORT" ]; then
  for p in /dev/ttyACM0 /dev/ttyACM1 /dev/ttyUSB0 /dev/ttyUSB1; do
    [ -e "$p" ] && PORT="$p" && break
  done
fi
if [ -z "$PORT" ]; then echo "No serial port found. Is the board plugged in?" >&2; exit 1; fi
echo "port: $PORT  fqbn: $FQBN"
arduino-cli compile --upload -p "$PORT" --fqbn "$FQBN" "$SKETCH" 2>&1 | tail -8
