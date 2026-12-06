#!/bin/sh
# Installs the ESP32 screen's agent (tft-esp) as a systemd user service, with tft-notify if there is none yet.
#
#   curl -fsSL https://raw.githubusercontent.com/cristiansteib/tft-smarter/main/install.sh | sh
#   curl -fsSL https://raw.githubusercontent.com/cristiansteib/tft-smarter/main/install.sh | sh -s -- --flash
#
# or, from a clone of the repository (builds from source; such a build never updates itself):
#
#   ./install.sh --local [--flash]
#
# Options:
#   --flash         also write the firmware to an ESP32 plugged into USB (a new board needs it once; after that the
#                   agent keeps the firmware on the agent's release by itself)
#   --monitor       also install tft-monitor, the agent of the Arduino Mega version (needs --port for the board)
#   --port DEV      the Mega's serial port, for --monitor
#   --version X.Y.Z a release other than the latest
#   --no-service    only put the programs in place
#   --local         build from this clone instead of downloading a release
#   --uninstall     stop and remove the services (the programs stay)
#
# A released agent updates itself (and its board's firmware) every 6 h: TFT_NO_UPDATE_CHECK=1 turns that off.
# Everything lives in $HOME: no root needed. Downloads are checked against the release's checksums.txt (and its
# cosign signature, when cosign is installed).
set -eu

REPO=cristiansteib/tft-smarter
BIN=${TFT_BIN:-$HOME/.local/bin}
flash=0 monitor=0 service=1 local=0 uninstall=0 version= port=

say() { printf '\033[1m==>\033[0m %s\n' "$*"; }
die() { printf '\033[31merror:\033[0m %s\n' "$*" >&2; exit 1; }

while [ $# -gt 0 ]; do
  case $1 in
    --flash) flash=1 ;;
    --monitor) monitor=1 ;;
    --port) shift; port=${1:-} ;;
    --version) shift; version=${1:-} ;;
    --no-service) service=0 ;;
    --local) local=1 ;;
    --uninstall) uninstall=1 ;;
    -h|--help) sed -n '2,/^set -eu/p' "$0" | sed '$d;s/^# \{0,1\}//'; exit 0 ;;
    *) die "unknown option $1 (--help lists them)" ;;
  esac
  shift
done

[ "$(uname -s)" = Linux ] || die "the agents read /proc and /sys: Linux only (tft-notify alone runs elsewhere: see the README)"
command -v systemctl >/dev/null || die "systemd is needed for the service (use --no-service to only install the programs)"

if [ $uninstall = 1 ]; then
  for p in tft-esp tft-monitor; do [ -x "$BIN/$p" ] && "$BIN/$p" uninstall || true; done
  "$BIN/tft-esp" feed uninstall 2>/dev/null || true
  say "services removed; the programs are still in $BIN"
  exit 0
fi

mkdir -p "$BIN"
programs="tft-esp"
# tft-notify is the CLI every machine has; one that mise (or anything else) already provides is left alone
if [ ! -x "$BIN/tft-notify" ] && command -v tft-notify >/dev/null 2>&1; then
  say "tft-notify is already installed ($(command -v tft-notify)): leaving it"
else
  programs="$programs tft-notify"
fi
[ $monitor = 1 ] && programs="$programs tft-monitor"

if [ $local = 1 ]; then
  here=$(cd "$(dirname "$0")" && pwd)
  [ -f "$here/go.mod" ] && [ -d "$here/cmd/tft-esp" ] || die "--local runs from a clone of $REPO"
  command -v go >/dev/null || die "--local needs Go (mise install go)"
  for p in $programs; do
    say "building $p"
    (cd "$here" && go build -trimpath -ldflags='-s -w' -o "$BIN/$p.new" "./cmd/$p") && mv -f "$BIN/$p.new" "$BIN/$p"
  done
