// LOCAL AI: the Ollama servers on the machine, the models they have loaded (and how much of each fits in the GPU's
// memory: what spills to the CPU is what makes a model slow), what runs now (reading a prompt, writing, and how fast),
// two minutes of speed, and the GPU's memory
#include "ui_core.h"

static const Rect NOWR = {8, 36, 464, 86};
static const int RUNS_Y = NOWR.y + NOWR.h + 6, ROW = 42;

static int runsH() { return S.naiRun ? 30 + ROW * S.naiRun : 46; }
static Rect runsR() { return {8, (int16_t)RUNS_Y, 464, (int16_t)runsH()}; }
static int lowY() { return RUNS_Y + runsH() + 6; }
static Rect speedR() { return {8, (int16_t)lowY(), 228, 108}; }
static Rect vramR() { return {244, (int16_t)lowY(), 228, 108}; }

static void fmtSecs(char *b, size_t n, int32_t s) {
  if (s < 60) snprintf(b, n, "%lds", (long)s);
  else if (s < 3600) snprintf(b, n, "%ldm", (long)(s / 60));
  else snprintf(b, n, "%ldh", (long)(s / 3600));
}

static uint16_t phaseColor() {
  if (!S.ai) return col::FAINT;
  return S.aiPh == 2 ? col::CYAN : S.aiPh == 1 || S.aiPh == 3 ? col::AMBER : S.naiRun ? col::TEAL : col::DIM;
}

// str in at most w pixels: cut, with ".." at the end, when it is wider
static const char *fit(Spr &s, const char *str, const lgfx::IFont *f, int w) {
  static char b[40];
  strlcpy(b, str, sizeof b);
  for (int n = strlen(b); n > 1 && textW(s, b, f) > w; ) { b[--n] = 0; if (n > 2) { b[n - 1] = b[n - 2] = '.'; } }
  return b;
}

static void nowCard(Spr &s, int x, int oy) {
  const Rect &r = NOWR;
  card(s, x, oy, r);
  int cy = r.y + r.h / 2, lx = r.x + 74;
  icon(s, x, oy, r.x + 38, cy, 22, "chip", phaseColor(), 0);
  char b[48];
  if (!S.ai) {
    text(s, x, oy, lx, cy - 10, "Ollama is not running", &fonts::FreeSansBold12pt7b, col::DIM, middle_left);
    text(s, x, oy, lx, cy + 16, "no server answers on this machine", &fonts::Font2, col::FAINT, middle_left);
    return;
  }
  const lgfx::IFont *big = &fonts::FreeSansBold18pt7b;
  if (S.aiPh == 2) {                                 // writing
    snprintf(b, sizeof b, "%.1f", S.aiTps);
    text(s, x, oy, lx, cy - 2, b, big, col::CYAN, baseline_left);
    text(s, x, oy, lx + textW(s, b, big) + 6, cy - 2, "tok/s", &fonts::FreeSans9pt7b, col::DIM, baseline_left);
    snprintf(b, sizeof b, "writing, %u tokens so far", S.aiGen);
    text(s, x, oy, lx, cy + 18, b, &fonts::FreeSans9pt7b, col::TEXT, middle_left);
  } else if (S.aiPh == 1) {                          // reading the prompt
    snprintf(b, sizeof b, "%u%%", S.aiProg);
    text(s, x, oy, lx, cy - 2, b, big, col::AMBER, baseline_left);
    int w = textW(s, b, big);
    text(s, x, oy, lx + w + 8, cy - 2, "reading the prompt", &fonts::FreeSans9pt7b, col::DIM, baseline_left);
    hbar(s, x, oy, lx, cy + 10, 220, 6, S.aiProg / 100.0f, col::AMBER);
    snprintf(b, sizeof b, "%.0f tok/s", S.aiPps);
    text(s, x, oy, lx, cy + 28, b, &fonts::Font2, col::DIM, middle_left);
  } else if (S.aiPh == 3) {                          // a runner starts: its model is on its way to memory
    text(s, x, oy, lx, cy - 10, "loading a model", &fonts::FreeSansBold12pt7b, col::AMBER, middle_left);
    text(s, x, oy, lx, cy + 16, "from disk into memory", &fonts::Font2, col::DIM, middle_left);
  } else {
    text(s, x, oy, lx, cy - 10, S.naiRun ? "ready" : "nothing loaded", &fonts::FreeSansBold12pt7b, S.naiRun ? col::TEAL : col::DIM, middle_left);
    if (S.aiLast > 0) snprintf(b, sizeof b, "last answer %.1f tok/s, %u tokens", S.aiLast, S.aiLastN);
    else {
      int n = 0;
      for (int i = 0; i < S.naiSrv; i++) n += S.aiSrv[i].n;
      snprintf(b, sizeof b, "%d models installed", n);
    }
    text(s, x, oy, lx, cy + 16, b, &fonts::Font2, col::DIM, middle_left);
  }
  // how busy it has been
  int rx = r.x + r.w - 14;
  snprintf(b, sizeof b, "%u", S.aiReq);
  text(s, x, oy, rx, r.y + 26, b, &fonts::FreeSansBold12pt7b, S.aiReq ? col::TEXT : col::FAINT, middle_right);
  text(s, x, oy, rx, r.y + 46, "requests, 10 min", &fonts::Font2, col::DIM, middle_right);
  if (S.aiCpu >= 5) { snprintf(b, sizeof b, "runner CPU %u%%", S.aiCpu); text(s, x, oy, rx, r.y + 66, b, &fonts::Font2, col::FAINT, middle_right); }
}

