---
name: tft-notify
description: The user has a screen on their desk. Use `tft-notify` to tell them when long work finished or failed, or when you need them to act now and they may not be watching.
---

# tft-notify

```sh
tft-notify -l LEVEL [-s SOURCE] [-a "what to do"] "Short title" "optional body"
```

Levels: `info` (FYI, 20s) · `success` (30s) · `warn` (2m) · `error` (10m) · `action` = you are blocked on the user; blinks until tapped.

More: `-f key=value` rows, `-p 0-100` progress, `--id ID` updates one notice instead of stacking, `-t 90s|0` time on
screen, `--wait --timeout 10m` blocks until tapped (exit 0; 4 expired, 5 timeout), `--json`. Exit 3 = no screen: carry on.
All flags: `tft-notify --help-json`.

ESP32 screen (tft-esp) only, ignored elsewhere: `-i ICON` (check, cross, warn, build, test, deploy, git, bot, spinner,
pulse, ... see `--help-json`), `--chart 1,2,3` sparkline, `-B Label` buttons (up to 3): with `--wait` the tapped label
is printed, so you can ask a yes/no question. `tft-notify page ID --gauge "Coverage=81 %" --kv k=v --show` keeps a small
dashboard on screen (`unpage ID` removes it).

- Hooks already show the screen when you work, finish, or wait on a permission prompt or a question: don't send
  notices for those. Use it for what only you know (results, a decision you need, a long job's outcome).
- One notice per event, title under ~40 chars, ASCII. Not for routine progress.
- With `action`, still ask in the chat: the screen only gets their attention.

```sh
tft-notify -l success -s claude "Tests pass" "142 passed in 38s"
tft-notify -l action -s claude -a "Answer in the terminal" "Need your OK to push"
ok=$(tft-notify -l action -s claude -i git -B Push -B "Not now" --wait --timeout 10m "Push to main?")   # ESP32: "Push" / "Not now"
```
