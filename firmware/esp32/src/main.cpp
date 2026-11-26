// ESP32 screen for tft-esp: the PC sends data as JSON lines (PROTOCOL.md) over WiFi or USB, and this draws it.
// Core 0 runs the link (WiFi, TCP, USB, parsing); core 1 (this loop) only draws, at up to 60 frames a second.
#include "hw.h"
#include "link.h"
#include "ui.h"

void setup() {
  Serial.setRxBufferSize(4096);
  Serial.begin(115200);
  hwInit();
  // The big blocks first, while the heap is in one piece: the UI's tiles and chart buffers, then the model (in
  // linkStart), and only then WiFi, whose many small buffers would otherwise leave no room for them, or leave the
  // heap in pieces too small for lwIP's send buffers (a TCP client then gets nothing: EAGAIN on every send).
  uiBegin();
  linkStart();
  if (!touchCalibrated()) touchCalibrate();
}

void loop() { uiFrame(); }
