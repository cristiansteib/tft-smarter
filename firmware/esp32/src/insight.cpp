// INSIGHT: what holds the machine back, and who is behind it. Under the Overview (swipe up on it).
// Not utilisation but waiting: the kernel says how much of the time tasks waited for the CPU, for memory and for the
// disk (pressure), and the PC reads those next to what is busy into one sentence (the banner, coloured by how bad).
// Each resource's tile shows how loaded it is now and over the last minute (the area), and under it a strip that
// lights up amber / coral in the seconds tasks waited for it. Under them the disks live: a minute of reads and
// writes, the devices, and who is doing them.
#include "ui_core.h"

static const Rect BANNER = {8, 36, 464, 40}, IOCARD = {8, 156, 464, 160};
static const Rect DOT = {14, 44, 28, 24};          // the banner's beating dot: repaints alone
static constexpr Rect tileR(int i) { return {(int16_t)(8 + i * 117), 80, 113, 72}; }   // CPU, MEM, DISK, NET: one row
static const int WX = 192, WR = 404, WW = 458;     // the who list: names from WX, reads end at WR, writes at WW
static Spring sPsi[3], sWho[6][2], sTile[3];

static uint16_t lvlColor(int l) { return l == 0 ? col::TEAL : l == 1 ? col::AMBER : col::CORAL; }
static uint16_t waitColor(float w) { return w < 1 ? col::FAINT : w < 5 ? col::DIM : w < 20 ? col::AMBER : col::CORAL; }
static uint16_t bannerBg() { return S.vl ? mix(lvlColor(S.vl), col::CARD, 0.8f) : col::CARD; }

// text cut to fit w pixels, with "..." when it did not
static void fitText(Spr &s, int x, int oy, int px, int y, const char *str, const lgfx::IFont *f, uint16_t c, int w) {
  char b[96];
  strlcpy(b, str, sizeof b);
  int n = strlen(b);
  while (n > 3 && textW(s, b, f) > w) { n--; b[n] = 0; if (n > 3) { b[n - 1] = b[n - 2] = b[n - 3] = '.'; } }
  text(s, x, oy, px, y, b, f, c, middle_left);
}

static void dot(Spr &s, int x, int oy) {
  uint16_t c = lvlColor(S.vl), bg = bannerBg();
  int cx = x + DOT.x + 14, cy = oy + BANNER.y + BANNER.h / 2;
  float breath = S.vl ? 0.5f + 0.5f * sinf(now / (S.vl > 1 ? 160.0f : 300.0f)) : 0.6f;
  s.fillSmoothCircle(cx, cy, 10, mix(c, bg, 0.85f - 0.55f * breath));
  s.fillSmoothCircle(cx, cy, 5, c);
}

static void banner(Spr &s, int x, int oy) {
  uint16_t bg = bannerBg();
  card(s, x, oy, BANNER, bg);
  dot(s, x, oy);
  const char *t = !S.io ? "Waiting for the PC" : S.vTitle[0] ? S.vTitle : "Reading the machine...";
  text(s, x, oy, 48, BANNER.y + 12, t, &fonts::FreeSansBold9pt7b, col::TEXT, middle_left);
  fitText(s, x, oy, 48, BANNER.y + 29, S.vWhy, &fonts::FreeSans9pt7b, S.vl ? mix(col::TEXT, bg, 0.25f) : col::DIM, BANNER.w - 54);
}

// a minute of one resource: how loaded (the area) and, under it, when tasks waited for it (the strip: amber / coral
// in the seconds they did). CPU and disk scale to their peak (at least 25%), so a quiet minute still has a shape.
static void history(Spr &s, int x, int oy, const Rect &r, int k, uint16_t c, float wnow) {
  float use[60]; uint8_t wait[60]; int n;
  xSemaphoreTake(modelLock, portMAX_DELAY);
  n = model.ioHLen;
  for (int j = 0; j < n; j++) { int i = (model.ioHHead + j) % 60; use[j] = model.useHist[k][i]; wait[j] = model.waitHist[k][i]; }
  xSemaphoreGive(modelLock);
  Rect cr = {r.x, r.y, r.w, (int16_t)(r.h - 6)};
  float hi = 100;
  if (k != 1) { hi = 25; for (int j = 0; j < n; j++) hi = fmaxf(hi, use[j] * 1.2f); hi = fminf(hi, 100); }
  s.drawFastHLine(x + cr.x, oy + cr.y + cr.h - 1, cr.w, col::LINE);
  if (n > 1) spark(s, x, oy, cr, use, n, c, true, 0, hi);
  int sy = r.y + r.h - 3, sw = r.w - 46;            // one cell a second, the newest at the right; its key after it
  char b[12]; snprintf(b, sizeof b, "wait %d%%", (int)(wnow + 0.5f));
  text(s, x, oy, r.x + r.w, sy + 2, b, &fonts::Font0, waitColor(wnow), middle_right);
  for (int j = 0; j < 60; j++) {
    int x0 = r.x + j * sw / 60, x1 = r.x + (j + 1) * sw / 60;
    int jj = j - (60 - n);
    uint16_t cc = jj < 0 || wait[jj] < 1 ? col::CARD2 : wait[jj] < 5 ? col::LINE : wait[jj] < 20 ? col::AMBER : col::CORAL;
    s.fillRect(x + x0, oy + sy, max(1, x1 - x0 - 1), 3, cc);
  }
}

