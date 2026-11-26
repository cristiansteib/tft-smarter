// PROCESSES: the ten busiest by CPU and by memory (scrolls)
#include "ui_core.h"

Spring sProc[MAX_TOP], sMemP[MAX_TOP];
static const int PROW = 24, PCARD = 40 + MAX_TOP * PROW;

static void procList(Spr &s, int x, int oy, int y0, const char *title, const Named *list, int n, const Spring *sp, bool mem) {
  card(s, x, oy, {8, (int16_t)y0, 464, (int16_t)PCARD});
  text(s, x, oy, 22, y0 + 18, title, &fonts::FreeSansBold9pt7b, col::DIM, middle_left);
  float top = peak(list, n, mem ? 1 : 100);
  for (int i = 0; i < n; i++) {
    float f = sp[i].x / top;
    char b[16];
    if (mem) fmtMB(b, sizeof b, list[i].v); else snprintf(b, sizeof b, "%.0f%%", list[i].v);
    barRow(s, x, oy, y0 + 44 + i * PROW, list[i].name, 190, 200, f, mem ? mix(col::VIOLET, col::PINK, f) : heat(f * 100), b);
  }
}

static void draw(Spr &s, int ox, int oy, const Rect &tile, int dx) {
  Rect a = {8, 36, 464, (int16_t)PCARD}, b = {8, (int16_t)(42 + PCARD), 464, (int16_t)PCARD};
  if (visible(a, tile, dx)) procList(s, ox + dx, oy, a.y, "Busiest (CPU, % of one core)", S.top, S.ntop, sProc, false);
  if (visible(b, tile, dx)) procList(s, ox + dx, oy, b.y, "Most memory", S.mem, S.nmem, sMemP, true);
}

static void regions(Regions &out) {
  out.add(CONTENT, namedSig(namedSig(S.ntop * 31 + S.nmem, S.top, S.ntop, sProc), S.mem, S.nmem, sMemP));
}

static int height() { return 2 * PCARD + 14; }

static void animate() { stepNamed(sProc, S.top, S.ntop); stepNamed(sMemP, S.mem, S.nmem); }

const Screen procsScreen = {
  .name = "processes", .title = "Processes", .icon = "test",
  .draw = draw, .regions = regions, .animate = animate, .height = height,
};
