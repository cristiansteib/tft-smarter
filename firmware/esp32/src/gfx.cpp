#include "gfx.h"
#include <math.h>

#define TW 240
#define TH 48   // two tiles of 240x48 (46 KB): the heap has to leave WiFi room too

#include "link.h"
#include <mbedtls/base64.h>
static Spr tiles[2] = {Spr(&lcd), Spr(&lcd)};
bool shotMode;
static uint8_t bright = 100;
static uint16_t dimR[32], dimG[64], dimB[32];   // each channel's value at the current brightness, already shifted in place
void gfxSetBright(uint8_t pct) {
  pct = constrain(pct, 10, 100);
  for (int i = 0; i < 32; i++) { dimR[i] = (i * pct / 100) << 11; dimB[i] = i * pct / 100; }
  for (int i = 0; i < 64; i++) dimG[i] = (i * pct / 100) << 5;
  bright = pct;
}
uint8_t gfxBright() { return bright; }
static void dimTile(Spr &s, int w, int h) {
  uint16_t *buf = (uint16_t *)s.getBuffer();
  int W = s.width();
  for (int y = 0; y < h; y++) {
    uint16_t *p = buf + y * W;
    for (int x = 0; x < w; x++) {
      uint16_t c = __builtin_bswap16(p[x]);
      p[x] = __builtin_bswap16(dimR[c >> 11] | dimG[(c >> 5) & 63] | dimB[c & 31]);
    }
  }
}
static void *shotBufs[2];
void shotEnd() { free(shotBufs[0]); free(shotBufs[1]); shotBufs[0] = shotBufs[1] = nullptr; }

// one tile, 4 rows at a time: runs of (count, colour high byte, colour low byte), base64, in a JSON line
static void shotTile(Spr &s, int tx, int ty, int w, int h) {
  const uint16_t *buf = (const uint16_t *)s.getBuffer();
  int W = s.width();
  const int ROWS = 1;   // one row per line (~1 KB of buffers): the heap may not have more in one piece
  const size_t LINE = 240 * ROWS * 4 + 128;         // the buffers live only while a screenshot is taken (shotEnd frees them)
  if (!shotBufs[0]) { shotBufs[0] = malloc(240 * ROWS * 3); shotBufs[1] = malloc(LINE); }
  uint8_t *rle = (uint8_t *)shotBufs[0]; char *line = (char *)shotBufs[1];
  if (!rle || !line) {
    Serial.printf("SHOT no memory: largest free block %u\n", (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));
    return;
  }
  for (int r0 = 0; r0 < h; r0 += ROWS) {
    int rows = min(ROWS, h - r0), n = 0;
    for (int y = r0; y < r0 + rows; y++) {
      const uint16_t *p = buf + y * W;
      for (int x = 0; x < w;) {
        uint16_t c = p[x]; int k = 1;
        while (x + k < w && p[x + k] == c && k < 255) k++;
        rle[n++] = k; rle[n++] = c & 0xFF; rle[n++] = c >> 8;   // the sprite keeps colours byte-swapped: this is big-endian RGB565
        x += k;
      }
    }
    int head = snprintf(line, LINE, "{\"t\":\"shot\",\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d,\"d\":\"", tx, ty + r0, w, rows);
    size_t out = 0;
    mbedtls_base64_encode((unsigned char *)line + head, LINE - head - 4, &out, rle, n);
    strcpy(line + head + out, "\"}");
    linkSendBlocking(line);
  }
}
static uint8_t cur;

uint8_t *gfxScratch(int i, size_t &cap) {
  lcd.waitDMA();
  cap = TW * TH * 2;
  return (uint8_t *)tiles[i & 1].getBuffer();
}

void gfxBegin() {
  for (auto &t : tiles) { t.setColorDepth(16); t.createSprite(TW, TH); }
}

