// HOME: three gauges, the network chart, an info card
#include "ui_core.h"

const int GX[3] = {82, 240, 398};
Rect gaugeRect(int i) { return {(int16_t)(GX[i] - 78), 36, 156, 156}; }
static const float VR_OUT = 41.5f, VR_IN = 38.5f;   // the GPU's VRAM ring, inside its temperature
static const Rect NETR = {8, 196, 300, 120}, INFOR = {316, 196, 156, 120};
Spring sG[3], sT[3], sVram;

static void gauge(Spr &s, int ox, int oy, int i) {
  static const char *L[3] = {"CPU", "RAM", "GPU"};
  int cx = GX[i], cy = GY;
  float v = sG[i].x;
  ring(s, ox, oy, cx, cy, 68, 55, v / 100, col::CARD2, col::BG, heatArc, nullptr);
  // inner ring: CPU and GPU temperature (20..100 C), RAM: swap
  float iv = sT[i].x;
  if (i == 1) ring(s, ox, oy, cx, cy, 49, 45, iv / 100, col::CARD, col::BG, solidArc, (void *)(uintptr_t)col::VIOLET, false);
  else ring(s, ox, oy, cx, cy, 49, 45, (iv - 20) / 80, col::CARD, col::BG, tempArc, nullptr, false);
  // GPU: the innermost ring is its memory (VRAM), in the colour the RAM gauge gives swap
  if (i == 2) ring(s, ox, oy, cx, cy, VR_OUT, VR_IN, sVram.x / 100, col::CARD, col::BG, solidArc, (void *)(uintptr_t)col::VIOLET, false);
  char b[24];
  snprintf(b, sizeof b, "%d", (int)(v + 0.5f));
  int w1 = textW(s, b, &fonts::FreeSansBold18pt7b), w2 = textW(s, "%", &fonts::FreeSansBold9pt7b);
  int x0 = cx - (w1 + 2 + w2) / 2;
  text(s, ox, oy, x0, cy + 4, b, &fonts::FreeSansBold18pt7b, col::TEXT, baseline_left);
  text(s, ox, oy, x0 + w1 + 2, cy + 4, "%", &fonts::FreeSansBold9pt7b, col::DIM, baseline_left);
  if (i == 1) {
    snprintf(b, sizeof b, "swap %d%%", (int)(iv + 0.5f));
    text(s, ox, oy, cx, cy + 20, b, &fonts::Font2, col::VIOLET, middle_center);
  } else {
    snprintf(b, sizeof b, "%d", (int)(iv + 0.5f));
    degText(s, ox, oy, cx, cy + 20, b, &fonts::FreeSans9pt7b, tempColor(iv));
  }
  if (i == 2 && M.gw) { snprintf(b, sizeof b, "%dW", M.gw); text(s, ox, oy, cx, cy + 38, b, &fonts::Font2, col::DIM, middle_center); }
  text(s, ox, oy, cx, cy + 62, L[i], &fonts::FreeSansBold9pt7b, col::DIM, middle_center);
}
static uint32_t gaugeText(int i) {   // what the middle of a gauge says: it repaints when this changes
  return mixHash((uint32_t)(sG[i].x + 0.5f), (uint32_t)(sT[i].x + 0.5f)) ^ (i == 2 ? M.gw : 0);
}
// The part of a ring that changes when its fill goes from f0 to f1: the arc between them and the head's cap
// (and its glow) at both ends. A big jump repaints the whole ring.
static Rect arcSpan(int cx, int cy, float rOut, float rIn, float f0, float f1) {
  const float DEG = 57.2957795f;
  float a0 = (135 + 270 * fminf(f0, f1)) / DEG, a1 = (135 + 270 * fmaxf(f0, f1)) / DEG;
  int ro = (int)rOut + 3;
  if (a1 - a0 > 0.9f) return {(int16_t)(cx - ro), (int16_t)(cy - ro), (int16_t)(2 * ro), (int16_t)(2 * ro)};
  float rm = (rOut + rIn) / 2, pad = (rOut - rIn) / 2 + 4 + rm * (1 - cosf((a1 - a0) / 2));
  float xa = cx + cosf(a0) * rm, ya = cy + sinf(a0) * rm, xb = cx + cosf(a1) * rm, yb = cy + sinf(a1) * rm;
  int x0 = (int)(fminf(xa, xb) - pad), y0 = (int)(fminf(ya, yb) - pad), x1 = (int)(fmaxf(xa, xb) + pad) + 1, y1 = (int)(fmaxf(ya, yb) + pad) + 1;
  return {(int16_t)x0, (int16_t)y0, (int16_t)(x1 - x0), (int16_t)(y1 - y0)};
}
static float paintedG[3] = {-1, -1, -1}, paintedT[3], paintedV; static uint32_t paintedTxt[3];

