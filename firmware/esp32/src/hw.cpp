#include "hw.h"
#include <EEPROM.h>

LGFX lcd;

LGFX::LGFX() {
  auto b = bus.config();
  b.freq_write = BUS_HZ;
  b.pin_wr = PIN_WR; b.pin_rd = PIN_RD; b.pin_rs = PIN_RS;
  b.pin_d0 = PIN_D0; b.pin_d1 = PIN_D1; b.pin_d2 = PIN_D2; b.pin_d3 = PIN_D3;
  b.pin_d4 = PIN_D4; b.pin_d5 = PIN_D5; b.pin_d6 = PIN_D6; b.pin_d7 = PIN_D7;
  bus.config(b);
  panel.setBus(&bus);
  auto p = panel.config();
  p.pin_cs = PIN_CS; p.pin_rst = PIN_RST; p.pin_busy = -1;
  p.memory_width = 320; p.memory_height = 480; p.panel_width = 320; p.panel_height = 480;
  p.offset_x = 0; p.offset_y = 0; p.offset_rotation = 0;
  p.readable = true; p.invert = false; p.rgb_order = false; p.dlen_16bit = false; p.bus_shared = false;
  panel.config(p);
  setPanel(&panel);
}

// ---- touch: XP = D0, YM = D1, XM = RS, YP = CS; readings as Adafruit TouchScreen does, on a 10-bit scale ----
#define TS_XP PIN_D0
#define TS_YM PIN_D1
#define TS_XM PIN_RS
#define TS_YP PIN_CS

struct TCal { uint16_t magic; uint8_t swap; int16_t x0, x1, y0, y1; };   // same layout the first ESP32 build stored
#define TCAL_MAGIC 0x7C42
static TCal tcal;
static bool calOk;

static int adc(uint8_t pin) {
  int s = 0;
  for (uint8_t i = 0; i < 8; i++) s += analogRead(pin);
  return s >> 5;   // 8 samples, 12 -> 10 bits
}

static bool rawTouch(int16_t &rx, int16_t &ry) {
  lcd.waitDMA();                               // nothing may still be going out on these pins
  pinMode(TS_YP, INPUT); pinMode(TS_YM, INPUT);
  pinMode(TS_XP, OUTPUT); pinMode(TS_XM, OUTPUT);
  digitalWrite(TS_XP, HIGH); digitalWrite(TS_XM, LOW);
  delayMicroseconds(30);
  int x = 1023 - adc(TS_YP);
  pinMode(TS_XP, INPUT); pinMode(TS_XM, INPUT);
  pinMode(TS_YP, OUTPUT); pinMode(TS_YM, OUTPUT);
  digitalWrite(TS_YM, LOW); digitalWrite(TS_YP, HIGH);
  delayMicroseconds(30);
  int y = 1023 - adc(TS_XM);
  pinMode(TS_XP, OUTPUT); pinMode(TS_YM, OUTPUT);
  digitalWrite(TS_XP, LOW); digitalWrite(TS_YM, HIGH);
  pinMode(TS_YP, INPUT); pinMode(TS_XM, INPUT);
  delayMicroseconds(30);
  int z1 = adc(TS_XM), z2 = adc(TS_YP);
  // hand the pins back to the display: CS and RS idle high, then the bus routes D0, D1 and RS to the I2S again
  pinMode(TS_XM, OUTPUT); pinMode(TS_YP, OUTPUT); pinMode(TS_XP, OUTPUT); pinMode(TS_YM, OUTPUT);
  digitalWrite(TS_YP, HIGH); digitalWrite(TS_XM, HIGH);
  lcd.bus.init();
  if (z1 < 3) return false;
  float r = ((float)z2 / z1 - 1) * x * 300 / 1024;   // the plate resistance: low when pressed
  if (r < 80 || r > 1000) return false;
  rx = x; ry = y;
  return true;
}

bool touchCalibrated() { return calOk; }

bool touchRead(int16_t &x, int16_t &y) {
  int16_t a, b;
  if (!calOk || !rawTouch(a, b)) return false;
  int16_t h = tcal.swap ? b : a, v = tcal.swap ? a : b;
  int W = lcd.width(), H = lcd.height();
  x = constrain((long)(h - tcal.x0) * (W - 1) / (tcal.x1 - tcal.x0), 0, W - 1);
  y = constrain((long)(v - tcal.y0) * (H - 1) / (tcal.y1 - tcal.y0), 0, H - 1);
  return true;
}

static void cross(int x, int y, uint16_t c) {
  lcd.drawFastHLine(x - 14, y, 29, c); lcd.drawFastVLine(x, y - 14, 29, c); lcd.drawCircle(x, y, 8, c);
}

static void calPoint(int sx, int sy, int n, int16_t &ax, int16_t &ay) {
  lcd.fillScreen(TFT_BLACK);
  lcd.setFont(&fonts::FreeSansBold12pt7b); lcd.setTextColor(TFT_WHITE); lcd.setTextDatum(middle_center);
  lcd.drawString("Touch the cross", lcd.width() / 2, 140);
  char b[24]; snprintf(b, sizeof b, "to calibrate  %d/3", n);
  lcd.drawString(b, lcd.width() / 2, 172);
  cross(sx, sy, 0x4F3F);
  int16_t a, c;
  while (rawTouch(a, c)) delay(10);
  long sa = 0, sc = 0; uint8_t k = 0;
  while (k < 12) {
    if (rawTouch(a, c)) { sa += a; sc += c; k++; } else { sa = sc = 0; k = 0; }
    delay(10);
  }
  ax = sa / 12; ay = sc / 12;
  cross(sx, sy, 0x26B6);
  while (rawTouch(a, c)) delay(10);
}

void touchCalibrate() {
  const int M = 24, W = lcd.width(), H = lcd.height();
  int16_t a[3], b[3];
  calPoint(M, M, 1, a[0], b[0]);
  calPoint(W - 1 - M, M, 2, a[1], b[1]);
  calPoint(M, H - 1 - M, 3, a[2], b[2]);
  tcal.swap = abs(b[1] - b[0]) > abs(a[1] - a[0]);
  int16_t h0 = tcal.swap ? b[0] : a[0], h1 = tcal.swap ? b[1] : a[1];
  int16_t v0 = tcal.swap ? a[0] : b[0], v2 = tcal.swap ? a[2] : b[2];
  long span = W - 1 - 2 * M, hspan = H - 1 - 2 * M;
  tcal.x0 = h0 - (long)(h1 - h0) * M / span;
  tcal.x1 = h0 + (long)(h1 - h0) * (W - 1 - M) / span;
  tcal.y0 = v0 - (long)(v2 - v0) * M / hspan;
  tcal.y1 = v0 + (long)(v2 - v0) * (H - 1 - M) / hspan;
  tcal.magic = TCAL_MAGIC;
  calOk = tcal.x1 != tcal.x0 && tcal.y1 != tcal.y0;
  if (calOk) { EEPROM.put(0, tcal); EEPROM.commit(); }
  lcd.fillScreen(TFT_BLACK);
}

void hwInit() {
  EEPROM.begin(64);
  EEPROM.get(0, tcal);
  calOk = tcal.magic == TCAL_MAGIC && tcal.x1 != tcal.x0 && tcal.y1 != tcal.y0;
  analogSetAttenuation(ADC_11db);
  lcd.init();
  lcd.setRotation(1);
  lcd.fillScreen(TFT_BLACK);
}
