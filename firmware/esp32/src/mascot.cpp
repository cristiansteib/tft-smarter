#include "mascot.h"
#include "ui_core.h"

// The grid, from the mascot itself (16 units wide): body columns 2..14, rows 0..8; eyes in columns 4 and 11, rows
// 2..4; arms at the sides, rows 4..6; legs in columns 3, 5, 10 and 12, rows 8..10.
static const int EYE_COL[2] = {4, 11}, LEG_COL[4] = {3, 5, 10, 12};
static const uint16_t SWEAT = rgb(120, 190, 255), STEAM = rgb(190, 200, 215);

struct Pen {   // draws in grid units, from the creature's top left
  Spr &s; int x0, y0, u;
  void box(float gx, float gy, float gw, float gh, uint16_t c) const {
    int x = x0 + (int)lroundf(gx * u), y = y0 + (int)lroundf(gy * u);
    int w = max(1, (int)lroundf(gw * u)), h = max(1, (int)lroundf(gh * u));
    s.fillRect(x, y, w, h, c);
  }
};

static float wave(float ms, float period) { return sinf(ms * 6.2831853f / period); }
static float frac(float v) { return v - floorf(v); }

// one eye (side 0 left, 1 right: the brows mirror)
static void eye(const Pen &p, int side, float look, Mood mood, bool blink, uint16_t c) {
  float x = EYE_COL[side] + look, y = 2;
  switch (mood) {
    case Mood::Sleepy:                         // shut
      p.box(x - 0.25f, y + 1.3f, 1.5f, 0.34f, c);
      return;
    case Mood::Happy:                          // smiling: an arch
      p.box(x - 0.25f, y + 0.6f, 1.5f, 0.4f, c);
      p.box(x - 0.25f, y + 0.6f, 0.4f, 0.9f, c);
      p.box(x + 0.85f, y + 0.6f, 0.4f, 0.9f, c);
      return;
    default: break;
  }
  if (blink) { p.box(x - 0.2f, y + 1.2f, 1.4f, 0.34f, c); return; }
  if (mood == Mood::Waiting) {                 // looking up at its raised hand
    p.box(x + 0.25f, y - 0.3f, 1, 1.6f, c);
    return;
  }
  if (mood == Mood::Worried) {                 // lower, with brows rising to the middle
    p.box(x, y + 0.6f, 1, 1.4f, c);
    p.box(x + (side ? 0.5f : -0.3f), y - 0.15f, 0.8f, 0.3f, c);
    p.box(x + (side ? -0.3f : 0.5f), y - 0.45f, 0.8f, 0.3f, c);
    return;
  }
  if (mood == Mood::Angry) {                   // brows falling to the middle, cutting into the eye
    p.box(x, y + 0.5f, 1, 1.5f, c);
    p.box(x + (side ? 0.5f : -0.3f), y - 0.4f, 0.8f, 0.3f, c);
    p.box(x + (side ? -0.3f : 0.5f), y - 0.05f, 0.8f, 0.45f, c);
    return;
  }
  p.box(x, y, 1, 2, c);                        // as on the logo
}

static void mouth(const Pen &p, Mood mood, uint16_t c, uint32_t t) {
  const float m = 7.5f, y = 5.6f;               // between the eyes, under them
  switch (mood) {
    case Mood::Happy:
      p.box(m - 1.3f, y, 0.4f, 0.4f, c); p.box(m - 0.9f, y + 0.4f, 1.8f, 0.4f, c); p.box(m + 0.9f, y, 0.4f, 0.4f, c);
      break;
    case Mood::Worried:
      p.box(m - 1.1f, y + 0.5f, 0.4f, 0.4f, c); p.box(m - 0.7f, y + 0.1f, 1.4f, 0.4f, c); p.box(m + 0.7f, y + 0.5f, 0.4f, 0.4f, c);
      break;
    case Mood::Angry:                           // gritted: a line that trembles
      p.box(m - 1.2f + ((t / 60) % 2) * 0.1f, y + 0.3f, 2.4f, 0.35f, c);
      break;
    case Mood::Waiting:                         // a small "o": asking
      p.box(m - 0.4f, y + 0.1f, 0.8f, 0.8f, c);
      break;
    case Mood::Sleepy:                          // a small breath
      if (wave(t, 2600) > 0.3f) p.box(m - 0.25f, y + 0.2f, 0.5f, 0.5f, c);
      break;
    default: break;
  }
}

