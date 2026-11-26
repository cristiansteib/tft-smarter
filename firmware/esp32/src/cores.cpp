// CORES: an equalizer of every core, and the busiest processes
#include "ui_core.h"

static const Rect CORESR = {8, 36, 464, 172}, PROCR = {8, 214, 464, 102};
static Spring sCore[MAX_CORES];

static void coresCard(Spr &s, int ox, int oy) {
  card(s, ox, oy, CORESR);
  int n = max(1, (int)M.ncores);
  char b[32];
  snprintf(b, sizeof b, "%d cores   avg %d%%", n, (int)(M.cpu + 0.5f));
  text(s, ox, oy, CORESR.x + 14, CORESR.y + 16, b, &fonts::FreeSansBold9pt7b, col::TEXT, middle_left);
  snprintf(b, sizeof b, "%d", M.ct);
  degText(s, ox, oy, CORESR.x + CORESR.w - 52, CORESR.y + 16, b, &fonts::FreeSansBold9pt7b, tempColor(M.ct), true);
  int x0 = CORESR.x + 14, bw = CORESR.w - 28, top = CORESR.y + 34, h = CORESR.h - 46;
  float gap = n > 16 ? 3 : 5, w = (bw - gap * (n - 1)) / n;
  for (int i = 0; i < n; i++) {
    float v = clamp01(sCore[i].x / 100), x = x0 + i * (w + gap);
    roundBox(s, ox, oy, x, top, w, h, (int)min(w / 2, 4.0f), col::CARD2);
    int fh = (int)(h * v);
    if (fh > 2) {
      s.fillGradientRect(x + ox, top + h - fh + oy, w, fh, heat(sCore[i].x), mix(heat(sCore[i].x), col::BG, 0.55f), lgfx::VLINEAR);
      s.fillSmoothRoundRect(x + ox, top + h - fh + oy, w, min(fh, 4), 2, mix(heat(sCore[i].x), col::TEXT, 0.5f));
    }
  }
}
static uint32_t coresSig() { uint32_t h = M.ncores; for (int i = 0; i < M.ncores; i++) h = mixHash(h, (uint32_t)(sCore[i].x * 2)); return mixHash(h, M.ct); }

static void procCard(Spr &s, int ox, int oy) {
  card(s, ox, oy, PROCR);
  text(s, ox, oy, PROCR.x + 14, PROCR.y + 14, "Busiest", &fonts::FreeSansBold9pt7b, col::DIM, middle_left);
  float top = peak(S.top, S.ntop, 100);
  for (int i = 0; i < min((int)S.ntop, 4); i++) {
    char b[12]; snprintf(b, sizeof b, "%.0f%%", S.top[i].v);
    float f = sProc[i].x / top;
    barRow(s, ox, oy, PROCR.y + 34 + i * 18, S.top[i].name, PROCR.x + 150, 230, f, heat(f * 100), b);
  }
}

static void draw(Spr &s, int ox, int oy, const Rect &tile, int dx) {
  int x = ox + dx;
  if (visible(CORESR, tile, dx)) coresCard(s, x, oy);
  if (visible(PROCR, tile, dx)) procCard(s, x, oy);
}

static void regions(Regions &out) { out.add(CORESR, coresSig()); out.add(PROCR, namedSig(S.ntop, S.top, S.ntop, sProc)); }

static void animate() { for (int i = 0; i < M.ncores; i++) sCore[i].step(M.cores[i], dt, 12); }

static const Lead LEADS[] = {{PROCR, SC_PROCS}};

const Screen coresScreen = {
  .name = "cores", .title = "CPU cores", .icon = "build",
  .draw = draw, .regions = regions, .animate = animate,
  .leads = LEADS, .nleads = 1,
};
