// GPU: load, memory, power, heat, and its last minute
#include "ui_core.h"

static const Rect GPUR = {8, 36, 196, 280}, GPUSR = {212, 36, 260, 136}, GPUHR = {212, 180, 260, 136};
static Spring sGpuX[2];   // VRAM %, power W
static uint16_t powerArc(float t, void *) { return mix(col::VIOLET, col::PINK, t); }

static void lastMinute(Spr &s, int x, int oy) {   // the last minute of GPU load, from the history behind the charts
  card(s, x, oy, GPUHR);
  text(s, x, oy, GPUHR.x + 14, GPUHR.y + 16, "last minute", &fonts::FreeSans9pt7b, col::DIM, middle_left);
  static float v[60];
  int n = 0;
  xSemaphoreTake(modelLock, portMAX_DELAY);
  for (int k = 59; k >= 0; k--) {               // one value per second: the busiest sample of that second
    uint8_t mx = 0; bool any = false;
    for (uint16_t j = 0; j < model.hLen; j++) {
      uint16_t i = (model.hHead + j) % HIST;
      uint32_t age = now - model.hAt[i];
      if (age >= (uint32_t)k * 1000 && age < (uint32_t)(k + 1) * 1000) { mx = max(mx, model.hGpu[i]); any = true; }
    }
    if (any || n) v[n++] = mx;
  }
  xSemaphoreGive(modelLock);
  if (n > 1) spark(s, x, oy, {(int16_t)(GPUHR.x + 14), (int16_t)(GPUHR.y + 32), (int16_t)(GPUHR.w - 28), (int16_t)(GPUHR.h - 44)}, v, n, col::CYAN, true, 0, 100);
}

static void draw(Spr &s, int ox, int oy, const Rect &tile, int dx) {
  int x = ox + dx;
  char b[32];
  if (visible(GPUR, tile, dx)) {
    bigRing(s, x, oy, GPUR, sG[2].x, (sT[2].x - 20) / 80, tempArc, nullptr, "GPU load");
    snprintf(b, sizeof b, "%d", (int)(sT[2].x + 0.5f));
    degText(s, x, oy, GPUR.x + GPUR.w / 2, GPUR.y + 92 + 22, b, &fonts::FreeSans9pt7b, tempColor(sT[2].x));
  }
  if (visible(GPUSR, tile, dx)) {
    card(s, x, oy, GPUSR);
    int lx = GPUSR.x + 14, w = GPUSR.w - 28;
    text(s, x, oy, lx, GPUSR.y + 18, "VRAM", &fonts::FreeSansBold9pt7b, col::DIM, middle_left);
    if (S.vt) snprintf(b, sizeof b, "%.1f / %.0f GB  %d%%", S.vu / 1024.0f, S.vt / 1024.0f, (int)(sGpuX[0].x + 0.5f));
    else snprintf(b, sizeof b, "%d%%", (int)(sGpuX[0].x + 0.5f));
    text(s, x, oy, GPUSR.x + GPUSR.w - 14, GPUSR.y + 18, b, &fonts::FreeSansBold9pt7b, col::TEXT, middle_right);
    hbar(s, x, oy, lx, GPUSR.y + 30, w, 10, sGpuX[0].x / 100, heat(sGpuX[0].x));
    text(s, x, oy, lx, GPUSR.y + 66, "Power", &fonts::FreeSansBold9pt7b, col::DIM, middle_left);
    if (M.gl) snprintf(b, sizeof b, "%d / %d W", (int)(sGpuX[1].x + 0.5f), M.gl); else snprintf(b, sizeof b, "%d W", (int)(sGpuX[1].x + 0.5f));
    text(s, x, oy, GPUSR.x + GPUSR.w - 14, GPUSR.y + 66, b, &fonts::FreeSansBold9pt7b, col::TEXT, middle_right);
    hbar(s, x, oy, lx, GPUSR.y + 78, w, 10, M.gl ? sGpuX[1].x / M.gl : 0, powerArc(M.gl ? sGpuX[1].x / M.gl : 0, nullptr));
    text(s, x, oy, lx, GPUSR.y + 114, M.gpu || M.gt ? "nvidia-smi, every second" : "no GPU seen", &fonts::Font2, col::FAINT, middle_left);
  }
  if (visible(GPUHR, tile, dx)) lastMinute(s, x, oy);
}

static void regions(Regions &out) {
  uint32_t h = mixHash((uint32_t)(sG[2].x * 2), (uint32_t)(sT[2].x * 2));
  h = mixHash(h, (uint32_t)(sGpuX[0].x * 2)); h = mixHash(h, (uint32_t)(sGpuX[1].x));
  h = mixHash(h, now / 1000); h = mixHash(h, S.vu / 100);
  out.add(GPUR, h); out.add(GPUSR, h); out.add(GPUHR, now / 1000);
}

static void animate() { sGpuX[0].step(M.vram, dt, 6); sGpuX[1].step(M.gw, dt, 6); }

static const Lead LEADS[] = {{GPUHR, SC_PROCS}, {GPUSR, SC_AI}};

const Screen gpuScreen = {   // load and heat are the Overview's springs
  .name = "gpu", .title = "GPU", .icon = "rocket",
  .draw = draw, .regions = regions, .animate = animate,
  .leads = LEADS, .nleads = 2,
};
