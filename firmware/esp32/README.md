# ESP32 screen

The 3.5" ILI9486 shield on an ESP32 (tested on the AZ-Delivery ESP32 DevKitC, 38 pins, WROOM-32), with its own
firmware and its own PC daemon, `tft-esp`. The Mega keeps `firmware/mega` and `tft-monitor`; the two run side by side.

- **Firmware** (`src/`): draws everything on the board at up to 60 frames a second from data the PC sends as JSON lines
  ([PROTOCOL.md](PROTOCOL.md)). Core 1 only draws; core 0 runs WiFi, the TCP server, USB and the parsing.
- **Daemon** (`cmd/tft-esp`): reads the PC's metrics (`internal/sysstat`, shared with tft-monitor) ten times a second
  and serves the same control socket contract as tft-monitor, so `tft-notify` reaches both screens.

## Screens

Swipe left / right between them, tap the house in the top bar to come back to the Overview, and tap a card to open
the screen with more about it (CPU gauge → cores, RAM → memory, GPU → GPU → its VRAM card → Local AI, traffic → network, load → disks,
Docker → Docker, Claude → Claude, a process list → processes...). Screens taller than the display scroll up / down.

- **Overview**: CPU, RAM and GPU rings with temperature rings (and, innermost in the GPU's, a violet one for its
  memory, VRAM), the network chart, load / Docker / Claude.
- **CPU cores**: a bar per core and the busiest processes. **Processes**: the ten busiest by CPU and by memory.
- **Memory**, **GPU** (load, VRAM in GB, power, heat, last minute), **Local AI** (every Ollama server on the
  machine, on the host and in Docker: what runs now (loading a model, reading a prompt and how far, writing and how
  many tokens a second), the last answer's speed, requests in the last ten minutes, each loaded model with its size,
  quantization and how much of it fits in VRAM (amber when part spills to the CPU), when it unloads, two minutes of
  speed, the GPU's memory, and each server's version and installed models), **Network** (rates, traffic, ping), **Disks** (every
  filesystem, load averages, uptime), **Docker** (running, unhealthy by name, the biggest containers).
- **Claude**: context, 5-hour and weekly usage in Claude's colours (the rings sweep in), when the window resets, and a
  stage with the Claude Code mascot in a mood from the sessions and the usage: a hand up when a session waits for you
  (a permission prompt or a question: amber, coral after a minute), awake between turns ("your turn") and asleep after
  3 minutes with nothing running, angry when it burns the 5-hour budget faster than the window passes (the pace, shown
  under it) or juggles three sessions or more, worried near a limit, happy with room to spare, focused otherwise. It
  breathes, blinks, glances around, hops, sweats or steams; tap it to see each mood. Beside it, a little one for every
  Claude Code session running on the PC, each in its own colour and with its project's name: walking and typing while a
  turn runs, typing slowly while a background command runs, waving under a "!" while it waits for you (hopping after a
  minute), standing between turns, asleep after 3 minutes.