// the gauges paint themselves in pieces: only the arc that moved, and the middle when its text changes
static void paintGauges(bool fresh) {
  for (int i = 0; i < 3; i++) {
    float g = sG[i].x / 100, t = i == 1 ? sT[i].x / 100 : (sT[i].x - 20) / 80;
    uint32_t tx = gaugeText(i);
    if (fresh || paintedG[i] < 0) { repaint(gaugeRect(i)); paintedG[i] = g; paintedT[i] = t; paintedTxt[i] = tx; if (i == 2) paintedV = sVram.x / 100; continue; }
    const float PX = 1.0f / (4.712f * 61);           // one pixel of arc, as a fraction of the outer ring
    if (fabsf(g - paintedG[i]) >= PX) { repaint(arcSpan(GX[i], GY, 68, 55, clamp01(paintedG[i]), clamp01(g))); paintedG[i] = g; }
    if (fabsf(t - paintedT[i]) >= PX * 1.3f) { repaint(arcSpan(GX[i], GY, 49, 45, clamp01(paintedT[i]), clamp01(t))); paintedT[i] = t; }
    float v = sVram.x / 100;
    if (i == 2 && fabsf(v - paintedV) >= PX * 1.7f) { repaint(arcSpan(GX[i], GY, VR_OUT, VR_IN, clamp01(paintedV), clamp01(v))); paintedV = v; }
    if (tx != paintedTxt[i]) { repaint({(int16_t)(GX[i] - 44), (int16_t)(GY - 24), 88, 74}); paintedTxt[i] = tx; }
  }
}

static void netCard(Spr &s, int ox, int oy) {
  card(s, ox, oy, NETR);
  char b[20];
  icon(s, ox, oy, NETR.x + 16, NETR.y + 16, 7, "download", col::TEAL, now);
  fmtRate(b, sizeof b, M.dn); text(s, ox, oy, NETR.x + 28, NETR.y + 16, b, &fonts::FreeSansBold9pt7b, col::TEXT, middle_left);
  icon(s, ox, oy, NETR.x + 160, NETR.y + 16, 7, "upload", col::ORANGE, now);
  fmtRate(b, sizeof b, M.up); text(s, ox, oy, NETR.x + 172, NETR.y + 16, b, &fonts::FreeSansBold9pt7b, col::TEXT, middle_left);
  netChart(s, ox, oy, {(int16_t)(NETR.x + 10), (int16_t)(NETR.y + 32), (int16_t)(NETR.w - 20), (int16_t)(NETR.h - 40)}, chartMs());
  fmtRate(b, sizeof b, (uint32_t)netScale);
  text(s, ox, oy, NETR.x + NETR.w - 12, NETR.y + 36, b, &fonts::Font0, col::FAINT, top_right);
}

static Spring sIoR, sIoW, sIoB;   // the disks, smoothed: reads, writes, how busy the busiest is