// the network's minute: down as an area, up as a line, scaled to the busier of them
static void netHistory(Spr &s, int x, int oy, const Rect &r) {
  float dn[60], up[60]; int n = 0;
  xSemaphoreTake(modelLock, portMAX_DELAY);
  for (int j = max(0, (int)model.hLen - 600); j < model.hLen && n < 60; j += 10) {   // 10 a second: one in ten
    int i = (model.hHead + j) % HIST; dn[n] = model.hDn[i]; up[n] = model.hUp[i]; n++;
  }
  xSemaphoreGive(modelLock);
  float hi = 1e6f;                                 // 1 Mb/s at least
  for (int j = 0; j < n; j++) hi = fmaxf(hi, fmaxf(dn[j], up[j]) * 1.15f);
  s.drawFastHLine(x + r.x, oy + r.y + r.h - 1, r.w, col::LINE);
  if (n > 1) { spark(s, x, oy, r, dn, n, col::TEAL, true, 0, hi); spark(s, x, oy, r, up, n, col::ORANGE, false, 0, hi); }
}

// a tile: the name and, beside it, what explains the load (the run queue, swap, how long a disk request takes, the
// ping); how loaded it is and how long tasks wait for it (each only when it fits); a minute of it
static void tile(Spr &s, int x, int oy, int i) {
  Rect r = tileR(i);
  card(s, x, oy, r);
  static const char *L[4] = {"CPU", "MEM", "DISK", "NET"};
  static const uint16_t C[3] = {col::SKY, col::VIOLET, col::TEAL};
  int l = r.x + 9, rt = r.x + r.w - 9;
  text(s, x, oy, l, r.y + 13, L[i], &fonts::FreeSansBold9pt7b, col::DIM, middle_left);
  int lw = textW(s, L[i], &fonts::FreeSansBold9pt7b);
  char b[24], sec[16]; uint16_t sc = col::FAINT;
  if (i == 0) { snprintf(sec, sizeof sec, "load %.1f", M.load[0]); if (M.load[0] > max(1, (int)M.ncores)) sc = col::AMBER; }
  else if (i == 1) { snprintf(sec, sizeof sec, "swap %d%%", M.swap); if (M.swap > 50) sc = col::AMBER; }
  else if (i == 2) { if (S.niod) snprintf(sec, sizeof sec, "%.1f ms", S.iod[0].ms); else sec[0] = 0; if (S.niod && S.iod[0].ms > 20) sc = col::AMBER; }
  else { if (S.lat >= 0) snprintf(sec, sizeof sec, "ping %d", S.lat); else strcpy(sec, "no ping"); sc = S.lat < 0 ? col::CORAL : S.lat > 150 ? col::AMBER : col::FAINT; }
  if (sec[0] && l + lw + 6 + textW(s, sec, &fonts::Font0) <= rt) text(s, x, oy, rt, r.y + 14, sec, &fonts::Font0, sc, middle_right);
  if (i == 3) {
    fmtRate(b, sizeof b, M.dn + M.up);
    text(s, x, oy, l, r.y + 34, b, &fonts::FreeSansBold9pt7b, col::TEXT, middle_left);
    netHistory(s, x, oy, {(int16_t)l, (int16_t)(r.y + 47), (int16_t)(rt - l), 20});
    return;
  }
  snprintf(b, sizeof b, "%d%%", (int)(sTile[i].x + 0.5f));
  text(s, x, oy, l, r.y + 34, b, &fonts::FreeSansBold12pt7b, col::TEXT, middle_left);
  history(s, x, oy, {(int16_t)l, (int16_t)(r.y + 45), (int16_t)(rt - l), 23}, i, C[i], sPsi[i].x);
}

// "read 1.2M/s": a coloured key, the word, the number; drawn leftwards from x, returns where it ended
static int legend(Spr &s, int x, int oy, int rx, int y, const char *word, float v, uint16_t c) {
  char b[16], n[12];
  fmtBps(n, sizeof n, v); snprintf(b, sizeof b, "%s/s", n);
  text(s, x, oy, rx, y, b, &fonts::FreeSansBold9pt7b, col::TEXT, middle_right);
  rx -= textW(s, b, &fonts::FreeSansBold9pt7b) + 5;
  text(s, x, oy, rx, y + 1, word, &fonts::Font2, col::DIM, middle_right);
  rx -= textW(s, word, &fonts::Font2) + 6;
  roundBox(s, x, oy, rx - 8, y - 4, 8, 8, 2, c);
  return rx - 8;
}

