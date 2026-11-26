// AGENTS: every coding agent on the machine (Claude Code, Codex, opencode, Devin...: from their hooks, Claude Code's
// session files and herdr, in every account), the ones that need the user first: what each is, where it works, what
// it is doing and for how long
#include "mascot.h"
#include "ui_core.h"

uint16_t agentColor(int i);
uint32_t agentSeed(int i);
Mood agentMood(int i);
bool agentUrgent(int i);
void bang(Spr &s, int ox, int oy, int x, int y, bool big, bool urgent);

static const int TOP = 36, SUM_H = 52, ROW_Y = TOP + SUM_H + 6, ROW_H = 50;

// the order on this screen: waiting for the user, working, in the background, between turns, asleep
static int rankOf(int i) {
  switch (agentMood(i)) {
    case Mood::Waiting: return 0;
    case Mood::Focused: return S.agents[i].st == AG_BUSY ? 1 : 2;
    case Mood::Idle: return 3;
    default: return 4;
  }
}
static int order(int *ix) {
  int n = S.nagents;
  for (int i = 0; i < n; i++) ix[i] = i;
  for (int i = 1; i < n; i++)                   // insertion sort: stable, eight at most
    for (int j = i; j > 0 && rankOf(ix[j]) < rankOf(ix[j - 1]); j--) { int t = ix[j]; ix[j] = ix[j - 1]; ix[j - 1] = t; }
  return n;
}

static void kindOf(const char *k, const char **label, uint16_t *c) {
  if (!k[0] || !strncmp(k, "claude", 6)) { *label = "Claude"; *c = col::CLAUDE; }
  else if (!strcmp(k, "codex")) { *label = "Codex"; *c = col::TEXT; }
  else if (!strcmp(k, "opencode")) { *label = "opencode"; *c = col::SKY; }
  else if (!strcmp(k, "devin")) { *label = "Devin"; *c = col::TEAL; }
  else { *label = k; *c = col::VIOLET; }
}

static void stateOf(int i, const char **label, uint16_t *c) {
  bool urgent = agentUrgent(i);
  switch (rankOf(i)) {
    case 0: *label = "needs you"; *c = urgent && (now / 400) % 2 ? mix(col::CORAL, col::CARD, 0.4f) : urgent ? col::CORAL : col::AMBER; break;
    case 1: *label = "working"; *c = col::CYAN; break;
    case 2: *label = "background"; *c = col::TEAL; break;
    case 3: *label = "your turn"; *c = col::TEXT; break;
    default: *label = "asleep"; *c = col::FAINT; break;
  }
}

static void fmtFor(char *b, size_t n, unsigned secs) {
  if (secs < 60) snprintf(b, n, "%us", secs);
  else if (secs < 3600) snprintf(b, n, "%um", secs / 60);
  else if (secs < 86400) snprintf(b, n, "%uh%02u", secs / 3600, secs / 60 % 60);
  else snprintf(b, n, "%ud", secs / 86400);
}

static void summary(Spr &s, int x, int oy, const Rect &r) {
  card(s, x, oy, r);
  int cnt[5] = {0};
  for (int i = 0; i < S.nagents; i++) cnt[rankOf(i)]++;
  if (!S.nagents) {
    icon(s, x, oy, 36, r.y + r.h / 2, 12, "bot", col::FAINT, 0);
    text(s, x, oy, 58, r.y + r.h / 2, "no coding agents running", &fonts::FreeSansBold9pt7b, col::DIM, middle_left);
    return;
  }
  static const char *L[5] = {"need you", "working", "background", "your turn", "asleep"};
  static const uint16_t C[5] = {col::AMBER, col::CYAN, col::TEAL, col::TEXT, col::FAINT};
  int cx = 20;
  for (int k = 0; k < 5; k++) {
    if (!cnt[k]) continue;
    char b[24];
    snprintf(b, sizeof b, "%d", cnt[k]);
    text(s, x, oy, cx, r.y + r.h / 2, b, &fonts::FreeSansBold18pt7b, C[k], middle_left);
    cx += textW(s, b, &fonts::FreeSansBold18pt7b) + 6;
    text(s, x, oy, cx, r.y + r.h / 2 + 2, L[k], &fonts::FreeSans9pt7b, k == 4 ? col::DIM : C[k], middle_left);
    cx += textW(s, L[k], &fonts::FreeSans9pt7b) + 22;
  }
}

