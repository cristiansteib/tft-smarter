// Between the link's transport (link.cpp) and the protocol it carries (proto.cpp), both on the link task.
#pragma once
#include <stddef.h>
#include <stdint.h>

void handleLine(const char *line, size_t len);   // one JSON line from the PC (PROTOCOL.md), into the model
void linkSaveBright();                           // the brightness, kept in flash
extern uint32_t pcAt;                            // when tft-esp itself last spoke (hello or metrics)