static void infoCard(Spr &s, int ox, int oy) {
  card(s, ox, oy, INFOR);
  int x = INFOR.x + 12, y = INFOR.y + 13;
  char b[32];
  // disk traffic, live: reads (teal) and writes (orange), and under them how busy the busiest disk is
  fmtBps(b, sizeof b, sIoR.x);
  icon(s, ox, oy, x + 4, y, 5, "download", col::TEAL, 0);
  text(s, ox, oy, x + 12, y, b, &fonts::FreeSansBold9pt7b, col::TEXT, middle_left);
  fmtBps(b, sizeof b, sIoW.x);
  icon(s, ox, oy, x + 76, y, 5, "upload", col::ORANGE, 0);
  text(s, ox, oy, x + 84, y, b, &fonts::FreeSansBold9pt7b, col::TEXT, middle_left);
  hbar(s, ox, oy, x, y + 11, INFOR.w - 24, 5, sIoB.x / 100, heat(sIoB.x));
  y += 28;
  snprintf(b, sizeof b, "load %.2f", M.load[0]);
  text(s, ox, oy, x, y, b, &fonts::FreeSans9pt7b, col::DIM, middle_left);
  int nc = max(1, (int)M.ncores);
  hbar(s, ox, oy, x, y + 11, INFOR.w - 24, 5, M.load[0] / nc, heat(M.load[0] * 100 / nc));
  y += 28;
  if (S.docker) {
    icon(s, ox, oy, x + 8, y, 8, "docker", S.dBad ? col::CORAL : col::SKY, now);
    snprintf(b, sizeof b, "%u/%u up", S.dUp, S.dTotal);
    text(s, ox, oy, x + 24, y, b, &fonts::FreeSans9pt7b, S.dBad ? col::CORAL : col::TEXT, middle_left);
  } else text(s, ox, oy, x, y, "docker -", &fonts::FreeSans9pt7b, col::FAINT, middle_left);
  y += 28;
  if (S.claude && S.s5h >= 0) {
    icon(s, ox, oy, x + 8, y, 9, "claude", col::CLAUDE, S.busy ? now : 0);
    snprintf(b, sizeof b, "5h %d%%", S.s5h);
    text(s, ox, oy, x + 24, y, b, &fonts::FreeSans9pt7b, col::TEXT, middle_left);
    if (S.reset >= 0) { snprintf(b, sizeof b, "%d:%02d", S.reset / 60, S.reset % 60); text(s, ox, oy, INFOR.x + INFOR.w - 12, y, b, &fonts::FreeSans9pt7b, col::DIM, middle_right); }
    hbar(s, ox, oy, x, y + 11, INFOR.w - 24, 5, S.s5h / 100.0f, heat(S.s5h));
  } else text(s, ox, oy, x, y, "claude -", &fonts::FreeSans9pt7b, col::FAINT, middle_left);
}
static uint32_t infoSig() {
  char r[12], w[12]; fmtBps(r, sizeof r, sIoR.x); fmtBps(w, sizeof w, sIoW.x);   // what is on the card, not the number behind it
  uint32_t h = mixHash(strHash(r) ^ (strHash(w) << 1), (uint32_t)(sIoB.x + 0.5f));
  h = mixHash(h, mixHash((uint32_t)(M.load[0] * 100), S.dUp * 256 + S.dTotal + S.dBad * 65536));
  h = mixHash(h, S.s5h * 1000 + S.reset); return mixHash(h, S.busy);
}

static void draw(Spr &s, int ox, int oy, const Rect &tile, int dx) {
  int x = ox + dx;
  for (int i = 0; i < 3; i++) if (visible(gaugeRect(i), tile, dx)) gauge(s, x, oy, i);
  if (visible(NETR, tile, dx)) netCard(s, x, oy);
  if (visible(INFOR, tile, dx)) infoCard(s, x, oy);
}

static void regions(Regions &out) {   // the gauges are not regions: paintGauges
  out.add(NETR, netSig(NETR.w - 20)); out.add(INFOR, infoSig());
  if (S.claude && S.busy) out.add({(int16_t)(INFOR.x + 8), (int16_t)(INFOR.y + 84), 26, 26}, now / 66);   // the busy robot's icon
}

static void animate() {
  float temps[3] = {(float)M.ct, (float)M.swap, (float)M.gt};
  float vals[3] = {M.cpu, M.ram, (float)M.gpu};
  for (int i = 0; i < 3; i++) { sG[i].step(vals[i], dt, 7); sT[i].step(temps[i], dt, 5); }
  sVram.step(M.vram, dt, 5);
  sIoR.step(M.dr, dt, 4); sIoW.step(M.dw, dt, 4); sIoB.step(M.db, dt, 4);
}

static void enter(int) { for (auto &g : paintedG) g = -1; }

static const Lead LEADS[] = {
  {{4, 36, 156, 156}, SC_CORES}, {{162, 36, 156, 156}, SC_MEM}, {{320, 36, 156, 156}, SC_GPU},
  {NETR, SC_NET},
  {{316, 196, 156, 30}, SC_INSIGHT}, {{316, 226, 156, 28}, SC_DISK}, {{316, 254, 156, 28}, SC_DOCKER}, {{316, 282, 156, 34}, SC_CLAUDE},
};

const Screen homeScreen = {
  .name = "home", .title = "Overview", .icon = "pulse",
  .draw = draw, .regions = regions, .animate = animate, .enter = enter, .paintParts = paintGauges,
  .leads = LEADS, .nleads = sizeof LEADS / sizeof *LEADS,
};
