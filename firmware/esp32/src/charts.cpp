// The network history as an area chart: download filled teal, upload an orange line (Overview and Network).
// Every sample belongs to the pixel column of its own time (now / msPerColumn): as time passes the columns step left
// one pixel at a time, each keeping the peak of its own samples, so a spike keeps its height until it scrolls off
// instead of flickering as different samples happen to land on its pixel. The scale (netScale) only grows at once;
// it comes down slowly, after the peak has been well under it for a while.
#include "ui_core.h"

float netScale = 1e6;
Spring sNetMax;
static uint32_t *chartBuf;   // the charts' working space (11 KB), taken in uiBegin while the heap is in one piece

void chartsBegin() {
  chartBuf = (uint32_t *)malloc((480 * 2 + HIST * 3) * sizeof(uint32_t));
  sNetMax.snap(1e6);
}

void netChart(Spr &s, int ox, int oy, const Rect &r, uint32_t spanMs) {
  // Each column is the average of the samples in the second that ends at its time (time / msPerColumn): a smooth line
  // that still moves exactly with the clock, one column at a time, and keeps its shape as it scrolls.
  if (!chartBuf) return;                          // allocated in uiBegin; none means no memory: no chart
  uint32_t *dn = chartBuf, *up = dn + 480, *sAt = up + 480, *sDn = sAt + HIST, *sUp = sDn + HIST;
  int w = min((int)r.w, 480);
  uint32_t msPx = max((uint32_t)1, spanMs / w), nowB = now / msPx;
  int n = 0;
  xSemaphoreTake(modelLock, portMAX_DELAY);       // the samples, oldest first
  for (uint16_t k = 0; k < model.hLen; k++) {
    uint16_t i = (model.hHead + k) % HIST;
    if (now - model.hAt[i] > spanMs + 2000) continue;
    sAt[n] = model.hAt[i]; sDn[n] = model.hDn[i]; sUp[n] = model.hUp[i]; n++;
  }
  xSemaphoreGive(modelLock);
  int first = w, lo = 0, hi = 0;
  uint64_t sumD = 0, sumU = 0;
  for (int c = 0; c < w; c++) {
    uint32_t end = (nowB - (w - 1 - c) + 1) * msPx;   // this column covers the second before `end`
    while (hi < n && (int32_t)(sAt[hi] - end) < 0) { sumD += sDn[hi]; sumU += sUp[hi]; hi++; }
    while (lo < hi && (int32_t)(end - sAt[lo]) > 1000) { sumD -= sDn[lo]; sumU -= sUp[lo]; lo++; }
    int k = hi - lo;
    dn[c] = k ? (uint32_t)(sumD / k) | 1 : 0;           // | 1: a column with samples is never empty
    up[c] = k ? (uint32_t)(sumU / k) : 0;
    if (k && first == w) first = c;
  }
  float top = fmaxf(sNetMax.x, 1e5f);
  static uint16_t lut[240];
  areaLut(lut, min((int)r.h, 240), col::TEAL, col::CARD);
  for (int k = 1; k < 4; k++) s.drawFastHLine(r.x + ox, r.y + r.h * k / 4 + oy, r.w, col::LINE);
  auto yOf = [&](uint32_t v) { return r.y + r.h - 1 - fminf(v / top, 1) * (r.h - 2); };
  int c0 = max(first, -ox - r.x - 2), c1 = min(w - 1, -ox - r.x + 242);   // only the columns in this tile
  for (int c = c0; c <= c1; c++) if (dn[c]) areaColumn(s, ox, oy, r.x + c, (int)yOf(dn[c]), r.y + r.h, lut, r.y);
  // the two lines: each column joined to the previous one by a 2 px vertical stroke, written straight into the tile
  uint16_t *buf = (uint16_t *)s.getBuffer();
  int SW = s.width();
  int32_t clx, cly, clw, clh;
  s.getClipRect(&clx, &cly, &clw, &clh);
  auto stroke = [&](int x, float ya, float yb, uint16_t cs) {
    int px = x + ox;
    if (px < clx || px >= clx + clw) return;
    int a = (int)fminf(ya, yb) + oy, b = (int)fmaxf(ya, yb) + oy + 1;
    for (int py = max(a, (int)cly); py <= min(b, (int)(cly + clh - 1)); py++) buf[py * SW + px] = cs;
  };
  const uint16_t teal = __builtin_bswap16(col::TEAL), orange = __builtin_bswap16(col::ORANGE);
  int pc = -1;
  for (int c = max(first, c0 - 1); c <= c1; c++) {
    if (!dn[c]) continue;
    float yd = yOf(dn[c]), yu = yOf(up[c]);
    float pd = pc >= 0 ? yOf(dn[pc]) : yd, pu = pc >= 0 ? yOf(up[pc]) : yu;
    stroke(r.x + c, pu, yu, orange);
    stroke(r.x + c, pd, yd, teal);
    pc = c;
  }
  if (dn[w - 1]) {
    s.fillSmoothCircle(r.x + w - 1 + ox, yOf(dn[w - 1]) + oy, 3, col::TEAL);
    s.fillSmoothCircle(r.x + w - 1 + ox, yOf(up[w - 1]) + oy, 2.5f, col::ORANGE);
  }
}

// the scale: the smallest round step above the minute's peak; up at once, down only after 5 s well below
void netScaleStep() {
  static const float steps[] = {1e5, 2.5e5, 5e5, 1e6, 2.5e6, 5e6, 1e7, 2.5e7, 5e7, 1e8, 2.5e8, 5e8, 1e9, 2.5e9, 1e10};
  static uint32_t lowSince;
  uint32_t peak = 0, span = chartMs();
  xSemaphoreTake(modelLock, portMAX_DELAY);
  for (uint16_t k = 0; k < model.hLen; k++) {
    uint16_t i = (model.hHead + k) % HIST;
    if (now - model.hAt[i] < span) peak = max(peak, max(model.hDn[i], model.hUp[i]));
  }
  xSemaphoreGive(modelLock);
  float nice = steps[14];
  for (float st : steps) if (peak * 1.1f <= st) { nice = st; break; }
  if (nice > netScale) { netScale = nice; lowSince = 0; }
  else if (nice < netScale && peak < netScale * 0.45f) {
    if (!lowSince) lowSince = now;
    else if (now - lowSince > 5000) { netScale = nice; lowSince = 0; }
  } else lowSince = 0;
  sNetMax.step(netScale, dt, sNetMax.x < netScale ? 14 : 4);   // grow fast (nothing may stick out), shrink gently
}

uint32_t netSig(int w) { return mixHash(mixHash(now / (chartMs() / w), M.at), (uint32_t)(sNetMax.x / 2000)); }