// where a row's traffic comes from: a container, a service, the kernel, other people's desktops, a process (Claude's own)
static void kindIcon(Spr &s, int x, int oy, int cx, int cy, uint8_t k, const char *name) {
  switch (k) {
    case IO_DOCKER: icon(s, x, oy, cx, cy, 7, "docker", col::SKY, 0); break;
    case IO_SERVICE: icon(s, x, oy, cx, cy, 6, "gear", col::DIM, 0); break;
    case IO_KERNEL: icon(s, x, oy, cx, cy, 6, "chip", col::CYAN, 0); break;
    case IO_USERS: icon(s, x, oy, cx, cy, 6, "user", col::VIOLET, 0); break;
    default:
      if (!strncmp(name, "claude", 6)) icon(s, x, oy, cx, cy, 7, "claude", col::CLAUDE, 0);
      else icon(s, x, oy, cx, cy, 6, "app", col::TEAL, 0);
  }
}

static void ioCard(Spr &s, int x, int oy) {
  card(s, x, oy, IOCARD);
  cardTitle(s, x, oy, IOCARD, "Disk I/O");
  int rx = legend(s, x, oy, WW, IOCARD.y + 16, "write", M.dw, col::ORANGE);
  legend(s, x, oy, rx - 14, IOCARD.y + 16, "read", M.dr, col::TEAL);
  char b[40];

  // a minute of it: reads as an area, writes as a line over it
  float rd[60], wr[60]; int n;
  xSemaphoreTake(modelLock, portMAX_DELAY);
  n = model.ioHLen;
  for (int k = 0; k < n; k++) { int i = (model.ioHHead + k) % 60; rd[k] = model.ioHist[0][i]; wr[k] = model.ioHist[1][i]; }
  xSemaphoreGive(modelLock);
  Rect cr = {20, (int16_t)(IOCARD.y + 34), 156, 82};
  float hi = 10;                                   // 1 MB/s at least: a quiet disk does not fill the chart with noise
  for (int k = 0; k < n; k++) hi = fmaxf(hi, fmaxf(rd[k], wr[k]));
  for (int k = 0; k < 4; k++) s.drawFastHLine(cr.x + x, cr.y + cr.h * k / 4 + oy, cr.w, col::LINE);
  s.drawFastHLine(cr.x + x, cr.y + cr.h - 1 + oy, cr.w, col::LINE);
  if (n > 1) {
    spark(s, x, oy, cr, rd, n, col::TEAL, true, 0, hi);
    spark(s, x, oy, cr, wr, n, col::ORANGE, false, 0, hi);
  }
  fmtBps(b, sizeof b, hi * 1e5f); strlcat(b, "/s", sizeof b);
  text(s, x, oy, cr.x + cr.w, cr.y + 3, b, &fonts::Font0, col::FAINT, top_right);
  text(s, x, oy, cr.x + 1, cr.y + 3, "60 s", &fonts::Font0, col::FAINT, top_left);

  // the devices: how busy, how long a request takes
  for (int i = 0; i < S.niod; i++) {
    int y = cr.y + cr.h + 13 + i * 17;
    const auto &d = S.iod[i];
    text(s, x, oy, cr.x, y, d.name, &fonts::Font2, col::DIM, middle_left);
    snprintf(b, sizeof b, "%.1f ms", d.ms);
    text(s, x, oy, cr.x + cr.w, y, b, &fonts::Font2, d.ms > 20 ? col::AMBER : col::FAINT, middle_right);
    int bx = cr.x + 66, bw = cr.w - 66 - 50;
    hbar(s, x, oy, bx, y - 2, bw, 5, d.busy / 100.0f, heat(d.busy));
  }
  if (!S.niod) text(s, x, oy, cr.x, cr.y + cr.h + 13, "no disks", &fonts::Font2, col::FAINT, middle_left);

  s.drawFastVLine(x + 186, oy + IOCARD.y + 32, IOCARD.h - 42, col::LINE);

  // who: the heaviest units; the bar behind each row is its share (square root: one heavy unit must not flatten
  // the rest); what it reads in teal, what it writes in orange
  int hy = IOCARD.y + 40;
  text(s, x, oy, WX + 4, hy, "who", &fonts::Font2, col::FAINT, middle_left);
  text(s, x, oy, WR, hy, "read", &fonts::Font2, col::FAINT, middle_right);
  text(s, x, oy, WW, hy, "write", &fonts::Font2, col::FAINT, middle_right);
  if (!S.niow) { text(s, x, oy, WX + 6, hy + 24, S.io ? "nobody touches the disks" : "-", &fonts::FreeSans9pt7b, col::FAINT, middle_left); return; }
  float top = 1e6f;
  for (int i = 0; i < S.niow; i++) top = fmaxf(top, sWho[i][0].x + sWho[i][1].x);
  for (int i = 0; i < S.niow; i++) {
    int y = hy + 19 + i * 18;
    float r = fmaxf(0, sWho[i][0].x), w = fmaxf(0, sWho[i][1].x), t = r + w;
    int full = WW - WX + 4, len = (int)(sqrtf(t / top) * full + 0.5f);
    if (len >= 6) roundBox(s, x, oy, WX, y - 8, len, 16, 4, mix(col::LINE, col::CARD, 0.35f));
    kindIcon(s, x, oy, WX + 11, y, S.iow[i].kind, S.iow[i].name);
    fitText(s, x, oy, WX + 22, y, S.iow[i].name, &fonts::FreeSans9pt7b, col::TEXT, WR - 50 - WX - 22);
    char v[12];
    fmtBps(v, sizeof v, r);
    text(s, x, oy, WR, y, r < 1024 ? "-" : v, &fonts::FreeSans9pt7b, r < 1024 ? col::FAINT : col::TEAL, middle_right);
    fmtBps(v, sizeof v, w);
    text(s, x, oy, WW, y, w < 1024 ? "-" : v, &fonts::FreeSans9pt7b, w < 1024 ? col::FAINT : col::ORANGE, middle_right);
  }
}