void paint(const Rect &r, uint16_t bg, Layer *layers, void **ctx, int n) {
  if (r.empty()) return;
  Rect c = r;
  if (c.x < 0) { c.w += c.x; c.x = 0; }
  if (c.y < 0) { c.h += c.y; c.y = 0; }
  if (c.x + c.w > lcd.width()) c.w = lcd.width() - c.x;
  if (c.y + c.h > lcd.height()) c.h = lcd.height() - c.y;
  if (c.empty()) return;
  lcd.startWrite();
  lcd.setClipRect(c.x, c.y, c.w, c.h);
  for (int ty = c.y; ty < c.y + c.h; ty += TH) {
    for (int tx = c.x; tx < c.x + c.w; tx += TW) {
      Spr &s = tiles[cur ^= 1];
      Rect tile = {(int16_t)tx, (int16_t)ty, (int16_t)min(TW, c.x + c.w - tx), (int16_t)min(TH, c.y + c.h - ty)};
      s.setClipRect(0, 0, tile.w, tile.h);   // primitives clip here; ring() and text() check it themselves
      s.fillRect(0, 0, tile.w, tile.h, bg);
      for (int i = 0; i < n; i++) layers[i](s, -tx, -ty, tile, ctx[i]);
      if (bright < 100) dimTile(s, tile.w, tile.h);
      lcd.waitDMA();                       // the other buffer may still be on its way out
      if (shotMode) shotTile(s, tx, ty, tile.w, tile.h);
      else lcd.pushImageDMA(tx, ty, TW, TH, (const lgfx::swap565_t *)s.getBuffer());   // clipped to r by the clip rect
    }
  }
  lcd.waitDMA();
  lcd.clearClipRect();
  lcd.endWrite();
}

// ---- colours ----
uint16_t mix(uint16_t a, uint16_t b, float t) {
  t = clamp01(t);
  int ar = a >> 11, ag = (a >> 5) & 63, ab = a & 31, br = b >> 11, bg = (b >> 5) & 63, bb = b & 31;
  return (uint16_t)(ar + (br - ar) * t + 0.5f) << 11 | (uint16_t)(ag + (bg - ag) * t + 0.5f) << 5 | (uint16_t)(ab + (bb - ab) * t + 0.5f);
}
uint16_t heat(float p) {
  if (p < 45) return mix(col::TEAL, col::SKY, p / 45);
  if (p < 70) return mix(col::SKY, col::AMBER, (p - 45) / 25);
  return mix(col::AMBER, col::CORAL, (p - 70) / 22);
}
uint16_t tempColor(float c) {
  if (c < 60) return mix(col::SKY, col::TEAL, (c - 30) / 30);
  if (c < 80) return mix(col::AMBER, col::ORANGE, (c - 60) / 20);
  return col::CORAL;
}

float clamp01(float t) { return t < 0 ? 0 : t > 1 ? 1 : t; }
float easeOut(float t) { t = clamp01(t); float u = 1 - t; return 1 - u * u * u; }
float easeInOut(float t) { t = clamp01(t); return t < 0.5f ? 4 * t * t * t : 1 - powf(-2 * t + 2, 3) / 2; }

// ---- ring ----

// Angle and distance of every pixel offset in one quadrant, computed once: the rings then need no atan2, no square
// root and no division per pixel (the ESP32's FPU has none of the three in hardware).
#define RL 72
// one octant (x >= y) is enough: the other one mirrors it across the diagonal
static uint16_t *angL, *distL;   // atan2(y, x) 0..16384 = 0..90 degrees; sqrt(x*x + y*y) * 64
static inline int oct(int x, int y) { return x * (x + 1) / 2 + y; }   // x >= y
static void ringTables() {
  if (angL) return;
  angL = (uint16_t *)malloc(sizeof(uint16_t) * oct(RL, 0));
  distL = (uint16_t *)malloc(sizeof(uint16_t) * oct(RL, 0));
  for (int x = 0; x < RL; x++)
    for (int y = 0; y <= x; y++) {
      angL[oct(x, y)] = (uint16_t)(atan2f(y, x) * (16384 / 1.57079633f) + 0.5f);
      distL[oct(x, y)] = (uint16_t)(sqrtf(x * x + y * y) * 64 + 0.5f);
    }
}

