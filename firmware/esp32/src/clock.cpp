// CLOCK: three pages, one under the other (swipe up / down): digital, analog, world
#include "ui_core.h"

static const Rect CLK_TIME = {8, 36, 300, 280}, CLK_RING = {316, 36, 156, 280};
static uint32_t secT0; static int secLast = -1;   // when the seconds last changed, for the motion between two samples
static Spring sSec;
static float clockSeconds() { return atoi(M.time + 6) + fminf((now - secT0) / 1000.0f, 0.999f); }
static int clockMinutes() { return atoi(M.time) * 60 + atoi(M.time + 3); }   // local, since midnight

static void clockDigital(Spr &s, int x, int oy, const Rect &tile, int dx) {
  if (visible(CLK_TIME, tile, dx)) {
    card(s, x, oy, CLK_TIME);
    char b[8];
    snprintf(b, sizeof b, "%.5s", M.time);
    s.setTextSize(1.55f);
    text(s, x, oy, 158, 130, b, &fonts::Font7, col::TEXT, middle_center);
    s.setTextSize(1);
    text(s, x, oy, 158, 214, S.date, &fonts::FreeSansBold12pt7b, col::CYAN, middle_center);
    if (host[0]) text(s, x, oy, 158, 254, host, &fonts::FreeSans9pt7b, col::DIM, middle_center);
  }
  if (visible(CLK_RING, tile, dx)) {
    card(s, x, oy, CLK_RING);
    int cx = 394, cy = 150;
    ring(s, x, oy, cx, cy, 66, 56, sSec.x / 60, col::CARD2, col::CARD, solidArc, (void *)(uintptr_t)col::CYAN);
    char b[8];
    snprintf(b, sizeof b, "%02d", (int)sSec.x % 60);
    text(s, x, oy, cx, cy, b, &fonts::FreeSansBold24pt7b, col::TEXT, middle_center);
    text(s, x, oy, cx, cy + 92, "seconds", &fonts::FreeSans9pt7b, col::DIM, middle_center);
  }
}

static void clockAnalog(Spr &s, int x, int oy, const Rect &tile, int dx) {
  const int top = 36 + PAGE_H, cx = 240, cy = top + PAGE_H / 2 - 6, R = 128;
  Rect r = {8, (int16_t)top, 464, (int16_t)(PAGE_H - 8)};
  if (!visible(r, tile, dx)) return;
  card(s, x, oy, r);
  s.fillSmoothCircle(cx + x, cy + oy, R, col::CARD2);
  s.fillSmoothCircle(cx + x, cy + oy, R - 4, col::BG);
  for (int i = 0; i < 60; i++) {                 // the ticks: long and bright on the hours
    float a = i * 0.10472f;
    bool h = i % 5 == 0;
    float r0 = h ? R - 20 : R - 12, r1 = R - 7;
    s.drawWideLine(cx + cosf(a) * r0 + x, cy + sinf(a) * r0 + oy, cx + cosf(a) * r1 + x, cy + sinf(a) * r1 + oy, h ? 1.8f : 0.7f, h ? col::TEXT : col::FAINT);
  }
  float sec = sSec.x, mins = clockMinutes() % 60 + sec / 60, hrs = (clockMinutes() / 60) % 12 + mins / 60;
  auto hand = [&](float turns, float len, float w0, float w1, uint16_t c) {
    float a = turns * 6.28318f - 1.5708f;
    s.drawWedgeLine(cx + x, cy + oy, cx + cosf(a) * len + x, cy + sinf(a) * len + oy, w0, w1, c);
  };
  hand(hrs / 12, R * 0.52f, 5, 2.5f, col::TEXT);
  hand(mins / 60, R * 0.78f, 4, 1.6f, col::TEXT);
  hand(sec / 60, R * 0.86f, 1.4f, 0.8f, col::CORAL);
  s.fillSmoothCircle(cx + x, cy + oy, 6, col::CORAL);
  text(s, x, oy, 70, top + 30, S.date, &fonts::FreeSansBold9pt7b, col::DIM, middle_center);
}

static void clockWorld(Spr &s, int x, int oy, const Rect &tile, int dx) {
  const int top = 36 + 2 * PAGE_H;
  int n = max(1, (int)S.nzones), cw = (464 - (n - 1) * 8) / n;
  for (int i = 0; i < S.nzones; i++) {
    Rect r = {(int16_t)(8 + i * (cw + 8)), (int16_t)top, (int16_t)cw, (int16_t)(PAGE_H - 8)};
    if (!visible(r, tile, dx)) continue;
    card(s, x, oy, r);
    int mx = r.x + r.w / 2;
    int fw = min(cw - 40, 120), fh = fw * 2 / 3;
    flag(s, x, oy, mx - fw / 2, top + 22, fw, fh, S.zones[i].cc);
    text(s, x, oy, mx, top + 40 + fh, S.zones[i].city, &fonts::FreeSansBold12pt7b, col::TEXT, middle_center);
    int m = clockMinutes() + S.zones[i].off / 60, day = m < 0 ? -1 : m >= 1440 ? 1 : 0;
    m = (m % 1440 + 1440) % 1440;
    char b[16];
    snprintf(b, sizeof b, "%02d:%02d", m / 60, m % 60);
    text(s, x, oy, mx, top + 104 + fh, b, n > 2 ? &fonts::FreeSansBold18pt7b : &fonts::FreeSansBold24pt7b, col::TEXT, middle_center);
    snprintf(b, sizeof b, ":%02d", (int)sSec.x % 60);
    text(s, x, oy, mx, top + 140 + fh, b, &fonts::FreeSans9pt7b, col::DIM, middle_center);
    const char *when = day < 0 ? "yesterday" : day > 0 ? "tomorrow" : "today";
    if (S.zones[i].off) snprintf(b, sizeof b, "%s, %+d h", when, (int)(S.zones[i].off / 3600));
    else snprintf(b, sizeof b, "here");
    text(s, x, oy, mx, top + 166 + fh, b, &fonts::FreeSans9pt7b, S.zones[i].off ? col::CYAN : col::TEAL, middle_center);
  }
  if (!S.nzones) text(s, x, oy, 240, top + 120, "no time zones (tft-esp -zones)", &fonts::FreeSans9pt7b, col::DIM, middle_center);
}

static void draw(Spr &s, int ox, int oy, const Rect &tile, int dx) {
  int x = ox + dx;
  clockDigital(s, x, oy, tile, dx);
  clockAnalog(s, x, oy, tile, dx);
  clockWorld(s, x, oy, tile, dx);
}

static void regions(Regions &out) { out.add(CONTENT, mixHash(strHash(M.time) ^ strHash(S.date), (uint32_t)(sSec.x * 8)) ^ S.nzones); }

static int height() { return 3 * PAGE_H; }

static void animate() {
  if (!hasM) return;                             // the clock's seconds, smooth between two samples
  int sec = atoi(M.time + 6);
  if (sec != secLast) { secLast = sec; secT0 = now; }
  float target = clockSeconds();
  if (target < sSec.x - 30) sSec.snap(target); else sSec.step(target, dt, 20);   // :59 -> :00 jumps, it does not run back
}

const Screen clockScreen = {
  .name = "clock", .title = "Clock", .icon = "clock",
  .draw = draw, .regions = regions, .animate = animate, .height = height,
  .paged = true,
};
