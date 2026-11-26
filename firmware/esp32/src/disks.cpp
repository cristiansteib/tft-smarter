// DISKS: every filesystem, the load averages and the uptime
#include "ui_core.h"

static const Rect DISKR = {8, 36, 300, 280}, LOADR = {316, 36, 156, 280};
static Spring sDisk[MAX_TOP], sLoad[3];

static void disksCard(Spr &s, int x, int oy) {
  card(s, x, oy, DISKR);
  cardTitle(s, x, oy, DISKR, "Disks");
  if (!S.ndisks) text(s, x, oy, DISKR.x + 14, DISKR.y + 50, "-", &fonts::FreeSans9pt7b, col::FAINT, middle_left);
  char b[32];
  for (int i = 0; i < S.ndisks; i++) {
    int y = DISKR.y + 46 + i * 38;
    text(s, x, oy, DISKR.x + 14, y, S.disks[i].name, &fonts::FreeSans9pt7b, col::TEXT, middle_left);
    snprintf(b, sizeof b, "%.0f%%", S.disks[i].v);
    text(s, x, oy, DISKR.x + DISKR.w - 14, y, b, &fonts::FreeSansBold9pt7b, heat(S.disks[i].v), middle_right);
    hbar(s, x, oy, DISKR.x + 14, y + 11, DISKR.w - 28, 7, sDisk[i].x / 100, heat(sDisk[i].x));
  }
}

static void loadCard(Spr &s, int x, int oy) {
  card(s, x, oy, LOADR);
  cardTitle(s, x, oy, LOADR, "Load");
  static const char *L[3] = {"1 min", "5 min", "15 min"};
  int nc = max(1, (int)M.ncores);
  char b[32];
  for (int i = 0; i < 3; i++) {
    int y = LOADR.y + 46 + i * 40;
    text(s, x, oy, LOADR.x + 14, y, L[i], &fonts::FreeSans9pt7b, col::DIM, middle_left);
    snprintf(b, sizeof b, "%.2f", M.load[i]);
    text(s, x, oy, LOADR.x + LOADR.w - 14, y, b, &fonts::FreeSansBold9pt7b, col::TEXT, middle_right);
    hbar(s, x, oy, LOADR.x + 14, y + 12, LOADR.w - 28, 7, sLoad[i].x / nc, heat(sLoad[i].x * 100 / nc));
  }
  text(s, x, oy, LOADR.x + 14, LOADR.y + 182, "Up", &fonts::FreeSansBold9pt7b, col::DIM, middle_left);
  uint32_t u = M.upt;
  snprintf(b, sizeof b, "%lud %02luh %02lum", (unsigned long)(u / 86400), (unsigned long)(u % 86400 / 3600), (unsigned long)(u % 3600 / 60));
  text(s, x, oy, LOADR.x + 14, LOADR.y + 210, b, &fonts::FreeSansBold12pt7b, col::TEXT, middle_left);
  snprintf(b, sizeof b, "%d cores", nc);
  text(s, x, oy, LOADR.x + 14, LOADR.y + 244, b, &fonts::FreeSans9pt7b, col::FAINT, middle_left);
}

static void draw(Spr &s, int ox, int oy, const Rect &tile, int dx) {
  if (visible(DISKR, tile, dx)) disksCard(s, ox + dx, oy);
  if (visible(LOADR, tile, dx)) loadCard(s, ox + dx, oy);
}

static void regions(Regions &out) {
  uint32_t h = namedSig(S.ndisks, S.disks, S.ndisks, sDisk, 2);
  for (int i = 0; i < 3; i++) h = mixHash(h, (uint32_t)(sLoad[i].x * 100));
  h = mixHash(h, M.upt / 60);
  out.add(DISKR, h); out.add(LOADR, h);
}

static void animate() {
  stepNamed(sDisk, S.disks, S.ndisks);
  for (int i = 0; i < 3; i++) sLoad[i].step(M.load[i], dt, 6);
}

static const Lead LEADS[] = {{LOADR, SC_CORES}};

const Screen diskScreen = {
  .name = "disks", .title = "Disks", .icon = "cloud",
  .draw = draw, .regions = regions, .animate = animate,
  .leads = LEADS, .nleads = 1,
};