- **Agents**: every coding agent on the machine (Claude Code, Codex, opencode, Devin..., from their hooks, Claude
  Code's session files and herdr, in every account), those that need you first: its little mascot, its workspace, what
  kind it is, what it is doing (its terminal's title), its state (needs you, working, background, your turn, asleep)
  and for how long, under a count of each.
- **Clock**: three pages, swipe up / down: digital (seconds round a ring), analog (sweeping hands), and world time:
  this machine's zone and Argentina's by default, each with its flag (`tft-esp -zones local,America/Argentina/Buenos_Aires`,
  up to four).
- **Settings**: brightness, back to the Overview when idle, cycling the screens when idle, how long the charts span
  (30 s / 60 s), the frame counter, when to show Local AI while it works (off, after 5 / 10 / 30 s), touch calibration, and what the board knows about itself. Kept on the board.
- Any **pages** pushed with `tft-notify page`.

Notices slide in over any screen: an icon (some animated), the body, a progress bar, a sparkline, fields and up to
three buttons. Tap a button to answer (`tft-notify --wait` prints the label), touch the card anywhere to dismiss it (a tap,
a sloppy one or a flick), swipe it sideways to see the next one (the last one swiped goes), hold it to dismiss them all. Hold the top bar to calibrate the touch panel; tap its right side for
the frame counter.

**The screen moves by itself** in a few cases: a local model reading a prompt or writing for 10 s in a row brings Local
AI (once per burst of work; the screen it left comes back 20 s after the work ends, unless you touched the screen in
between), and the Settings can send it back to the Overview, or cycle the screens, when idle. **Pin** stops all of it:
tap the screen's title in the top bar (a pin shows by it) or run `tft-esp pin [on|off]`; tap again to unpin.

Every minute the whole panel is painted again, a band of 32 rows a frame, so a stray line a partial paint left behind is
repaired without a visible refresh.

## Run it

```sh
pio run -t upload                 # flash over USB (from this folder; stop tft-esp first if it uses USB)
tft-esp                           # finds the board over WiFi (tft-esp.local), else on USB
tft-esp -port tcp://192.168.0.40  # or name it: an address, or /dev/ttyUSB0
tft-esp install                   # as a systemd user service, like tft-monitor
tft-esp feed install              # in each other account: its agents and Claude usage, to the screen
tft-esp status                    # link, firmware, frame rate, free memory
tft-esp pin                       # pin the screen on show (or unpin it): nothing moves it by itself; pin on|off
tft-esp screen gpu                # show a screen: home cores processes memory gpu ai network disks docker claude agents
                                  # clock settings, or a page id; clock/2 = the Clock's world page
tft-esp bright 40                 # 10..100 %, kept on the board (-bright N sets it at every connection)
tft-esp shot shot.png             # a pixel-exact screenshot, over USB or WiFi
tft-esp touch tap 82 108          # a virtual finger: tap X Y, long X Y, swipe X Y DX DY
tft-esp video clip.mp4            # play a video (a file, a URL through yt-dlp, or "test"): --fps --width --q --delta --secs
```

**Video** goes over USB, whose chip here (a CP2102) tops out at 921600 baud: about 80 KB/s in practice, 2.6 KB a
frame at 30 fps. ffmpeg scales each frame to 240x144 (drawn doubled) and the PC sends it as two small JPEGs, the top
and the bottom, which the board decodes on its two cores at once and draws straight to the panel (33 ms a frame). The
JPEG quality follows the link: it steps down when frames are busy and back up when there is room, so every frame is
whole and the rate holds. Playback keeps real time, skipping frames the board has no room for. Measured:

| video | `--fps` | on screen | a frame | arrives in | drawn in |
|---|---|---|---|---|---|
| a concert | 30 | 28 fps | 2.3 KB | 28 ms | 33 ms |
| an F1 onboard lap (very detailed) | 30 | 26 fps | 3.0 KB | 37 ms | 34 ms |

`--width 480` is sharp but slower (it decodes four times the pixels). `--delta` sends only the tiles that changed:
57 fps on calm pictures (screens, slides, a concert stage), but on fast camera moves the tiles that wait their turn
show as squares. A URL is fetched with yt-dlp into `~/.cache/tft-esp/video` (when the installed yt-dlp is too old for
YouTube, the latest is run through `uvx`). While a video plays, the dashboard pauses and lends its two drawing tiles
as frame buffers, and the metrics wait; it all comes back 1.5 s after the last frame.

**Every account on the machine.** tft-esp runs in one account and reads that account's Claude Code sessions, its Claude
usage and its [herdr](https://herdr.dev) terminals (herdr-core: any agent it recognises, Claude Code, Codex..., with its
workspace and title; a Claude Code session herdr runs is matched to its session file by pid, so it shows once). The
other accounts send theirs with a feeder, a user service in each of them:

```sh
tft-esp feed install     # in every other account (tft-esp feed runs it in the foreground)
```

The daemon learns who is calling from the shared socket itself (`@tft-esp`, SO_PEERCRED), not from what the feed says.
The header shows who sits at the machine (logind's active session on seat0) and the Claude rings show that user's
usage (else the daemon account's). The stage shows everybody's agents, "c:" naming the user when several accounts have
some. A notice slides in when an agent asks you something (gone once answered) and when one finishes a turn of 20 s
or more.

**Agents' hooks.** `tft-notify agents-install` (mise runs it after every install and update) finds the coding agents
installed (Claude Code, Codex, opencode, Devin) and gives each the tft-notify skill and hooks: entries in
`~/.claude/settings.json`, a marked block in `~/.codex/config.toml`, a plugin in `~/.config/opencode/plugins`, hooks in `~/.config/devin/config.json`. The
hooks run `tft-notify hook TOOL`, which tells the screen at once when an agent starts working, waits for a permission
or an answer, goes idle or ends, from any account, with or without a feeder or herdr (a quick call that prints
nothing and never fails the agent). Everything else in those files stays as it was; `--remove` takes them out again.
Codex asks once to trust new hooks.

`tft-notify` works as before and reaches every running screen; `TFT_DAEMON=tft-esp tft-notify ...` targets one.
ESP32 extras: `-i ICON`, `--chart 1,2,3`, `-B Label` (buttons), and pages:

```sh
tft-notify -l action -i rocket -B Deploy -B Cancel --wait "Deploy api to prod?"     # prints Deploy or Cancel
tft-notify -l info -i spinner --id build -p 63 --chart 41,44,52,61,66 "Running tests"
tft-notify page ci --title "CI" --gauge "Coverage=81.5 %" --big "Deploys=14" --bar "Queue=12/50" \
  --spark "Build s=52,48,61,47,41" --kv branch=main --show                         # tall pages scroll (swipe up)
```

## WiFi

The ESP32 only does 2.4 GHz. Networks come from `src/wifi_secrets.h` (not in git; copy `wifi_secrets.example.h`), or
are set at run time over USB, which wins and is kept in flash: send `WIFI ssid|password` to the serial port
(`pio device monitor`). `WIFI?` says what it is doing, `WIFI scan` lists what it can hear, `WIFI-` forgets the saved
one. The board shows its address on the waiting screen, and answers to `tft-esp.local` (mDNS).

Signal matters. Below about -80 dBm (`tft-esp status` shows the board's `rssi`) packets get lost, the board's network
stack keeps what arrives out of order in memory, and a connection can stall; tft-esp then reconnects by itself (the
board drops the stale one), and with `-port auto` it falls back to USB when the board is not reachable. Over WiFi
tft-esp sends four lines a second instead of ten for the same reason; the board glides between them. A board closer to
the router, or on USB, is smoother.

The TCP port (7777) has no authentication: anyone on the network can send it notices. Use it on a network you trust.

## Speed

The bus is LovyanGFX's I2S + DMA driver at 20 MHz: 57 full-screen fills a second, against 16 with plain GPIO writes.
On top of that the renderer only repaints what changed, in 240x64 tiles pushed by DMA while the next is drawn:

- Gauges repaint only the arc between the old and the new head, and their numbers when the digits change. Ring
  pixels come from a 72x72 octant table (angle and distance), since the FPU has no divide, square root or atan2.
- Charts: the PC sends rates measured over the last second (like `rate(x[1s])`), and each column of a chart is the
  average of the second that ends at its own time, so the line is smooth and moves one pixel at a time with the clock,
  keeping its shape as it scrolls. The scale grows at once and shrinks only after the peak has been well below it for
  5 s.
- Measured on the Overview with everything moving: about 40 frames a second, 50 loop passes. `tft-esp status`
  shows `fps`, `busy` (% of the time painting) and `worst` (slowest frame, ms).

The shield's backlight is wired to power, so brightness scales the colours (about 0.5 ms per tile when below 100 %).

## Wiring

The shield has no ESP32 header, so each shield pin goes to a GPIO with a jumper wire.

| Shield pin | Signal | ESP32 GPIO | Silkscreen |
| --- | --- | --- | --- |
| D8 | LCD_D0 (touch XP) | 16 | G16 |
| D9 | LCD_D1 (touch YM) | 17 | G17 |
| D2 | LCD_D2 | 18 | G18 |
| D3 | LCD_D3 | 19 | G19 |
| D4 | LCD_D4 | 21 | G21 |
| D5 | LCD_D5 | 22 | G22 |
| D6 | LCD_D6 | 23 | G23 |
| D7 | LCD_D7 | 25 | G25 |
| A0 | RD | 27 | G27 |
| A1 | WR | 4 | G4 |
| A2 | RS (touch XM) | 33 | G33 |
| A3 | CS (touch YP) | 32 | G32 |
| A4 | RST | 13 | G13 |
| 5V | 5V | VIN | U5 |
| 3V3 | 3V3 | 3V3 | 3V3 |
| GND | GND | GND | GND |

The pins stay clear of the flash pins (6-11), the boot-strapping pins (0, 2, 12, 15) and the USB serial (1, 3). The
touch panel shares RS and CS with the display and needs analog reads on them, so they sit on ADC1 (32, 33), which
keeps working with WiFi on. To move a signal, change the `PIN_*` defines in `src/hw.h`.