static void draw(Spr &s, int ox, int oy, const Rect &tile_, int dx) {
  int x = ox + dx;
  if (visible(BANNER, tile_, dx)) banner(s, x, oy);
  for (int i = 0; i < 4; i++) if (visible(tileR(i), tile_, dx)) tile(s, x, oy, i);
  if (visible(IOCARD, tile_, dx)) ioCard(s, x, oy);
}

static void regions(Regions &out) {
  out.add(BANNER, mixHash(strHash(S.vTitle) ^ strHash(S.vWhy), S.vl * 2 + S.io));
  if (S.vl) out.add(DOT, now / 66);                // only the dot beats, not the whole banner
  uint32_t hist = model.ioHHead * 61u + model.ioHLen;   // a new second in the histories
  for (int i = 0; i < 3; i++) {
    uint32_t h = mixHash((uint32_t)(sTile[i].x + 0.5f), (uint32_t)(sPsi[i].x + 0.5f)) ^ hist;
    h = mixHash(h, i == 0 ? (uint32_t)(M.load[0] * 10) * 64 + M.ncores : i == 1 ? M.swap : S.niod ? (uint32_t)(S.iod[0].ms * 10) : 0);
    out.add(tileR(i), h);
  }
  char nb[20]; fmtRate(nb, sizeof nb, M.dn + M.up);
  out.add(tileR(3), mixHash(strHash(nb) ^ hist, (uint32_t)S.lat));
  char r[12], w[12]; fmtBps(r, sizeof r, M.dr); fmtBps(w, sizeof w, M.dw);
  uint32_t h = mixHash(strHash(r), strHash(w)) ^ hist;
  for (int i = 0; i < S.niow; i++) h = mixHash(mixHash(h, strHash(S.iow[i].name) + S.iow[i].kind), (uint32_t)(sWho[i][0].x / 1000) * 31 + (uint32_t)(sWho[i][1].x / 1000));
  for (int i = 0; i < S.niod; i++) h = mixHash(h, S.iod[i].busy * 4096 + (uint32_t)(S.iod[i].ms * 10));
  out.add(IOCARD, mixHash(h, S.niow * 8 + S.niod + S.io * 64));
}

static void animate() {
  float v[3] = {M.cpu, M.ram, (float)M.db};
  for (int i = 0; i < 3; i++) sTile[i].step(v[i], dt, 7);
  for (int i = 0; i < 3; i++) sPsi[i].step(S.psi[i], dt, 5);
  for (int i = 0; i < 6; i++) { sWho[i][0].step(i < S.niow ? S.iow[i].r : 0, dt, 6); sWho[i][1].step(i < S.niow ? S.iow[i].w : 0, dt, 6); }
}

static void enter(int) {
  for (auto &t : sTile) t.init = false;
}

static const Lead LEADS[] = {
  {tileR(0), SC_CORES}, {tileR(1), SC_MEM}, {tileR(2), SC_DISK}, {tileR(3), SC_NET},
};

const Screen insightScreen = {
  .name = "insight", .title = "Insight", .icon = "pulse",
  .draw = draw, .regions = regions, .animate = animate, .enter = enter,
  .leads = LEADS, .nleads = sizeof LEADS / sizeof *LEADS,
};
