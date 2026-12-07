// Pieces several screens draw the same way: lists of named values, card titles, the big ring cards.
#include "ui_core.h"

void fmtMB(char *b, size_t n, float mb) {
  if (mb >= 1000) snprintf(b, n, "%.1f GB", mb / 1000); else snprintf(b, n, "%.0f MB", mb);
}

void fmtBps(char *b, size_t n, float v) {
  if (v < 1024) snprintf(b, n, "0");
  else if (v < 1e6f) snprintf(b, n, "%.0fK", v / 1e3f);
  else if (v < 1e7f) snprintf(b, n, "%.1fM", v / 1e6f);
  else if (v < 1e9f) snprintf(b, n, "%.0fM", v / 1e6f);
  else snprintf(b, n, "%.1fG", v / 1e9f);
}

float peak(const Named *l, int n, float floor) {
  for (int i = 0; i < n; i++) floor = fmaxf(floor, l[i].v);
  return floor;
}

uint32_t namedSig(uint32_t h, const Named *l, int n, const Spring *sp, float scale) {
  for (int i = 0; i < n; i++) h = mixHash(mixHash(h, strHash(l[i].name)), (uint32_t)(sp[i].x * scale));
  return h;
}

void stepNamed(Spring *sp, const Named *l, int n) {
  for (int i = 0; i < n; i++) sp[i].step(l[i].v, dt, 6);
}

void cardTitle(Spr &s, int x, int oy, const Rect &r, const char *t, uint16_t c) {
  text(s, x, oy, r.x + 14, r.y + 16, t, &fonts::FreeSansBold9pt7b, c, middle_left);
}

void barRow(Spr &s, int x, int oy, int y, const char *name, int bx, int bw, float f, uint16_t c, const char *value) {
  text(s, x, oy, 22, y, name, &fonts::FreeSans9pt7b, col::TEXT, middle_left);
  hbar(s, x, oy, bx, y - 4, bw, 8, f, c);
  text(s, x, oy, 458, y, value, &fonts::FreeSans9pt7b, col::DIM, middle_right);
}

void bigRing(Spr &s, int x, int oy, const Rect &r, float pct, float inner, ArcColor ic, void *ctx, const char *label) {
  card(s, x, oy, r);
  int cx = r.x + r.w / 2, cy = r.y + 92;
  ring(s, x, oy, cx, cy, 68, 55, pct / 100, col::CARD2, col::CARD, heatArc, nullptr);
  ring(s, x, oy, cx, cy, 49, 43, inner, col::CARD2, col::CARD, ic, ctx, false);
  char b[24];
  snprintf(b, sizeof b, "%d%%", (int)(pct + 0.5f));
  text(s, x, oy, cx, cy - 4, b, &fonts::FreeSansBold18pt7b, col::TEXT, middle_center);
  text(s, x, oy, cx, cy + 64, label, &fonts::FreeSansBold9pt7b, col::DIM, middle_center);
}
