// The hardware: the 3.5" ILI9486 shield on the 8-bit bus (LovyanGFX's I2S + DMA driver, 20 MHz) and its 4-wire
// resistive touch panel, which shares four pins with that bus.
#pragma once
#define LGFX_USE_V1
#include <LovyanGFX.hpp>

// shield pin -> GPIO (see README.md for the wiring)
#define PIN_D0 16   // shield D8,  also touch XP
#define PIN_D1 17   // shield D9,  also touch YM
#define PIN_D2 18
#define PIN_D3 19
#define PIN_D4 21
#define PIN_D5 22
#define PIN_D6 23
#define PIN_D7 25
#define PIN_RD 27   // shield A0
#define PIN_WR 4    // shield A1
#define PIN_RS 33   // shield A2, also touch XM (ADC1)
#define PIN_CS 32   // shield A3, also touch YP (ADC1)
#define PIN_RST 13  // shield A4

#ifndef BUS_HZ
#define BUS_HZ 20000000
#endif

class LGFX : public lgfx::LGFX_Device {
 public:
  lgfx::Panel_ILI9486 panel;
  lgfx::Bus_Parallel8 bus;
  LGFX();
};

extern LGFX lcd;

void hwInit();
// The touch point in screen coordinates. Only between frames: the pins are borrowed from the display bus.
bool touchRead(int16_t &x, int16_t &y);
bool touchCalibrated();
void touchCalibrate();   // three taps on crosses; kept in flash
