# tft-esp ⇄ ESP32 protocol

One JSON object per line (`\n`), UTF-8, in both directions. The same stream runs over USB serial (921600 baud)
and over TCP port 7777 (WiFi). Every object has a type in `t`; unknown types and unknown keys are ignored, so either
side can add things without breaking the other. Lines longer than 4 KB are dropped.

The board draws everything itself, and the PC only sends data. Screens, swipes and animations are local to the
board, so they run at the display's frame rate whatever the link does.

## PC → board

| `t` | When | Content |
| --- | --- | --- |
| `hi` | once per connection | `agent`, `ver`, `host` |
| `m` | 10 per second | live metrics, see below |
| `s` | every 2 s | slower data: docker, claude, top processes, disks, latency |
| `n` | when the notices change | `list`: the active notices, most urgent first (at most 5) |
| `p` | when the pages change | `list`: the custom pages pushed with `tft-notify page` |
| `go` | `tft-esp screen` | `to`: a screen name or page id, optionally `/N` pages down |
| `cfg` | on connect (`-bright`), `tft-esp bright` | `bright`: 10..100 % |
| `shot` | `tft-esp shot` | none: the board answers with its screen |
| `touch` | `tft-esp touch` | a virtual finger: `x`, `y`, moved by `dx`, `dy` over `ms`, then lifted |

**Video** is the one binary message: the byte 0x02 where a line would start, the packet's length in 3 bytes (little
endian), then the packet (at most 9 KB), no newline. A packet carries 16x16 tiles of the picture: all of them (the
default), or only those that changed (`tft-esp video --delta`):

| bytes | |
|---|---|
| 1 | `T` |
| 1 | scale: 2 draws each pixel as 2x2 (a picture up to 240x160), 1 as is (up to 480x320) |
| 1, 1 | the picture's size in tiles: columns, rows |
| 1 | flags: 1 = it carries the JPEG tables (the first packet, and after a lost one) |
| 1 | its number, repeated in the answer |
| cols x rows / 8 | which tiles it carries, one bit each, LSB first, row by row |
| 2 | the first JPEG's length (LE) |
| rest | two JPEGs (baseline, 4:2:0): those tiles side by side, `cols` to a row, in grid order; the first holds the top rows, the second the rest (it may be empty). The board decodes them on its two cores at once. |

The JPEG tables (DQT, DHT) come only with flag 1, in the first JPEG before its SOF: when the quality changes, and after
a lost packet. The board keeps the last ones, and every other JPEG leaves them out (SOI, SOF, SOS, data). The board
answers each packet with `vack` once it is drawn; the PC keeps two in flight, so one arrives while the other is drawn.

`m`: `cpu` % · `cores` [% per core] · `ram` % · `swap` % · `ct` CPU °C · `gpu` % · `gt` GPU °C · `vram` % ·
`gw` / `gl` GPU watts / limit · `dn` / `up` bit/s · `load` [1, 5, 15 min] · `time` "HH:MM:SS" · `upt` uptime s.

`m` also carries `dr` / `dw` (bytes/s read from / written to the physical disks, over the last second) and `db` (% of the time the busiest disk had a request in flight).

`m`'s `dn` / `up` are rates over the last second (a sliding window), not since the previous line.

`s`: `docker` {`up`, `total`, `bad`, `top` [[container, MB]], `badList` [names]} · `claude` {`ctx`, `s5h`, `wk` %,
`reset` min, `busy`} · `top` [[name, % of one core]] · `mem` [[name, MB]] (ten each) · `disks` [[name, %]] ·
`lat` ms (-1 = failed) · `date` "Thu 26 Nov 2026" · `agents` [{`id`, `n` project, `b` working, `st` 0 idle / 1 busy (a turn runs) / 2 shell (a background command runs) / 3 waiting (for the user: a permission prompt or a question), `for` seconds in that state, `k` kind (claude-code, codex, opencode, devin...), `ti` what it is doing (ASCII)}] (every account's coding agents: Claude Code sessions and herdr's, a "c:" prefix naming the user when several have some) · `user` who sits at the machine (live Claude Code
sessions) · `zones` [{`city`, `cc` country code, `off` seconds ahead of local time}] · `ai` (only when an Ollama
server answers) {`srv` [{`v` version, `at` "host :11434" or its container, `n` models installed, `gb` their size}],
`run` [{`n` model, `p` parameters, `q` quantization, `gb` size in memory, `vgb` the part in VRAM, `ctx` context, `exp`
s until it unloads (-1 never), `s` its server}], `ph` 0 idle / 1 reading a prompt / 2 writing / 3 loading a model,
`tps` tokens/s written, `pps` prompt tokens/s, `prog` % of the prompt read, `gen` tokens written so far, `last` /
`lastn` the last answer's tokens/s and tokens, `req` requests in the last 10 min, `cpu` the runners' CPU %, `vu` / `vt`
the GPU's memory used / total MB}.

`s`'s `io` (the Insight screen): `who` [[unit, read B/s, write B/s, kind]] (up to 6, heaviest first: a Docker container, a systemd service, a process of the daemon's own user, `kernel`, and `other users` for the desktop of accounts it cannot read; kind says which: `docker`, `service`, `proc`, `kernel`, `users`, and a missing or unknown kind is `proc`) · `dev` [[disk, busy %, ms per request]] · `psi` [cpu, memory, io]: % of the last 10 s tasks waited for it · `full` [memory, io]: % every task waited · `lvl` 0 calm / 1 something waits / 2 it hurts, `vt` its headline and `vd` the detail (who is behind it). The board shows it under the Overview: swipe up there, down to go back.

A notice: `id` · `lvl` (info, success, warn, error, action) · `title` · `body` · `src` · `act` · `prog` 0..100 ·
`fields` [[label, value]] · `color` "#RRGGBB" · `icon` · `chart` [numbers] · `btn` [labels] · `ttl` s (0 = stays) · `age` s.

A page: `id` · `title` · `icon` · `color` · `w` [widgets]. A widget is
`{"type": "gauge" | "bar" | "big" | "text" | "kv" | "spark", "label", "value", "max", "unit", "text", "color", "values", "rows"}`.

## Board → PC

| `t` | When | Content |
| --- | --- | --- |
| `hi` | on connect and every 5 s | `proto` (1), `fw`, `board` ("esp32"), `w`, `h`, `fps`, `heap`, `rssi` |
| `btn` | a notice button is tapped | `id`, `b` (the button label) |
| `dis` | a notice is dismissed on the screen | `id`, or `all`: true |
| `vack` | a video packet is on the screen | `s`: its number, `ms`: how long it took to draw (-1: no room, not drawn), `rx`: to arrive, `fail`: it could not be decoded |
| `shot` | asked for a screenshot | `x`, `y`, `w`, `h` and `d`: runs of (count, colour hi, colour lo), base64; then `end`: true |

## USB only: plain-text commands

`WIFI ssid|password` saves a network and joins it, `WIFI-` forgets it, `WIFI?` reports the state, `WIFI scan`
lists the networks it can hear, and `BRIGHT 10..100` sets the brightness. They are not
accepted over the network: changing them needs physical access to the board.
