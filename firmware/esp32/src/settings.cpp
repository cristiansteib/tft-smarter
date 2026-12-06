// SETTINGS: how the screen behaves, kept on the board (and what it knows about itself)
#include "ui_core.h"
#include <Preferences.h>
#ifndef FW_VERSION
#define FW_VERSION "dev"
#endif

static const Cfg DEFAULTS = {0, 0, 1, 0, 2};
Cfg cfg = DEFAULTS;
static const uint16_t IDLE_S[] = {0, 30, 60, 300}, ROT_S[] = {0, 10, 20, 60}, CHART_S[] = {30, 60}, FOLLOW_S[] = {0, 5, 10, 30};
static const char *IDLE_T[] = {"off", "30 s", "1 min", "5 min"}, *ROT_T[] = {"off", "10 s", "20 s", "1 min"}, *CHART_T[] = {"30 s", "60 s"},
                  *FOLLOW_T[] = {"off", "after 5 s", "after 10 s", "after 30 s"};
static Preferences uiPrefs;
static int savedScr = -1, seenScr = -1;
static uint32_t seenAt;

void cfgLoad() {
  uiPrefs.begin("ui", false);
  size_t n = uiPrefs.getBytesLength("cfg");     // an older firmware saved fewer fields: the new ones keep their defaults
  if (n && n <= sizeof cfg) uiPrefs.getBytes("cfg", &cfg, n);
  if (cfg.idle > 3 || cfg.rotate > 3 || cfg.chart > 1 || cfg.follow > 3) cfg = DEFAULTS;
  savedScr = uiPrefs.getUChar("scr", 255);
  if (savedScr == 255) savedScr = -1;
}
int savedScreen() { return savedScr; }
// the screen that is open comes back after a restart: written once it has stayed 8 s (not while it rotates by itself)
void rememberScreen(int sc, int builtin) {
  if (sc != seenScr) { seenScr = sc; seenAt = millis(); return; }
  if (sc == savedScr || sc < 0 || sc >= builtin || cfg.rotate || millis() - seenAt < 8000) return;
  uiPrefs.putUChar("scr", (uint8_t)sc);
  savedScr = sc;
}
void saveCfg() { uiPrefs.putBytes("cfg", &cfg, sizeof cfg); }
uint32_t chartMs() { return CHART_S[cfg.chart] * 1000u; }
const char *chartLabel() { return CHART_T[cfg.chart]; }
uint32_t idleMs() { return IDLE_S[cfg.idle] * 1000u; }
uint32_t rotateMs() { return ROT_S[cfg.rotate] * 1000u; }
uint32_t followMs() { return FOLLOW_S[cfg.follow] * 1000u; }

static const int SROW = 52, SROWS = 7, SINFO = 36 + SROWS * SROW + 6;

static void settingRow(Spr &s, int x, int oy, int i, const char *label, const char *value) {
  int y = 36 + i * SROW;
  card(s, x, oy, {8, (int16_t)y, 464, (int16_t)(SROW - 6)});
  text(s, x, oy, 22, y + 23, label, &fonts::FreeSansBold9pt7b, col::TEXT, middle_left);
  if (!value) return;
  int w = textW(s, value, &fonts::FreeSansBold9pt7b) + 44;
  roundBox(s, x, oy, 458 - w, y + 9, w, 28, 14, col::CARD2);
  text(s, x, oy, 458 - w / 2, y + 23, value, &fonts::FreeSansBold9pt7b, col::CYAN, middle_center);
  text(s, x, oy, 458 - w + 12, y + 22, "<", &fonts::FreeSansBold9pt7b, col::FAINT, middle_center);
  text(s, x, oy, 458 - 12, y + 22, ">", &fonts::FreeSansBold9pt7b, col::FAINT, middle_center);
}

static void brightRow(Spr &s, int x, int oy, const Rect &r) {   // a slider, tap where you want it
  settingRow(s, x, oy, 0, "Brightness", nullptr);
  float f = (gfxBright() - 10) / 90.0f;
  hbar(s, x, oy, 200, r.y + 19, 200, 8, f, col::AMBER);
  s.fillSmoothCircle(200 + 200 * f + x, r.y + 23 + oy, 9, col::TEXT);
  char b[16];
  snprintf(b, sizeof b, "%u%%", gfxBright());
  text(s, x, oy, 458, r.y + 23, b, &fonts::FreeSansBold9pt7b, col::TEXT, middle_right);
}