void ring(Spr &s, int ox, int oy, int cx, int cy, float rOut, float rIn, float frac, uint16_t track, uint16_t bg,
          ArcColor fill, void *ctx, bool glowHead) {
  const float START = 135.0f, SWEEP = 270.0f, DEG = 57.2957795f;
  ringTables();
  frac = clamp01(frac);
  int W = s.width(), H, CW;
  {
    int32_t clx, cly, clw, clh;
    s.getClipRect(&clx, &cly, &clw, &clh);
    H = cly + clh; CW = clx + clw;                       // only the clipped part of the tile is drawn
  }
  uint16_t *buf = (uint16_t *)s.getBuffer();
  int x0 = cx + ox, y0 = cy + oy;                       // the centre in tile coordinates
  int ro = min((int)ceilf(rOut) + 1, RL - 1);
  if (y0 + ro < 0 || y0 - ro >= H || x0 + ro < 0 || x0 - ro >= CW) return;   // nothing of it in this tile
  {
    static uint16_t lut[129];                           // the colours along the arc: rebuilt only when the arc changes
    static ArcColor lutFill; static void *lutCtx; static uint32_t lutAt;
    if (lutFill != fill || lutCtx != ctx || millis() - lutAt > 200) {
      for (int i = 0; i <= 128; i++) lut[i] = __builtin_bswap16(fill(i / 128.0f, ctx));
      lutFill = fill; lutCtx = ctx; lutAt = millis();
    }
    // all in units of 1/64 px (distance) and 65536 per turn (angle)
    const int32_t dIn = (int32_t)((rIn - 0.5f) * 64), dIn1 = dIn + 64, dOut = (int32_t)((rOut + 0.5f) * 64), dOut1 = dOut - 64;
    const uint32_t START_U = 135 * 65536 / 360, SWEEP_U = 270 * 65536 / 360;
    const uint32_t fracU = (uint32_t)(frac * SWEEP_U);
    const float rmid = (rOut + rIn) / 2;
    const float unitsPerPx = SWEEP_U / (SWEEP / DEG * rmid);   // angle units for one pixel along the arc
    const uint16_t trackS = __builtin_bswap16(track);
    const float rO = rOut + 0.5f, rI = rIn - 0.5f;
    for (int py = max(0, y0 - ro); py < min(H, y0 + ro + 1); py++) {
      int dy = py - y0, ay = dy < 0 ? -dy : dy;
      float dy2 = (float)dy * dy;
      if (dy2 >= rO * rO) continue;
      int xo = (int)sqrtf(rO * rO - dy2) + 1;                       // this row's span of the outer circle
      int xi = dy2 < rI * rI ? (int)sqrtf(rI * rI - dy2) - 1 : -1;  // and of the hole
      // the band's pixels: [-xo, -xi] and [xi, xo] (one run [-xo, xo] where the row misses the hole)
      int runs[2][2] = {{-xo, xi >= 0 ? -xi : xo}, {xi >= 0 ? xi : 1, xi >= 0 ? xo : 0}};
      for (int k = 0; k < 2; k++)
      for (int px = max(0, x0 + runs[k][0]); px <= min(CW - 1, x0 + runs[k][1]); px++) {
        int dx = px - x0, ax = dx < 0 ? -dx : dx;
        int32_t d = ax >= ay ? distL[oct(ax, ay)] : distL[oct(ay, ax)];
        if (d <= dIn || d >= dOut) continue;
        uint32_t q = ax >= ay ? angL[oct(ax, ay)] : 16384 - angL[oct(ay, ax)], th;
        if (dx >= 0) th = dy >= 0 ? q : 65536 - q;
        else th = dy >= 0 ? 32768 - q : 32768 + q;
        uint32_t rel = (th - START_U) & 0xFFFF;               // along the arc from its start
        if (rel > SWEEP_U) continue;                          // the open bottom
        uint16_t cs;                                          // the colour, byte-swapped as the sprite keeps it
        if (rel + unitsPerPx <= fracU) cs = lut[rel * 128 / SWEEP_U];
        else if (rel >= fracU) cs = trackS;
        else cs = __builtin_bswap16(mix(track, __builtin_bswap16(lut[rel * 128 / SWEEP_U]), (fracU - rel) / unitsPerPx));   // the head's soft edge
        if (d < dIn1 || d > dOut1) {                          // an edge pixel: blend with the background
          float cov = d < dIn1 ? (d - dIn) / 64.0f : (dOut - d) / 64.0f;
          cs = __builtin_bswap16(mix(bg, __builtin_bswap16(cs), cov));
        }
        buf[py * W + px] = cs;
      }
    }
  }
caps:
  // round caps: the track's two ends, the fill's start and its head
  const float rmidC = (rOut + rIn) / 2;
  float half = (rOut - rIn) / 2;
  auto at = [&](float t, float &x, float &y) {
    float a = (START + t * SWEEP) / DEG;
    x = cx + cosf(a) * rmidC; y = cy + sinf(a) * rmidC;
  };
  float x, y;
  at(1, x, y); s.fillSmoothCircle(x + ox, y + oy, half, track);
  at(0, x, y); s.fillSmoothCircle(x + ox, y + oy, half, frac > 0.002f ? fill(0, ctx) : track);
  if (frac > 0.002f) {
    at(frac, x, y);
    uint16_t hc = fill(frac, ctx);
    s.fillSmoothCircle(x + ox, y + oy, half, hc);
    if (glowHead) s.fillSmoothCircle(x + ox, y + oy, half * 0.55f, mix(hc, col::TEXT, 0.65f));
  }
}

