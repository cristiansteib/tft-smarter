// DOCKER: how many run, which are unhealthy, the biggest
#include "ui_core.h"

static Spring sDock[8];

static void summary(Spr &s, int x, int oy, const Rect &r) {
  char b[40];
  card(s, x, oy, r);
  uint16_t c = !S.docker ? col::FAINT : S.dBad ? col::CORAL : col::SKY;
  icon(s, x, oy, 56, 81, 26, "docker", c, now);
  if (!S.docker) { text(s, x, oy, 100, 81, "Docker is not running", &fonts::FreeSansBold12pt7b, col::DIM, middle_left); return; }
  snprintf(b, sizeof b, "%u / %u running", S.dUp, S.dTotal);
  text(s, x, oy, 100, 68, b, &fonts::FreeSansBold18pt7b, col::TEXT, middle_left);
  if (S.dBad) snprintf(b, sizeof b, "%u need a look", S.dBad); else strcpy(b, "all healthy");
  text(s, x, oy, 100, 102, b, &fonts::FreeSansBold9pt7b, S.dBad ? col::CORAL : col::TEAL, middle_left);
}

static void draw(Spr &s, int ox, int oy, const Rect &tile, int dx) {
  int x = ox + dx;
  Rect top = {8, 36, 464, 90};
  if (visible(top, tile, dx)) summary(s, x, oy, top);
  int y = 132;
  if (S.ndBad) {
    Rect r = {8, (int16_t)y, 464, (int16_t)(34 + 24 * S.ndBad)};
    if (visible(r, tile, dx)) {
      card(s, x, oy, r, mix(col::CARD, col::CORAL, 0.12f));
      cardTitle(s, x, oy, r, "Unhealthy, restarting or exited", col::CORAL);
      for (int i = 0; i < S.ndBad; i++) text(s, x, oy, 22, y + 40 + i * 24, S.dBadList[i], &fonts::FreeSans9pt7b, col::TEXT, middle_left);
    }
    y += r.h + 6;
  }
  Rect r = {8, (int16_t)y, 464, (int16_t)(40 + 28 * S.ndTop)};
  if (S.ndTop && visible(r, tile, dx)) {
    card(s, x, oy, r);
    cardTitle(s, x, oy, r, "Biggest");
    float mx = peak(S.dTop, S.ndTop, 1);
    for (int i = 0; i < S.ndTop; i++) {
      char b[40];
      fmtMB(b, sizeof b, S.dTop[i].v);
      barRow(s, x, oy, y + 42 + i * 28, S.dTop[i].name, 210, 180, sDock[i].x / mx, col::SKY, b);
    }
  }
}

static void regions(Regions &out) {
  uint32_t h = namedSig(mixHash(S.dUp * 256 + S.dTotal, S.dBad * 64 + S.ndBad * 8 + S.ndTop), S.dTop, S.ndTop, sDock);
  for (int i = 0; i < S.ndBad; i++) h = mixHash(h, strHash(S.dBadList[i]));
  out.add(CONTENT, h);
}

static int height() { return 100 + (S.ndBad ? 40 + 24 * S.ndBad : 0) + 46 + 28 * S.ndTop; }

static void animate() { stepNamed(sDock, S.dTop, S.ndTop); }

const Screen dockerScreen = {
  .name = "docker", .title = "Docker", .icon = "docker",
  .draw = draw, .regions = regions, .animate = animate, .height = height,
};
