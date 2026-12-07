// Vector icons, drawn with the anti-aliased primitives so they stay crisp at any size. r is the icon's radius; t is
// the time in ms, for the ones that move: spinner and pulse loop, bell swings, heart beats, the arrows bob, the clock
// ticks, the robot blinks, and check / cross draw themselves on during their first 400 ms (t counts from the icon's
// first appearance).
#include "gfx.h"
#include <math.h>
#include <utility>

static void line(Spr &s, int ox, int oy, float x0, float y0, float x1, float y1, float w, uint16_t c) {
  s.drawWideLine(x0 + ox, y0 + oy, x1 + ox, y1 + oy, w, c);
}

void icon(Spr &s, int ox, int oy, int x, int y, int r, const char *n, uint16_t c, uint32_t t) {
  float R = r, w = max(1.2f, R * 0.13f);   // stroke half-width
  float k = clamp01(t / 400.0f);           // draw-on progress
  if (!strcmp(n, "check")) {
    s.fillSmoothCircle(x + ox, y + oy, R, c);
    float ax = x - R * .45f, ay = y, bx = x - R * .1f, by = y + R * .35f, cx = x + R * .5f, cy = y - R * .35f;
    float k1 = clamp01(k * 2), k2 = clamp01(k * 2 - 1);
    line(s, ox, oy, ax, ay, ax + (bx - ax) * k1, ay + (by - ay) * k1, w * 1.1f, col::BG);
    if (k2 > 0) line(s, ox, oy, bx, by, bx + (cx - bx) * k2, by + (cy - by) * k2, w * 1.1f, col::BG);
  } else if (!strcmp(n, "cross")) {
    s.fillSmoothCircle(x + ox, y + oy, R, c);
    float d = R * .38f * easeOut(k);
    line(s, ox, oy, x - d, y - d, x + d, y + d, w * 1.1f, col::BG);
    line(s, ox, oy, x - d, y + d, x + d, y - d, w * 1.1f, col::BG);
  } else if (!strcmp(n, "info")) {
    s.fillSmoothCircle(x + ox, y + oy, R, c);
    s.fillSmoothCircle(x + ox, y - R * .42f + oy, w * 1.2f, col::BG);
    line(s, ox, oy, x, y - R * .1f, x, y + R * .5f, w * 1.1f, col::BG);
  } else if (!strcmp(n, "warn")) {
    float h = R * 1.8f, top = y - R * .95f;
    for (int i = 0; i < (int)h; i++) {   // a filled triangle, scanline by scanline (the edges get the wide lines)
      float half = i * 0.58f;
      s.drawFastHLine(x - half + ox, top + i + oy, half * 2, c);
    }
    line(s, ox, oy, x, top, x - h * .58f, top + h, 1.0f, c);
    line(s, ox, oy, x, top, x + h * .58f, top + h, 1.0f, c);
    line(s, ox, oy, x, top + h * .35f, x, top + h * .68f, w, col::BG);
    s.fillSmoothCircle(x + ox, top + h * .84f + oy, w * 1.1f, col::BG);
  } else if (!strcmp(n, "bell")) {
    float sw = sinf(t / 160.0f) * 0.22f * (1 - clamp01((t % 3000) / 1200.0f));   // rings, then rests
    float bx = x + sinf(sw) * R * .15f;
    s.fillSmoothRoundRect(bx - R * .6f + ox, y - R * .65f + oy, R * 1.2f, R * 1.2f, R * .55f, c);
    s.fillRect(bx - R * .6f + ox, y + oy, R * 1.2f, R * .3f, c);
    s.fillSmoothRoundRect(x - R * .85f + ox, y + R * .25f + oy, R * 1.7f, R * .25f, R * .12f, c);
    s.fillSmoothCircle(x + sinf(sw) * R * .45f + ox, y + R * .7f + oy, R * .18f, c);
    s.fillSmoothCircle(bx + ox, y - R * .78f + oy, R * .12f, c);
  } else if (!strcmp(n, "spinner")) {
    for (int i = 0; i < 8; i++) {
      float a = i * 0.785398f + t / 140.0f * 0.785398f;
      float f = (float)i / 8;
      s.fillSmoothCircle(x + cosf(a) * R * .72f + ox, y + sinf(a) * R * .72f + oy, R * (.09f + .1f * f), mix(col::BG, c, .2f + .8f * f));
    }
  } else if (!strcmp(n, "pulse")) {
    for (int i = 0; i < 3; i++) {
      float p = fmodf(t / 1400.0f + i / 3.0f, 1.0f);
      float rr = R * (.25f + .75f * p);
      uint16_t cc = mix(c, col::BG, p);
      s.fillSmoothCircle(x + ox, y + oy, rr, cc);
      s.fillSmoothCircle(x + ox, y + oy, max(0.0f, rr - w * 1.2f), col::BG);
    }
    s.fillSmoothCircle(x + ox, y + oy, R * .25f, c);
  } else if (!strcmp(n, "heart")) {
    float b = 1 + 0.12f * powf(fmaxf(0, sinf(t / 180.0f)), 8);
    float rr = R * .36f * b;
    s.fillSmoothCircle(x - rr * .9f + ox, y - rr * .45f + oy, rr, c);
    s.fillSmoothCircle(x + rr * .9f + ox, y - rr * .45f + oy, rr, c);
    for (int i = 0; i < (int)(R * b); i++) {
      float half = (R * b - i) * 1.0f;
      s.drawFastHLine(x - half + ox, y - rr * .2f + i + oy, half * 2, c);
    }
  } else if (!strcmp(n, "download") || !strcmp(n, "upload")) {
    bool dn = n[0] == 'd';
    float bob = sinf(t / 220.0f) * R * .1f * (dn ? 1 : -1);
    float y0 = y - R * .7f + bob, y1 = y + R * .25f + bob;
    if (!dn) { float tmp = y0; y0 = y1; y1 = tmp; }
    line(s, ox, oy, x, y0, x, y1, w, c);
    line(s, ox, oy, x - R * .4f, y1 - (dn ? R * .4f : -R * .4f), x, y1, w, c);
    line(s, ox, oy, x + R * .4f, y1 - (dn ? R * .4f : -R * .4f), x, y1, w, c);
    line(s, ox, oy, x - R * .7f, y + R * .75f, x + R * .7f, y + R * .75f, w, c);
  } else if (!strcmp(n, "clock")) {
    s.fillSmoothCircle(x + ox, y + oy, R, c);
    s.fillSmoothCircle(x + ox, y + oy, R - w * 2, col::BG);
    float a = t / 1000.0f * 6.2832f / 60 - 1.5708f;
    line(s, ox, oy, x, y, x + cosf(a) * R * .65f, y + sinf(a) * R * .65f, w * .7f, c);
    line(s, ox, oy, x, y, x, y - R * .45f, w * .8f, c);
  } else if (!strcmp(n, "cloud")) {
    s.fillSmoothCircle(x - R * .4f + ox, y + R * .1f + oy, R * .42f, c);
    s.fillSmoothCircle(x + R * .1f + ox, y - R * .15f + oy, R * .55f, c);
    s.fillSmoothCircle(x + R * .55f + ox, y + R * .15f + oy, R * .38f, c);
    s.fillSmoothRoundRect(x - R * .8f + ox, y + R * .1f + oy, R * 1.7f, R * .45f, R * .22f, c);
  } else if (!strcmp(n, "build")) {   // a hammer
    float a = -0.6f + sinf(t / 300.0f) * 0.08f;
    float hx = x + cosf(a - 1.5708f) * R * .2f, hy = y + sinf(a - 1.5708f) * R * .2f;
    line(s, ox, oy, x - R * .55f, y + R * .7f, hx, hy, w * 1.1f, c);
    float ca = cosf(a), sa = sinf(a);
    line(s, ox, oy, hx - ca * R * .55f, hy - sa * R * .55f, hx + ca * R * .45f, hy + sa * R * .45f, R * .22f, c);
  } else if (!strcmp(n, "test")) {    // a flask
    line(s, ox, oy, x - R * .2f, y - R * .8f, x - R * .2f, y - R * .2f, w, c);
    line(s, ox, oy, x + R * .2f, y - R * .8f, x + R * .2f, y - R * .2f, w, c);
    line(s, ox, oy, x - R * .35f, y - R * .8f, x + R * .35f, y - R * .8f, w, c);
    for (int i = 0; i < (int)(R * .95f); i++) {
      float half = R * .2f + i * 0.62f;
      s.drawFastHLine(x - half + ox, y - R * .2f + i + oy, half * 2, i > R * .35f ? c : mix(col::BG, c, .35f));
    }
    s.fillSmoothCircle(x - R * .15f + ox, y + R * .45f - fmodf(t / 30.0f, R * .4f) + oy, R * .08f, col::BG);
  } else if (!strcmp(n, "deploy") || !strcmp(n, "rocket")) {
    float lift = sinf(t / 180.0f) * R * .05f;
    float yy = y + lift;
    s.fillSmoothRoundRect(x - R * .28f + ox, yy - R * .85f + oy, R * .56f, R * 1.3f, R * .28f, c);
    for (int i = 0; i < (int)(R * .35f); i++) {    // fins
      s.drawFastHLine(x - R * .28f - i * .9f + ox, yy + R * .1f + i + oy, i * .9f + 1, c);
      s.drawFastHLine(x + R * .28f + ox, yy + R * .1f + i + oy, i * .9f + 1, c);
    }
    s.fillSmoothCircle(x + ox, yy - R * .3f + oy, R * .13f, col::BG);
    float fl = R * (.25f + .15f * sinf(t / 60.0f));
    s.fillSmoothCircle(x + ox, yy + R * .55f + fl * .6f + oy, fl * .55f, col::ORANGE);
    s.fillSmoothCircle(x + ox, yy + R * .55f + fl * .4f + oy, fl * .3f, col::AMBER);
  } else if (!strcmp(n, "git")) {
    float ax = x - R * .35f, ay = y - R * .6f, bx = x - R * .35f, by = y + R * .6f, cx = x + R * .45f, cy = y - R * .2f;
    line(s, ox, oy, ax, ay, bx, by, w, c);
    line(s, ox, oy, cx, cy, ax, y + R * .15f, w, c);
    for (auto p : {std::make_pair(ax, ay), std::make_pair(bx, by), std::make_pair(cx, cy)}) {
      s.fillSmoothCircle(p.first + ox, p.second + oy, R * .22f, c);
      s.fillSmoothCircle(p.first + ox, p.second + oy, R * .1f, col::BG);
    }
  } else if (!strcmp(n, "chip")) {   // a processor: pins on four sides, a core inside
    float a = R * .55f;
    for (int i = -1; i <= 1; i++) {
      float o = i * R * .36f;
      line(s, ox, oy, x + o, y - R * .92f, x + o, y - a, w * .8f, c); line(s, ox, oy, x + o, y + a, x + o, y + R * .92f, w * .8f, c);
      line(s, ox, oy, x - R * .92f, y + o, x - a, y + o, w * .8f, c); line(s, ox, oy, x + a, y + o, x + R * .92f, y + o, w * .8f, c);
    }
    s.fillSmoothRoundRect(x - a + ox, y - a + oy, 2 * a, 2 * a, R * .18f, c);
    s.fillSmoothRoundRect(x - a * .45f + ox, y - a * .45f + oy, a * .9f, a * .9f, R * .08f, col::BG);
  } else if (!strcmp(n, "bot")) {
    s.fillSmoothRoundRect(x - R * .75f + ox, y - R * .5f + oy, R * 1.5f, R * 1.15f, R * .3f, c);
    line(s, ox, oy, x, y - R * .5f, x, y - R * .85f, w * .8f, c);
    s.fillSmoothCircle(x + ox, y - R * .9f + oy, R * .13f, c);
    bool blink = (t % 3200) < 140;
    float eh = blink ? R * .04f : R * .14f;
    s.fillSmoothRoundRect(x - R * .45f + ox, y - eh + oy, R * .26f, eh * 2, eh, col::BG);
    s.fillSmoothRoundRect(x + R * .19f + ox, y - eh + oy, R * .26f, eh * 2, eh, col::BG);
  } else if (!strcmp(n, "docker")) {   // the whale's containers
    float b = R * .3f;
    for (int i = 0; i < 3; i++) s.fillRect(x - R * .8f + i * (b + 2) + ox, y - b * .3f + oy, b, b, c);
    for (int i = 0; i < 2; i++) s.fillRect(x - R * .8f + (i + 1) * (b + 2) + ox, y - b * 1.4f + oy, b, b, c);
    s.fillSmoothRoundRect(x - R * .95f + ox, y + b * .8f + oy, R * 1.9f, R * .45f, R * .2f, c);
  } else if (!strcmp(n, "lock")) {
    s.fillSmoothCircle(x + ox, y - R * .3f + oy, R * .45f, c);
    s.fillSmoothCircle(x + ox, y - R * .3f + oy, R * .45f - w * 2, col::BG);
    s.fillSmoothRoundRect(x - R * .65f + ox, y - R * .2f + oy, R * 1.3f, R * 1.0f, R * .15f, c);
    s.fillSmoothCircle(x + ox, y + R * .25f + oy, R * .13f, col::BG);
  } else if (!strcmp(n, "home")) {
    for (int i = 0; i < (int)(R * .7f); i++) {   // the roof
      float half = R * .1f + i * 1.15f;
      s.drawFastHLine(x - half + ox, y - R * .78f + i + oy, half * 2, c);
    }
    s.fillRect(x - R * .6f + ox, y - R * .1f + oy, R * 1.2f, R * .85f, c);
    s.fillSmoothRoundRect(x - R * .17f + ox, y + R * .25f + oy, R * .34f, R * .5f, R * .08f, col::BG);
  } else if (!strcmp(n, "user")) {   // head and shoulders
    s.fillSmoothCircle(x + ox, y - R * .4f + oy, R * .4f, c);
    s.fillSmoothRoundRect(x - R * .85f + ox, y + R * .12f + oy, R * 1.7f, R * .9f, R * .45f, c);
  } else if (!strcmp(n, "app")) {     // a window with a prompt in it
    s.fillSmoothRoundRect(x - R * .95f + ox, y - R * .8f + oy, R * 1.9f, R * 1.6f, R * .3f, c);
    s.fillRect(x - R * .75f + ox, y - R * .4f + oy, R * 1.5f, R * 1.0f, col::BG);
    line(s, ox, oy, x - R * .5f, y - R * .25f, x - R * .15f, y + R * .05f, w * .8f, c);
    line(s, ox, oy, x - R * .15f, y + R * .05f, x - R * .5f, y + R * .35f, w * .8f, c);
  } else if (!strcmp(n, "gear")) {
    float a0 = t / 2000.0f;                      // turns slowly
    for (int i = 0; i < 8; i++) {
      float a = a0 + i * 0.785398f;
      line(s, ox, oy, x + cosf(a) * R * .45f, y + sinf(a) * R * .45f, x + cosf(a) * R * .92f, y + sinf(a) * R * .92f, R * .16f, c);
    }
    s.fillSmoothCircle(x + ox, y + oy, R * .68f, c);
    s.fillSmoothCircle(x + ox, y + oy, R * .3f, col::BG);
  } else if (!strcmp(n, "claude")) {
    // Claude's starburst: rays of unequal length around a small centre. Busy (t != 0) it turns and its rays breathe
    // one after the other, like Claude Code's spinner; idle (t == 0) it rests.
    static const float LEN[12] = {1.0f, .78f, .92f, .7f, .96f, .82f, 1.0f, .74f, .9f, .68f, .95f, .8f};
    float spin = t ? t / 2600.0f : 0;
    for (int i = 0; i < 12; i++) {
      float a = spin + i * 0.5235988f;
      float breathe = t ? 0.82f + 0.18f * sinf(t / 170.0f - i * 0.9f) : 1;
      float len = R * LEN[i] * breathe;
      line(s, ox, oy, x + cosf(a) * R * .18f, y + sinf(a) * R * .18f, x + cosf(a) * len, y + sinf(a) * len, max(1.3f, R * .1f), c);
    }
    s.fillSmoothCircle(x + ox, y + oy, R * .22f, c);
  } else {   // unknown: a dot
    s.fillSmoothCircle(x + ox, y + oy, R * .5f, c);
  }
}

