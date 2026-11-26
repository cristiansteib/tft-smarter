// NET: big rates and a minute of traffic
#include "ui_core.h"

static const Rect RATER = {8, 36, 464, 64}, CHARTR = {8, 106, 464, 210};

static void ratesCard(Spr &s, int ox, int oy) {
  card(s, ox, oy, RATER);
  char b[20];
  icon(s, ox, oy, RATER.x + 26, RATER.y + 32, 13, "download", col::TEAL, now);
  fmtRate(b, sizeof b, M.dn); text(s, ox, oy, RATER.x + 48, RATER.y + 32, b, &fonts::FreeSansBold18pt7b, col::TEXT, middle_left);
  icon(s, ox, oy, RATER.x + 258, RATER.y + 32, 13, "upload", col::ORANGE, now);
  fmtRate(b, sizeof b, M.up); text(s, ox, oy, RATER.x + 280, RATER.y + 32, b, &fonts::FreeSansBold18pt7b, col::TEXT, middle_left);
}

static void chartCard(Spr &s, int ox, int oy) {
  card(s, ox, oy, CHARTR);
  char b[40], r[20];
  fmtRate(r, sizeof r, (uint32_t)sNetMax.x);
  snprintf(b, sizeof b, "last %s  -  top %s", chartLabel(), r);
  text(s, ox, oy, CHARTR.x + 14, CHARTR.y + 14, b, &fonts::FreeSans9pt7b, col::DIM, middle_left);
  if (S.lat >= 0) { snprintf(b, sizeof b, "ping %d ms", S.lat); text(s, ox, oy, CHARTR.x + CHARTR.w - 14, CHARTR.y + 14, b, &fonts::FreeSans9pt7b, col::DIM, middle_right); }
  netChart(s, ox, oy, {(int16_t)(CHARTR.x + 10), (int16_t)(CHARTR.y + 30), (int16_t)(CHARTR.w - 20), (int16_t)(CHARTR.h - 40)}, chartMs());
}

static void draw(Spr &s, int ox, int oy, const Rect &tile, int dx) {
  int x = ox + dx;
  if (visible(RATER, tile, dx)) ratesCard(s, x, oy);
  if (visible(CHARTR, tile, dx)) chartCard(s, x, oy);
}

static void regions(Regions &out) {
  out.add(RATER, mixHash(M.dn / 20000, M.up / 20000) ^ (now / 220)); out.add(CHARTR, netSig(CHARTR.w));
}

static const Lead LEADS[] = {{RATER, SC_HOME}};

const Screen netScreen = {
  .name = "network", .title = "Network", .icon = "download",
  .draw = draw, .regions = regions,
  .animate = netScaleStep,   // the scale is shared with the Overview's chart, and moves whichever screen is on
  .leads = LEADS, .nleads = 1,
};