else
  command -v curl >/dev/null || die "curl is needed"
  command -v sha256sum >/dev/null || die "sha256sum is needed"
  case $(uname -m) in
    x86_64|amd64) arch=amd64 ;;
    aarch64|arm64) arch=arm64 ;;
    *) die "no release for $(uname -m)" ;;
  esac
  if [ -n "$version" ]; then base=https://github.com/$REPO/releases/download/v${version#v}
  else base=https://github.com/$REPO/releases/latest/download; fi
  tmp=$(mktemp -d)
  trap 'rm -rf "$tmp"' EXIT
  say "downloading ${version:-the latest release}"
  curl -fsSL "$base/checksums.txt" -o "$tmp/checksums.txt" || die "no release found at $base"
  if command -v cosign >/dev/null; then
    curl -fsSL "$base/checksums.txt.sig" -o "$tmp/checksums.txt.sig" && curl -fsSL "$base/checksums.txt.pem" -o "$tmp/checksums.txt.pem" &&
      cosign verify-blob "$tmp/checksums.txt" --signature "$tmp/checksums.txt.sig" --certificate "$tmp/checksums.txt.pem" \
        --certificate-identity-regexp "^https://github.com/$REPO/" \
        --certificate-oidc-issuer https://token.actions.githubusercontent.com >/dev/null 2>&1 || die "checksums.txt is not signed by this repository's release workflow"
    say "checksums.txt: signature ok"
  fi
  for p in $programs; do
    asset=${p}_linux_$arch
    curl -fsSL "$base/$asset" -o "$tmp/$asset" || die "could not download $asset"
    want=$(awk -v a="$asset" '$2==a || $2=="*"a {print $1}' "$tmp/checksums.txt")
    [ -n "$want" ] || die "$asset is not in checksums.txt"
    [ "$(sha256sum "$tmp/$asset" | cut -d' ' -f1)" = "$want" ] || die "$asset does not match its checksum: nothing installed"
    chmod 755 "$tmp/$asset"
    mv -f "$tmp/$asset" "$BIN/$p.new" && mv -f "$BIN/$p.new" "$BIN/$p" # a rename: works while it runs
    say "installed $BIN/$p"
  done
fi

case ":$PATH:" in *":$BIN:"*) ;; *) say "note: $BIN is not in your PATH" ;; esac

tft-notify agents-install >/dev/null 2>&1 && say "skill for coding agents installed (tft-notify agents-install)" || true

if [ $service = 1 ]; then
  say "starting the services"
  "$BIN/tft-esp" install
  systemctl --user restart tft-esp.service # install only starts it: a running old one has to move to the new binary
  if [ $monitor = 1 ]; then
    [ -n "$port" ] || die "--monitor needs --port /dev/serial/by-id/... (the Mega's)"
    "$BIN/tft-monitor" install -port "$port"
    systemctl --user restart tft-monitor.service
  fi
fi

if ! id -nG | tr ' ' '\n' | grep -qx dialout; then
  say "note: you are not in the dialout group, so USB is closed to you: sudo usermod -aG dialout $USER (then log in again)"
fi
if command -v systemctl >/dev/null && systemctl is-active --quiet ModemManager 2>/dev/null; then
  say "note: ModemManager probes USB serial ports and can reset the board. To stop that (once, as root):"
  printf '      echo '"'"'ATTRS{idVendor}=="10c4", ATTRS{idProduct}=="ea60", ENV{ID_MM_DEVICE_IGNORE}="1"'"'"' | sudo tee /etc/udev/rules.d/99-esp32.rules && sudo udevadm control --reload && sudo udevadm trigger\n'
fi

if [ $flash = 1 ]; then
  say "flashing the ESP32 firmware (about 40 s)"
  sleep 2 # the restarted agent opens its control socket
  if [ $local = 1 ]; then
    command -v pio >/dev/null || die "--local --flash builds the firmware with PlatformIO (pip install platformio)"
    (cd "$here" && pio run -d firmware/esp32 -s && python3 tools/esp32-image.py firmware/esp32/.pio/build/esp32dev/esp32.bin)
    "$BIN/tft-esp" flash -full -bin "$here/firmware/esp32/.pio/build/esp32dev/esp32.bin"
  else
    "$BIN/tft-esp" flash -full
  fi
fi

say "done. Next:"
echo "  tft-esp status                  the board and the agent"
echo "  tft-notify -l success 'hello'   a notice on the screen"
[ $flash = 1 ] || echo "  $BIN/tft-esp flash -full        write the firmware to a new board (USB cable)"
