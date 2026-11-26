// The link to the PC: JSON lines over USB serial and over TCP (WiFi, port 7777) at once. Everything here runs on
// core 0, in its own task: joining the network, accepting tft-esp, reading and parsing lines into the model, and
// sending what the screens queue (button taps, dismissals, the periodic hello).
#pragma once
#include <Arduino.h>

void linkAlloc();                                 // setup(): the model (55 KB in one piece), early
void linkStart();                                 // setup(): WiFi and the link task, last
void linkSend(const char *line);                  // queue one JSON line for the PC (any core, newline added)
void linkSendBlocking(const char *line);          // the same, waiting for room instead of dropping (screenshots)
extern volatile bool shotWanted;                  // the PC asked for a screenshot (tft-esp shot)
void linkKeepBright();                            // the brightness changed on the board: keep it in flash (core 0 does it)
// A virtual finger from the PC (tft-esp touch): pressed at x, y, moved by dx, dy over ms, then lifted. The UI reads it
// in place of the panel, so taps, long presses, swipes and scrolls go through the real gesture code.
struct FakeTouch { volatile bool pending; int16_t x, y, dx, dy; uint16_t ms; };
extern FakeTouch fakeTouch;
extern char gotoWanted[65];                         // the PC asked for a screen by name (tft-esp screen); "" = nothing pending
bool linkWifiUp();
void linkNetText(char *buf, size_t n);            // "192.168.0.40" / "joining Fibertel 408" / "usb only"
int linkRssi();
bool linkPcConnected();                           // a line from tft-esp in the last few seconds

// The renderer reports its frame rate here; the hello line carries it to the PC.
extern volatile uint16_t statFps, statLoops, statBusy, statWorst;   // painted frames/s, loop passes/s, % of the time painting, slowest frame ms
void linkUartWatch();   // count the bytes the UART loses (after Serial.begin)
