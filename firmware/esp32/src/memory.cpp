// MEMORY: RAM and swap, and who uses it
#include "ui_core.h"

static const Rect MEMR = {8, 36, 196, 280}, MEMLR = {212, 36, 260, 280};

static void draw(Spr &s, int ox, int oy, const Rect &tile, int dx) {
  int x = ox + dx;
  if (visible(MEMR, tile, dx)) {
    bigRing(s, x, oy, MEMR, sG[1].x, sT[1].x / 100, solidArc, (void *)(uintptr_t)col::VIOLET, "RAM");
    char b[24];
    snprintf(b, sizeof b, "swap %d%%", (int)(sT[1].x + 0.5f));
    text(s, x, oy, MEMR.x + MEMR.w / 2, MEMR.y + 92 + 22, b, &fonts::Font2, col::VIOLET, middle_center);
    text(s, x, oy, MEMR.x + 16, MEMR.y + 214, "outer: memory in use", &fonts::Font2, col::FAINT, middle_left);
    text(s, x, oy, MEMR.x + 16, MEMR.y + 232, "inner: swap", &fonts::Font2, col::FAINT, middle_left);
  }
  if (visible(MEMLR, tile, dx)) {
    card(s, x, oy, MEMLR);
    cardTitle(s, x, oy, MEMLR, "Most memory");
    float top = peak(S.mem, S.nmem, 1);
    for (int i = 0; i < S.nmem; i++) {
      int y = MEMLR.y + 44 + i * 38;
      text(s, x, oy, MEMLR.x + 14, y, S.mem[i].name, &fonts::FreeSans9pt7b, col::TEXT, middle_left);
      char b[16];
      fmtMB(b, sizeof b, S.mem[i].v);
      text(s, x, oy, MEMLR.x + MEMLR.w - 14, y, b, &fonts::FreeSansBold9pt7b, col::DIM, middle_right);
      hbar(s, x, oy, MEMLR.x + 14, y + 11, MEMLR.w - 28, 6, sMemP[i].x / top, mix(col::VIOLET, col::PINK, sMemP[i].x / top));
    }
  }
}

static void regions(Regions &out) {
  uint32_t h = namedSig(mixHash((uint32_t)(sG[1].x * 2), (uint32_t)(sT[1].x * 2)), S.mem, S.nmem, sMemP);
  out.add(MEMR, h); out.add(MEMLR, h);
}

static const Lead LEADS[] = {{MEMLR, SC_PROCS}, {MEMR, SC_DISK}};

const Screen memScreen = {   // its springs are the Overview's (RAM, swap) and the Processes' (most memory)
  .name = "memory", .title = "Memory", .icon = "lock",
  .draw = draw, .regions = regions,
  .leads = LEADS, .nleads = 2,
};