// ---- text ----
void text(Spr &s, int ox, int oy, int x, int y, const char *str, const lgfx::IFont *f, uint16_t c, textdatum_t d) {
  s.setFont(f);
  int32_t clx, cly, clw, clh, fh = s.fontHeight();
  s.getClipRect(&clx, &cly, &clw, &clh);
  int yy = y + oy;
  if (yy + fh < cly || yy - fh > cly + clh) return;   // nowhere near the tile
  s.setTextColor(c); s.setTextDatum(d);
  s.drawString(str, x + ox, yy);
}
int textW(Spr &s, const char *str, const lgfx::IFont *f) { s.setFont(f); return s.textWidth(str); }

void degText(Spr &s, int ox, int oy, int x, int y, const char *num, const lgfx::IFont *f, uint16_t c, bool left) {
  s.setFont(f);
  int h = s.fontHeight(), wn = s.textWidth(num), wc = s.textWidth("C"), r = max(2, h / 9), gap = r * 2 + 3;
  int x0 = left ? x : x - (wn + gap + wc) / 2;
  text(s, ox, oy, x0, y, num, f, c, middle_left);
  s.drawCircle(x0 + wn + r + 1 + ox, y - h / 4 + oy, r, c);
  text(s, ox, oy, x0 + wn + gap, y, "C", f, c, middle_left);
}

// A rounded rectangle whose inside is plain fills: only the four corners are anti-aliased (LovyanGFX's
// fillSmoothRoundRect does the anti-aliasing maths for every pixel of the rectangle).
void roundBox(Spr &s, int ox, int oy, int x, int y, int w, int h, int r, uint16_t c) {
  r = min(r, min(w, h) / 2);
  if (r < 2) { s.fillRect(x + ox, y + oy, w, h, c); return; }
  s.fillRect(x + r + ox, y + oy, w - 2 * r, h, c);
  s.fillRect(x + ox, y + r + oy, r, h - 2 * r, c);
  s.fillRect(x + w - r + ox, y + r + oy, r, h - 2 * r, c);
  s.fillSmoothCircle(x + r + ox, y + r + oy, r, c);
  s.fillSmoothCircle(x + w - r - 1 + ox, y + r + oy, r, c);
  s.fillSmoothCircle(x + r + ox, y + h - r - 1 + oy, r, c);
  s.fillSmoothCircle(x + w - r - 1 + ox, y + h - r - 1 + oy, r, c);
}

void card(Spr &s, int ox, int oy, const Rect &r, uint16_t c, int rad) { roundBox(s, ox, oy, r.x, r.y, r.w, r.h, rad, c); }

void hbar(Spr &s, int ox, int oy, int x, int y, int w, int h, float frac, uint16_t c, uint16_t track) {
  int rad = h / 2;
  roundBox(s, ox, oy, x, y, w, h, rad, track);
  int fw = (int)(w * clamp01(frac) + 0.5f);
  if (fw >= h) roundBox(s, ox, oy, x, y, fw, h, rad, c);
  else if (fw > 0) s.fillSmoothCircle(x + ox + rad, y + oy + rad, rad * fw / (float)h + 0.5f, c);
}