static void row(Spr &s, int x, int oy, const Rect &r, int i) {
  const auto &a = S.agents[i];
  bool wait = rankOf(i) == 0;
  card(s, x, oy, r, wait ? mix(col::CARD, col::AMBER, 0.10f) : col::CARD);
  // the little one, as on the Claude screen
  int mx = r.x + 30, feet = r.y + r.h - 10;
  int fy = feet;
  if (agentUrgent(i)) {
    float h = (now % 1100) / 1100.0f;
    if (h < 0.25f) fy -= (int)(sinf(h / 0.25f * 3.14159f) * 4);
  }
  mascot(s, x, oy, mx, fy, 2, agentColor(i), agentMood(i), agentSeed(i) % 1000);
  if (wait) bang(s, x, oy, mx + 18, r.y + 10, false, agentUrgent(i));
  // name, and what kind of agent it is
  const char *kl; uint16_t kc;
  kindOf(a.kind, &kl, &kc);
  int nx = r.x + 62;
  text(s, x, oy, nx, r.y + 15, a.name, &fonts::FreeSansBold9pt7b, rankOf(i) == 4 ? col::DIM : col::TEXT, middle_left);
  int kx = nx + textW(s, a.name, &fonts::FreeSansBold9pt7b) + 8, kw = textW(s, kl, &fonts::Font0) + 10;
  roundBox(s, x, oy, kx, r.y + 8, kw, 14, 7, mix(col::CARD, kc, 0.22f));
  text(s, x, oy, kx + kw / 2, r.y + 15, kl, &fonts::Font0, kc, middle_center);
  // what it is doing
  if (a.title[0]) text(s, x, oy, nx, r.y + 36, a.title, &fonts::Font2, col::DIM, middle_left);
  // its state, and for how long
  const char *sl; uint16_t sc;
  stateOf(i, &sl, &sc);
  int sw = textW(s, sl, &fonts::Font2) + 16, sx = r.x + r.w - 10 - sw;
  roundBox(s, x, oy, sx, r.y + 7, sw, 18, 9, mix(col::CARD, sc, 0.2f));
  text(s, x, oy, sx + sw / 2, r.y + 16, sl, &fonts::Font2, sc, middle_center);
  char b[12];
  fmtFor(b, sizeof b, a.secs);
  text(s, x, oy, r.x + r.w - 12, r.y + 37, b, &fonts::Font2, col::DIM, middle_right);
}

static void draw(Spr &s, int ox, int oy, const Rect &tile, int dx) {
  int x = ox + dx;
  Rect top = {8, TOP, 464, SUM_H};
  if (visible(top, tile, dx)) summary(s, x, oy, top);
  int ix[8], n = order(ix);
  for (int k = 0; k < n; k++) {
    Rect r = {8, (int16_t)(ROW_Y + k * ROW_H), 464, ROW_H - 6};
    if (visible(r, tile, dx)) row(s, x, oy, r, ix[k]);
  }
}

static void regions(Regions &out) {
  uint32_t h = S.nagents;
  for (int i = 0; i < S.nagents; i++) {
    const auto &a = S.agents[i];
    h = mixHash(mixHash(mixHash(h, strHash(a.id)), strHash(a.name) ^ strHash(a.title)), a.st * 7919 + (a.secs < 3600 ? a.secs / 10 : a.secs / 600));
  }
  out.add({8, TOP, 464, SUM_H}, h);
  int ix[8], n = order(ix);
  for (int k = 0; k < n; k++) {                // each row: its mascot moves all the time (about 25 frames a second)
    const auto &a = S.agents[ix[k]];
    uint32_t rh = mixHash(mixHash(strHash(a.id), strHash(a.name) ^ strHash(a.title)), a.st * 7919 + a.secs);
    out.add({8, (int16_t)(ROW_Y + k * ROW_H), 464, ROW_H - 6}, mixHash(rh, now / 40));
  }
}

static int height() { return ROW_Y - 32 + max(1, (int)S.nagents) * ROW_H; }

const Screen agentsScreen = {
  .name = "agents", .title = "Agents", .icon = "bot",
  .draw = draw, .regions = regions, .height = height,
};