static void infoCard(Spr &s, int x, int oy, const Rect &info) {
  card(s, x, oy, info);
  text(s, x, oy, 22, SINFO + 17, "This board", &fonts::FreeSansBold9pt7b, col::DIM, middle_left);
  char nb[40];
  linkNetText(nb, sizeof nb);
  const char *K[5] = {"network", "PC", "firmware", "free memory", "drawing"};
  char V[5][48];
  if (linkWifiUp()) snprintf(V[0], 48, "%s  (%d dBm)", nb, linkRssi()); else strlcpy(V[0], nb, 48);
  snprintf(V[1], 48, "%s", host[0] ? host : "-");
  snprintf(V[2], 48, "%s", FW_VERSION);
  snprintf(V[3], 48, "%u KB", (unsigned)(ESP.getFreeHeap() / 1024));
  snprintf(V[4], 48, "%u fps, %u%% busy", fps, (unsigned)busyShown);
  for (int i = 0; i < 5; i++) {
    int y = SINFO + 44 + i * 22;
    text(s, x, oy, 22, y, K[i], &fonts::FreeSans9pt7b, col::DIM, middle_left);
    text(s, x, oy, 458, y, V[i], &fonts::FreeSans9pt7b, col::TEXT, middle_right);
  }
}

static void draw(Spr &s, int ox, int oy, const Rect &tile, int dx) {
  int x = ox + dx;
  for (int i = 0; i < SROWS; i++) {
    Rect r = {8, (int16_t)(36 + i * SROW), 464, (int16_t)(SROW - 6)};
    if (!visible(r, tile, dx)) continue;
    switch (i) {
      case 0: brightRow(s, x, oy, r); break;
      case 1: settingRow(s, x, oy, i, "Back to Overview when idle", IDLE_T[cfg.idle]); break;
      case 2: settingRow(s, x, oy, i, "Cycle screens when idle", ROT_T[cfg.rotate]); break;
      case 3: settingRow(s, x, oy, i, "Charts show the last", CHART_T[cfg.chart]); break;
      case 4: settingRow(s, x, oy, i, "Frame counter", cfg.fps ? "on" : "off"); break;
      case 5: settingRow(s, x, oy, i, "Local AI writing: show it", FOLLOW_T[cfg.follow]); break;
      case 6: settingRow(s, x, oy, i, "Touch panel", "calibrate"); break;
    }
  }
  Rect info = {8, (int16_t)SINFO, 464, (int16_t)(34 + 5 * 22)};
  if (visible(info, tile, dx)) infoCard(s, x, oy, info);
}

static void regions(Regions &out) {
  out.add(CONTENT, mixHash(mixHash(gfxBright(), cfg.follow * 512 + cfg.idle * 64 + cfg.rotate * 8 + cfg.chart * 2 + cfg.fps), mixHash(fps * 100 + busyShown, linkRssi())));
}

static int height() { return SINFO - HDR + 34 + 5 * 22 + 12; }

static void tap(int x, int cy) {
  int i = (cy - 36) / SROW;
  if (cy < 36 || i >= SROWS) return;
  switch (i) {
    case 0: {
      int b = 10 + (int)(90 * clamp01((x - 200) / 200.0f) + 0.5f);
      gfxSetBright(b);
      linkKeepBright();
      break;
    }
    case 1: cfg.idle = (cfg.idle + 1) % 4; break;
    case 2: cfg.rotate = (cfg.rotate + 1) % 4; break;
    case 3: cfg.chart = (cfg.chart + 1) % 2; break;
    case 4: cfg.fps = !cfg.fps; break;
    case 5: cfg.follow = (cfg.follow + 1) % 4; break;
    case 6: touchCalibrate(); fullRepaint = true; break;
  }
  saveCfg();
}

const Screen settingsScreen = {
  .name = "settings", .title = "Settings", .icon = "gear",
  .draw = draw, .regions = regions, .height = height, .tap = tap,
};