static int pill(Spr &s, int x, int oy, int px, int y, const char *t, uint16_t c) {
  int w = textW(s, t, &fonts::Font0) + 10;
  if (px + w > 362) return px;                       // no room left before "unloads in"
  roundBox(s, x, oy, px, y - 7, w, 14, 7, mix(col::CARD, c, 0.22f));
  text(s, x, oy, px + w / 2, y, t, &fonts::Font0, c, middle_center);
  return px + w + 5;
}

static void runsCard(Spr &s, int x, int oy) {
  Rect r = runsR();
  card(s, x, oy, r);
  cardTitle(s, x, oy, r, "Loaded");
  char b[40];
  if (!S.naiRun) { text(s, x, oy, 100, r.y + 16, "no model in memory", &fonts::Font2, col::FAINT, middle_left); return; }
  for (int i = 0; i < S.naiRun; i++) {
    const auto &m = S.aiRun[i];
    int y = r.y + 36 + i * ROW;
    const char *name = fit(s, m.n, &fonts::FreeSansBold9pt7b, 200);
    text(s, x, oy, 22, y, name, &fonts::FreeSansBold9pt7b, col::TEXT, middle_left);
    int px = 22 + textW(s, name, &fonts::FreeSansBold9pt7b) + 8;
    if (m.p[0]) px = pill(s, x, oy, px, y, m.p, col::SKY);
    if (m.q[0]) px = pill(s, x, oy, px, y, m.q, col::VIOLET);
    if (m.ctx) { snprintf(b, sizeof b, "%luk ctx", (unsigned long)((m.ctx + 512) / 1024)); pill(s, x, oy, px, y, b, col::DIM); }
    if (m.exp >= 0) { char t[12]; fmtSecs(t, sizeof t, m.exp); snprintf(b, sizeof b, "unloads in %s", t); }
    else strcpy(b, "stays loaded");
    text(s, x, oy, 458, y, b, &fonts::Font2, col::FAINT, middle_right);
    // how much of it sits on the GPU: the rest runs on the CPU, slowly
    float f = m.gb > 0 ? clamp01(m.vgb / m.gb) : 0;
    bool all = f > 0.97f;
    hbar(s, x, oy, 22, y + 16, 270, 7, f, all ? col::TEAL : col::VIOLET);
    if (all) snprintf(b, sizeof b, "%.1f GB, all on GPU", m.gb);
    else snprintf(b, sizeof b, "%.1f of %.1f GB on GPU", m.vgb, m.gb);
    text(s, x, oy, 458, y + 19, b, &fonts::Font2, all ? col::DIM : col::AMBER, middle_right);
  }
}

static void speedCard(Spr &s, int x, int oy) {
  Rect r = speedR();
  card(s, x, oy, r);
  cardTitle(s, x, oy, r, "tok/s, 2 min");
  static float v[60];
  int n = 0; float hi = 0;
  xSemaphoreTake(modelLock, portMAX_DELAY);
  for (int k = 0; k < model.aiHLen; k++) { v[n] = model.aiHist[(model.aiHHead + k) % 60] / 10.0f; hi = fmaxf(hi, v[n]); n++; }
  xSemaphoreGive(modelLock);
  Rect c = {(int16_t)(r.x + 12), (int16_t)(r.y + 32), (int16_t)(r.w - 24), (int16_t)(r.h - 42)};
  if (hi <= 0) { text(s, x, oy, r.x + r.w / 2, c.y + c.h / 2, "nothing written lately", &fonts::Font2, col::FAINT, middle_center); return; }
  char b[16];
  snprintf(b, sizeof b, "%.1f", hi);
  text(s, x, oy, r.x + r.w - 14, r.y + 16, b, &fonts::Font2, col::FAINT, middle_right);
  if (n > 1) spark(s, x, oy, c, v, n, col::CYAN, true, 0, fmaxf(hi * 1.15f, 1));
}

