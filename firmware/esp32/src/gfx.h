// Drawing toolkit for the screens: colours, easing, anti-aliased rings, text helpers and the tile compositor.
//
// Everything is drawn in screen coordinates into a small sprite (a tile), offset by (ox, oy) = minus the tile's
// position, then pushed to the panel by DMA while the next tile is drawn into the other buffer. Nothing is ever
// erased on the panel itself, so nothing flickers, and anything can be drawn over anything (a notice over a gauge).
#pragma once
#include "hw.h"

using Spr = LGFX_Sprite;

struct Rect {
  int16_t x, y, w, h;
  bool hit(int px, int py) const { return px >= x && py >= y && px < x + w && py < y + h; }
  bool overlaps(const Rect &o) const { return x < o.x + o.w && o.x < x + w && y < o.y + o.h && o.y < y + h; }
  Rect unite(const Rect &o) const {
    int16_t x0 = min(x, o.x), y0 = min(y, o.y), x1 = max(x + w, o.x + o.w), y1 = max(y + h, o.y + o.h);
    return {x0, y0, (int16_t)(x1 - x0), (int16_t)(y1 - y0)};
  }
  bool empty() const { return w <= 0 || h <= 0; }
};

// ---- colours ----
constexpr uint16_t rgb(uint8_t r, uint8_t g, uint8_t b) { return (r >> 3) << 11 | (g >> 2) << 5 | (b >> 3); }
namespace col {
constexpr uint16_t BG = rgb(8, 12, 22);       // the night behind everything
constexpr uint16_t CARD = rgb(18, 25, 42);    // panels
constexpr uint16_t CARD2 = rgb(26, 35, 58);   // raised: buttons, tracks
constexpr uint16_t LINE = rgb(38, 50, 78);
constexpr uint16_t TEXT = rgb(234, 240, 248);
constexpr uint16_t DIM = rgb(138, 155, 180);
constexpr uint16_t FAINT = rgb(80, 96, 124);
constexpr uint16_t TEAL = rgb(39, 214, 180);
constexpr uint16_t CYAN = rgb(79, 230, 255);
constexpr uint16_t SKY = rgb(74, 168, 255);
constexpr uint16_t AMBER = rgb(255, 176, 32);
constexpr uint16_t ORANGE = rgb(255, 138, 61);
constexpr uint16_t CORAL = rgb(255, 85, 96);
constexpr uint16_t VIOLET = rgb(180, 140, 255);
constexpr uint16_t PINK = rgb(255, 79, 163);
constexpr uint16_t CLAUDE = rgb(217, 119, 87);   // Claude's terra cotta (#D97757)
}  // namespace col

uint16_t mix(uint16_t a, uint16_t b, float t);   // a..b, t 0..1
uint16_t heat(float pct);                        // 0..100: teal, sky, amber, coral
uint16_t tempColor(float c);                     // °C: sky up to 60, amber to 80, coral beyond

// ---- motion ----
// A critically damped spring: follows its target smoothly, never overshoots, settles in about 4/freq seconds.
struct Spring {
  float x = 0, v = 0;
  bool init = false;
  void step(float target, float dt, float freq = 9.0f) {
    if (!init) { x = target; v = 0; init = true; return; }
    float a = freq * freq * (target - x) - 2 * freq * v;
    v += a * dt; x += v * dt;
  }
  void snap(float t) { x = t; v = 0; init = true; }
};
float easeOut(float t);      // cubic
float easeInOut(float t);
float clamp01(float t);

// ---- drawing (all take the tile offset ox, oy) ----
// A 270-degree ring gauge, open at the bottom, anti-aliased, filled from the start to frac with a colour that
// follows `fill` along the arc (or one colour), round caps, a glowing head.
typedef uint16_t (*ArcColor)(float t, void *ctx);
void ring(Spr &s, int ox, int oy, int cx, int cy, float rOut, float rIn, float frac, uint16_t track, uint16_t bg,
          ArcColor fill, void *ctx, bool glowHead = true);
void text(Spr &s, int ox, int oy, int x, int y, const char *str, const lgfx::IFont *f, uint16_t c,
          textdatum_t d = top_left);
int textW(Spr &s, const char *str, const lgfx::IFont *f);
// "57°C": the fonts have no degree sign, so it is drawn (centred on x, or left-aligned at x when left)
void degText(Spr &s, int ox, int oy, int x, int y, const char *num, const lgfx::IFont *f, uint16_t c, bool left = false);
void card(Spr &s, int ox, int oy, const Rect &r, uint16_t c = col::CARD, int rad = 10);
void roundBox(Spr &s, int ox, int oy, int x, int y, int w, int h, int r, uint16_t c);   // anti-aliased corners, plain inside
void hbar(Spr &s, int ox, int oy, int x, int y, int w, int h, float frac, uint16_t c, uint16_t track = col::CARD2);
void spark(Spr &s, int ox, int oy, const Rect &r, const float *v, int n, uint16_t c, bool area, float lo, float hi);
// area charts: a vertical gradient precomputed per row (lut, byte-swapped), filled column by column into the tile
void areaLut(uint16_t *lut, int h, uint16_t c, uint16_t bg);
void areaColumn(Spr &s, int ox, int oy, int x, int yTop, int yBottom, const uint16_t *lut, int lutY);
// wraps text into lines that fit w pixels; returns the number of lines (at most maxLines; the last one gets "...")
int wrap(Spr &s, const char *str, const lgfx::IFont *f, int w, char lines[][96], int maxLines);
void fmtRate(char *b, size_t n, uint32_t bps);   // "12.4 Mb/s"

// icons.cpp: a named vector icon centred at x, y with radius r; animated ones use t (ms)
void icon(Spr &s, int ox, int oy, int x, int y, int r, const char *name, uint16_t c, uint32_t t);
// a country's flag by its code (es, ar, uy, fr, it, mx, de, nl, co, pt, jp, br, us, cl, gb), w x h at x, y
void flag(Spr &s, int ox, int oy, int x, int y, int w, int h, const char *cc);

// ---- the compositor ----
// paint(r, layers): redraw rectangle r of the screen, tile by tile, by calling every layer's draw (it draws what it
// has inside the tile; the sprite clips the rest).
typedef void (*Layer)(Spr &s, int ox, int oy, const Rect &tile, void *ctx);
void gfxBegin();
// Tile i's memory (0 or 1), lent while nothing is composited (a video plays): cap is its size in bytes.
uint8_t *gfxScratch(int i, size_t &cap);
void paint(const Rect &r, uint16_t bg, Layer *layers, void **ctx, int n);
// Screenshot: while on, paint() sends its tiles to the PC (run-length encoded, base64, 4 rows per line) instead of
// to the panel. One full-screen paint with it on is a pixel-exact picture of the screen.
extern bool shotMode;
// Brightness, 10..100 %: this shield's backlight is wired straight to power, so dimming scales the colours instead
// (useful in a dark room, or for a camera pointed at the screen).
void gfxSetBright(uint8_t pct);
uint8_t gfxBright();
void shotEnd();   // frees the screenshot buffers