// A country's flag, w x h at x, y, from simple shapes; an unknown country is a plain card with its code.
void flag(Spr &s, int ox, int oy, int x, int y, int w, int h, const char *cc) {
  auto band = [&](int i, int n, uint16_t c, bool vertical) {
    if (vertical) s.fillRect(x + w * i / n + ox, y + oy, w * (i + 1) / n - w * i / n, h, c);
    else s.fillRect(x + ox, y + h * i / n + oy, w, h * (i + 1) / n - h * i / n, c);
  };
  const uint16_t RED = rgb(206, 17, 38), WHITE = rgb(245, 245, 245), BLUE = rgb(0, 56, 147), GREEN = rgb(0, 140, 69);
  if (!strcmp(cc, "es")) {                       // red, yellow (twice as tall), red
    band(0, 4, rgb(170, 21, 27), false); band(1, 4, rgb(241, 191, 0), false); band(2, 4, rgb(241, 191, 0), false); band(3, 4, rgb(170, 21, 27), false);
  } else if (!strcmp(cc, "ar")) {                // light blue, white with the Sun of May, light blue
    uint16_t sky = rgb(116, 172, 223);
    band(0, 3, sky, false); band(1, 3, WHITE, false); band(2, 3, sky, false);
    int cx = x + w / 2, cy = y + h / 2; float r = h * 0.11f;
    for (int i = 0; i < 16; i++) {
      float a = i * 0.3927f, l = r * (i % 2 ? 1.6f : 1.9f);
      s.drawWideLine(cx + ox, cy + oy, cx + cosf(a) * l + ox, cy + sinf(a) * l + oy, 0.6f, rgb(246, 180, 14));
    }
    s.fillSmoothCircle(cx + ox, cy + oy, r, rgb(246, 180, 14));
  } else if (!strcmp(cc, "uy")) {
    for (int i = 0; i < 9; i++) band(i, 9, i % 2 ? rgb(0, 56, 168) : WHITE, false);
    s.fillRect(x + ox, y + oy, w * 2 / 5, h * 5 / 9, WHITE);
    s.fillSmoothCircle(x + w / 5 + ox, y + h * 5 / 18 + oy, h * 0.13f, rgb(252, 209, 22));
  } else if (!strcmp(cc, "fr")) { band(0, 3, BLUE, true); band(1, 3, WHITE, true); band(2, 3, RED, true);
  } else if (!strcmp(cc, "it")) { band(0, 3, GREEN, true); band(1, 3, WHITE, true); band(2, 3, RED, true);
  } else if (!strcmp(cc, "mx")) { band(0, 3, rgb(0, 104, 71), true); band(1, 3, WHITE, true); band(2, 3, RED, true);
    s.fillSmoothCircle(x + w / 2 + ox, y + h / 2 + oy, h * 0.13f, rgb(140, 90, 40));
  } else if (!strcmp(cc, "de")) { band(0, 3, rgb(20, 20, 20), false); band(1, 3, RED, false); band(2, 3, rgb(255, 206, 0), false);
  } else if (!strcmp(cc, "nl")) { band(0, 3, rgb(174, 28, 40), false); band(1, 3, WHITE, false); band(2, 3, rgb(33, 70, 139), false);
  } else if (!strcmp(cc, "co")) { band(0, 4, rgb(252, 209, 22), false); band(1, 4, rgb(252, 209, 22), false); band(2, 4, BLUE, false); band(3, 4, RED, false);
  } else if (!strcmp(cc, "pt")) { s.fillRect(x + ox, y + oy, w * 2 / 5, h, rgb(0, 102, 0)); s.fillRect(x + w * 2 / 5 + ox, y + oy, w - w * 2 / 5, h, RED);
    s.fillSmoothCircle(x + w * 2 / 5 + ox, y + h / 2 + oy, h * 0.2f, rgb(255, 230, 0));
  } else if (!strcmp(cc, "jp")) { s.fillRect(x + ox, y + oy, w, h, WHITE); s.fillSmoothCircle(x + w / 2 + ox, y + h / 2 + oy, h * 0.3f, rgb(188, 0, 45));
  } else if (!strcmp(cc, "br")) {
    s.fillRect(x + ox, y + oy, w, h, rgb(0, 156, 59));
    s.fillTriangle(x + 4 + ox, y + h / 2 + oy, x + w / 2 + ox, y + 3 + oy, x + w - 4 + ox, y + h / 2 + oy, rgb(255, 223, 0));
    s.fillTriangle(x + 4 + ox, y + h / 2 + oy, x + w / 2 + ox, y + h - 3 + oy, x + w - 4 + ox, y + h / 2 + oy, rgb(255, 223, 0));
    s.fillSmoothCircle(x + w / 2 + ox, y + h / 2 + oy, h * 0.24f, rgb(0, 39, 118));
  } else if (!strcmp(cc, "us")) {
    for (int i = 0; i < 13; i++) band(i, 13, i % 2 ? WHITE : rgb(178, 34, 52), false);
    s.fillRect(x + ox, y + oy, w * 2 / 5, h * 7 / 13, rgb(60, 59, 110));
  } else if (!strcmp(cc, "cl")) {
    band(0, 2, WHITE, false); band(1, 2, RED, false);
    s.fillRect(x + ox, y + oy, h / 2, h / 2, rgb(0, 57, 166));
    s.fillSmoothCircle(x + h / 4 + ox, y + h / 4 + oy, h * 0.08f, WHITE);
  } else if (!strcmp(cc, "gb")) {
    s.fillRect(x + ox, y + oy, w, h, rgb(1, 33, 105));
    s.drawWideLine(x + ox, y + oy, x + w + ox, y + h + oy, h * 0.1f, WHITE); s.drawWideLine(x + w + ox, y + oy, x + ox, y + h + oy, h * 0.1f, WHITE);
    s.fillRect(x + ox, y + h * 2 / 5 + oy, w, h / 5, WHITE); s.fillRect(x + w * 9 / 20 + ox, y + oy, w / 10, h, WHITE);
    s.fillRect(x + ox, y + h * 9 / 20 + oy, w, h / 10, RED); s.fillRect(x + w * 19 / 40 + ox, y + oy, w / 20, h, RED);
  } else {
    s.fillRect(x + ox, y + oy, w, h, col::CARD2);
    s.setFont(&fonts::FreeSansBold9pt7b); s.setTextColor(col::DIM); s.setTextDatum(middle_center);
    s.drawString(cc[0] ? cc : "?", x + w / 2 + ox, y + h / 2 + oy);
  }
  s.drawRect(x + ox, y + oy, w, h, col::LINE);   // an edge, so a white stripe does not melt into a light card
}