void areaColumn(Spr &s, int ox, int oy, int x, int yTop, int yBottom, const uint16_t *lut, int lutY) {
  int W = s.width(), H = s.height(), px = x + ox;
  if (px < 0 || px >= W) return;
  uint16_t *buf = (uint16_t *)s.getBuffer();
  int a = max(0, yTop + oy), e = min(H, yBottom + oy);
  for (int py = a; py < e; py++) buf[py * W + px] = lut[py - oy - lutY];
}

void areaLut(uint16_t *lut, int h, uint16_t c, uint16_t bg) {
  for (int i = 0; i < h; i++) lut[i] = __builtin_bswap16(mix(mix(bg, c, 0.55f), bg, (float)i / h));
}

void spark(Spr &s, int ox, int oy, const Rect &r, const float *v, int n, uint16_t c, bool area, float lo, float hi) {
  static uint16_t lut[160];
  int lh = min((int)r.h, 160);
  if (area) areaLut(lut, lh, c, col::CARD);
  if (n < 2) return;
  if (hi - lo < 1e-6f) { hi = lo + 1; }
  float px = 0, py = 0;
  for (int i = 0; i < n; i++) {
    float x = r.x + (float)i * (r.w - 1) / (n - 1), y = r.y + r.h - 1 - (v[i] - lo) / (hi - lo) * (r.h - 1);
    if (i && area) {
      for (int xx = (int)px; xx <= (int)x; xx++) {
        float yy = py + (y - py) * (xx - px) / max(1.0f, x - px);
        areaColumn(s, ox, oy, xx, (int)yy, r.y + lh, lut, r.y);
      }
    }
    if (i) s.drawWideLine(px + ox, py + oy, x + ox, y + oy, 1.2f, c);
    px = x; py = y;
  }
  s.fillSmoothCircle(px + ox, py + oy, 3, c);
}

int wrap(Spr &s, const char *str, const lgfx::IFont *f, int w, char lines[][96], int maxLines) {
  s.setFont(f);
  int n = 0;
  const char *p = str;
  while (*p && n < maxLines) {
    while (*p == ' ') p++;
    char cur[96] = ""; int len = 0; const char *lastFit = p;
    const char *q = p;
    while (*q && *q != '\n') {
      const char *e = q; while (*e && *e != ' ' && *e != '\n') e++;   // next word [q, e)
      char tryb[96]; int tl = len + (len ? 1 : 0) + (e - q);
      if (tl >= 95) break;
      memcpy(tryb, cur, len); int k = len; if (len) tryb[k++] = ' '; memcpy(tryb + k, q, e - q); tryb[tl] = 0;
      if (s.textWidth(tryb) > w && len) break;
      memcpy(cur, tryb, tl + 1); len = tl; q = e; lastFit = q;
      while (*q == ' ') q++;
    }
    if (!len && *q && *q != '\n') { // one word wider than the line: cut it
      while (*q && *q != ' ' && *q != '\n' && len < 94) { cur[len++] = *q++; cur[len] = 0; if (s.textWidth(cur) > w) { cur[--len] = 0; q--; break; } }
      lastFit = q;
    }
    strcpy(lines[n++], cur);
    p = lastFit;
    if (*p == '\n') p++;
  }
  if (*p && n == maxLines) {   // more text than lines: end the last one with an ellipsis
    char *l = lines[n - 1]; int len = strlen(l);
    while (len > 0 && s.textWidth((String(l) + "...").c_str()) > w) l[--len] = 0;
    strcat(l, "...");
  }
  return n;
}

void fmtRate(char *b, size_t n, uint32_t bps) {
  if (bps < 1000000) snprintf(b, n, "%.0f kb/s", bps / 1e3f);
  else if (bps < 100000000) snprintf(b, n, "%.1f Mb/s", bps / 1e6f);
  else if (bps < 1000000000) snprintf(b, n, "%.0f Mb/s", bps / 1e6f);
  else snprintf(b, n, "%.2f Gb/s", bps / 1e9f);
}
