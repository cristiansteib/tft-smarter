// The link to the PC: JSON lines over USB serial and over TCP (WiFi, port 7777) at once. Everything here runs on
// core 0, in its own task: joining the network, accepting tft-esp, reading and parsing lines into the model, and
// sending what the screens queue (button taps, dismissals, the periodic hello).
#pragma once
#include <Arduino.h>

void linkStart();                                 // call once from setup(), after Serial.begin
void linkSend(const char *line);                  // queue one JSON line for the PC (any core, newline added)
void linkSendBlocking(const char *line);          // the same, waiting for room instead of dropping (screenshots)
extern volatile bool shotWanted;                  // the PC asked for a screenshot (tft-esp shot)
void linkKeepBright();                            // the brightness changed on the board: keep it in flash (core 0 does it)
extern char gotoWanted[65];                         // the PC asked for a screen by name (tft-esp screen); "" = nothing pending
bool linkWifiUp();
void linkNetText(char *buf, size_t n);            // "192.168.0.40" / "joining Fibertel 408" / "usb only"
int linkRssi();
bool linkPcConnected();                           // a line from tft-esp in the last few seconds

// The renderer reports its frame rate here; the hello line carries it to the PC.
extern volatile uint16_t statFps, statLoops, statBusy, statWorst;   // painted frames/s, loop passes/s, % of the time painting, slowest frame ms
