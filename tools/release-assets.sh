#!/bin/sh
# Release assets beside the binaries, run by GoReleaser with the tag being released:
#   build/firmware.hex  the firmware, built for the Mega 2560 (tft-monitor flashes it)
#   build/esp32.bin     the ESP32's firmware, the whole flash as one file (tft-esp flashes it; tools/esp32-image.py)
#   build/compat.json   which firmware protocols this release's tft-monitor drives, and firmwareSince: the oldest
#                       release whose firmware comes from the same source, so a board on it is not flashed again
set -eu
tag="$1"
mkdir -p build
${PIO:-pio} run -s -d firmware/mega
cp firmware/mega/.pio/build/megaatmega2560/firmware.hex build/firmware.hex
${PIO:-pio} run -s -d firmware/esp32
python3 tools/esp32-image.py build/esp32.bin
# same source: the Mega's firmware file is the same blob (it was src/main.cpp before firmware/ existed; the
# platformio.ini of that time only differs in paths, which does not change the firmware)
fw() { git rev-parse -q --verify "$1:firmware/mega/src/main.cpp" || git rev-parse -q --verify "$1:src/main.cpp"; }
head=$(fw HEAD)
since="$tag"
for t in $(git tag --merged HEAD --sort=-v:refname -l 'v*'); do
  [ "$t" = "$tag" ] && continue
  [ "$(fw "$t")" = "$head" ] || break
  since="$t"
done
# the same for the ESP32: its firmware is firmware/esp32/src (a directory: its tree hash)
espfw() { git rev-parse -q --verify "$1:firmware/esp32/src"; }
esphead=$(espfw HEAD)
espsince="$tag"
for t in $(git tag --merged HEAD --sort=-v:refname -l 'v*'); do
  [ "$t" = "$tag" ] && continue
  [ "$(espfw "$t" || true)" = "$esphead" ] || break
  espsince="$t"
done
go run ./cmd/tft-monitor -firmware-since "$since" -esp-since "$espsince" compat > build/compat.json
cat build/compat.json
