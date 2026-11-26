// Video frames from the PC (tft-esp video): JPEGs that arrive as binary packets among the JSON lines (0x02, a 3-byte
// little-endian length, the JPEG). The link task (core 0) writes them into the memory of a compositor tile, which the
// UI (core 1) lends while a video plays, since it composes nothing then; the UI decodes each frame straight onto the
// panel and answers {"t":"vack","s":its number,"ms":...}. A frame that cannot be taken (the first one, which asks for
// that memory, or one that is too big) is answered with ms -1, so the PC never waits for nothing.
#pragma once
#include <Arduino.h>

#define VIDEO_SEQ_AT 5               // the packet's number: its 6th byte

void videoBegin();                   // at boot, before WiFi: the second core's decoder
uint8_t *videoClaim(uint32_t len);   // core 0: where to write a frame of len bytes (nullptr: no room, skip it)
void videoRefused(uint8_t seq);      // core 0: a skipped packet is over: the PC hears it was refused
void videoCommit(uint32_t rxMs);     // core 0: the frame is complete (rxMs: how long it took to arrive)
void videoAbort();                   // core 0: the packet was cut short
bool videoShow();                    // core 1: draw a waiting frame; true while a video plays
bool videoPlaying();                 // either core: a video has the screen (or asked for it)