void mascot(Spr &s, int ox, int oy, int cx, int feet, int u, uint16_t color, Mood mood, uint32_t seed) {
  float t = (float)(now + seed * 7919 % 100000);
  int dx = 0, dy = 0;                           // the whole body's motion, in pixels
  float lift = 0;                               // a hop, in units
  float armL = 4, armR = 4;                     // the arms' top rows
  bool walk = false;
  uint16_t body = color;
  switch (mood) {
    case Mood::Sleepy:
      dy = (int)lroundf((wave(t, 3200) * 0.5f + 0.5f) * max(1, u / 3));   // slow, deep breaths
      body = mix(col::CARD, color, 0.7f);
      armL = armR = 4.6f;
      break;
    case Mood::Happy: {
      float h = frac(t / 2600.0f);              // a hop every 2.6 s
      if (h < 0.18f) lift = sinf(h / 0.18f * 3.14159f) * 1.4f;
      armL = 4 - (wave(t, 500) > 0 ? 0.8f : 0);   // waving, one arm then the other
      armR = 4 - (wave(t, 500) > 0 ? 0 : 0.8f);
      walk = lift == 0;
      break;
    }
    case Mood::Focused:
      dy = wave(t, 900) > 0.6f ? 1 : 0;
      walk = true;
      break;
    case Mood::Idle:                            // standing, awake, breathing
      dy = wave(t, 2400) > 0.5f ? 1 : 0;
      break;
    case Mood::Waiting:                         // a hand up, waving: over here
      armR = wave(t, 420) > 0 ? -1.2f : -0.4f;   // above its head
      dy = wave(t, 1200) > 0.6f ? 1 : 0;
      break;
    case Mood::Worried:
      dy = (int)lroundf(wave(t, 1800) * 0.5f + 0.5f);
      armL = armR = 5;                          // arms hanging
      break;
    case Mood::Angry:
      dx = ((int)(t / 45) % 2 ? 1 : -1) * max(1, u / 4);   // shaking
      body = mix(color, col::CORAL, 0.35f + 0.25f * (wave(t, 700) * 0.5f + 0.5f));   // flushed
      armL = armR = 3.4f;                       // arms up, fists
      walk = true;
      break;
  }
  int x0 = cx - 8 * u + dx, y0 = feet - 10 * u - (int)lroundf(lift * u) + dy;
  Pen p{s, x0 + ox, y0 + oy, u};

  // its shadow on the floor: smaller while it is up in the air
  float sh = 1 - lift * 0.3f;
  s.fillEllipse(cx + ox, feet + oy + max(1, u / 3), (int)(6 * u * sh), max(1, u / 3), mix(col::CARD, col::BG, 0.7f));

  // legs: walking in place, one pair up while the other is down
  int step = walk ? ((int)(t / 170) % 2) : -1;
  for (int i = 0; i < 4; i++) {
    float up = (step >= 0 && (i % 2) == step) ? 0.5f : 0;
    p.box(LEG_COL[i], 8, 1, 2 - up, body);
  }
  p.box(2, 0, 12, 8, body);                     // body
  p.box(0, armL, 2, 2, body);                   // arms
  p.box(14, armR, 2, 2, body);

  // eyes: blinking now and then (sometimes twice), glancing around
  float bl = frac((t + seed * 131) / 4100.0f) * 4100;
  bool blink = bl < 120 || (seed % 3 == 0 && bl > 260 && bl < 360);
  float g = wave(t + seed * 53, 5300) + 0.4f * wave(t, 2300);
  float look = g > 0.7f ? 0.34f : g < -0.7f ? -0.34f : 0;
  if (mood == Mood::Angry || mood == Mood::Waiting) look = 0;
  uint16_t ec = col::BG;
  for (int side = 0; side < 2; side++) eye(p, side, look, mood, blink, ec);
  if (u >= 4) mouth(p, mood, ec, (uint32_t)t);

  // what floats around it
  switch (mood) {
    case Mood::Sleepy:
      for (int k = 0; k < 2; k++) {             // z's drifting up and fading
        float z = frac(t / 2400.0f + k * 0.5f);
        text(s, ox, oy, x0 + 15 * u + (int)(z * 2 * u), y0 - (int)(z * 3 * u), "z",
             u >= 4 ? (const lgfx::IFont *)&fonts::FreeSansBold9pt7b : &fonts::Font2, mix(col::DIM, col::CARD, z), middle_center);
      }
      break;
    case Mood::Worried: {                       // a drop of sweat running down its side
      float d = frac(t / 1400.0f);
      p.box(14.6f, 0.5f + d * 3, 0.6f, 0.9f, mix(SWEAT, col::CARD, d * 0.8f));
      break;
    }
    case Mood::Angry:
      for (int k = 0; k < 2; k++) {             // steam from the top corners
        float q = frac(t / 900.0f + k * 0.5f);
        float sz = 0.5f + q * 0.6f;
        uint16_t c = mix(STEAM, col::CARD, q);
        p.box(2.5f - q * 1.5f, -0.6f - q * 2.2f, sz, sz, c);
        p.box(12.5f + q * 1.5f, -0.6f - q * 2.2f, sz, sz, c);
      }
      break;
    default: break;
  }
}