static void vramCard(Spr &s, int x, int oy) {
  Rect r = vramR();
  card(s, x, oy, r);
  cardTitle(s, x, oy, r, "VRAM");
  char b[40];
  if (S.vt) {
    snprintf(b, sizeof b, "%.1f / %.0f GB", S.vu / 1024.0f, S.vt / 1024.0f);
    text(s, x, oy, r.x + r.w - 14, r.y + 16, b, &fonts::FreeSansBold9pt7b, col::TEXT, middle_right);
    hbar(s, x, oy, r.x + 14, r.y + 32, r.w - 28, 8, (float)S.vu / S.vt, col::VIOLET);
  } else text(s, x, oy, r.x + r.w - 14, r.y + 16, "no GPU", &fonts::Font2, col::FAINT, middle_right);
  for (int i = 0; i < S.naiSrv; i++) {             // the servers: where, which version, what they have
    const auto &v = S.aiSrv[i];
    int y = r.y + 56 + i * 18;
    snprintf(b, sizeof b, "%s  %u / %.0fG", v.v, v.n, v.gb);
    int rw = textW(s, b, &fonts::Font2);
    text(s, x, oy, r.x + r.w - 14, y, b, &fonts::Font2, col::DIM, middle_right);
    text(s, x, oy, r.x + 14, y, fit(s, v.at, &fonts::Font2, r.w - 28 - rw - 8), &fonts::Font2, col::TEXT, middle_left);
  }
}

static void draw(Spr &s, int ox, int oy, const Rect &tile, int dx) {
  int x = ox + dx;
  if (visible(NOWR, tile, dx)) nowCard(s, x, oy);
  if (!S.ai) return;
  if (visible(runsR(), tile, dx)) runsCard(s, x, oy);
  if (visible(speedR(), tile, dx)) speedCard(s, x, oy);
  if (visible(vramR(), tile, dx)) vramCard(s, x, oy);
}

static void regions(Regions &out) {
  uint32_t h = mixHash(S.ai * 4 + S.aiPh, (uint32_t)(S.aiTps * 10) * 101 + S.aiProg);
  h = mixHash(h, S.aiGen * 7 + S.aiReq * 65537 + S.aiCpu / 10 * 13 + S.naiRun);
  h = mixHash(h, (uint32_t)(S.aiLast * 10) * 7919 + S.aiLastN + (uint32_t)S.aiPps);
  out.add(NOWR, h);
  if (!S.ai) return;
  uint32_t rh = S.naiRun;
  for (int i = 0; i < S.naiRun; i++) {
    const auto &m = S.aiRun[i];
    rh = mixHash(mixHash(rh, strHash(m.n)), (uint32_t)(m.gb * 10) * 1009 + (uint32_t)(m.vgb * 10) + m.ctx);
    rh = mixHash(rh, m.exp < 60 ? m.exp : m.exp < 3600 ? m.exp / 60 + 100 : m.exp / 3600 + 1000);
  }
  out.add(runsR(), rh);
  xSemaphoreTake(modelLock, portMAX_DELAY);
  uint32_t sh = mixHash(model.aiHHead, model.aiHLen);
  xSemaphoreGive(modelLock);
  out.add(speedR(), sh);
  uint32_t vh = mixHash(S.vu / 100, S.vt);
  for (int i = 0; i < S.naiSrv; i++) vh = mixHash(mixHash(vh, strHash(S.aiSrv[i].at) ^ strHash(S.aiSrv[i].v)), S.aiSrv[i].n * 1000 + (uint32_t)S.aiSrv[i].gb);
  out.add(vramR(), vh);
}

static int height() { return S.ai ? lowY() + 108 + 4 - HDR : PAGE_H; }

const Screen aiScreen = {
  .name = "ai", .title = "Local AI", .icon = "chip",
  .draw = draw, .regions = regions, .height = height,
};
