// CLAUDE: the three limits as rings, and a stage with a little Claude for every session
#include "ui_core.h"

static const Rect CL_STAGE = {8, 200, 464, 116};
static const uint16_t AGENT_C[8] = {rgb(217, 119, 87), rgb(79, 230, 255), rgb(180, 140, 255), rgb(39, 214, 180),
                                    rgb(255, 176, 32), rgb(255, 79, 163), rgb(74, 168, 255), rgb(155, 225, 93)};
static Spring sClaude[3];

static uint16_t claudeArc(float t, void *) {   // peach to Claude's terra cotta, coral near the limit
  return t < 0.8f ? mix(rgb(246, 196, 166), col::CLAUDE, t / 0.8f) : mix(col::CLAUDE, col::CORAL, (t - 0.8f) / 0.2f);
}
static bool anyAgentBusy() { for (int i = 0; i < S.nagents; i++) if (S.agents[i].busy) return true; return S.busy; }

// A little Claude: the starburst with two eyes. Working, it bobs, turns its rays and types (three dots above);
// idle, it dims, closes its eyes and dozes (a z floats up). seed staggers the motion between agents.
static void miniClaude(Spr &s, int ox, int oy, int x, int y, float r, uint16_t c, bool busy, uint32_t seed) {
  float ph = (now + seed * 377) / 1000.0f;
  if (busy) y += (int)(sinf(ph * 6.0f) * 3);
  uint16_t body = busy ? c : mix(col::CARD, c, 0.45f);
  icon(s, ox, oy, x, y, (int)r, "claude", body, busy ? now + seed * 997 : 0);
  s.fillSmoothCircle(x + ox, y + oy, r * 0.5f, body);      // a face on the starburst
  if (busy) {
    bool blink = fmodf(ph + seed * 0.37f, 3.1f) < 0.12f;
    float eh = blink ? 0.6f : r * 0.11f;
    s.fillSmoothRoundRect(x - r * 0.24f - 1 + ox, y - eh + oy, 3, eh * 2 + 1, 1, col::BG);
    s.fillSmoothRoundRect(x + r * 0.24f - 2 + ox, y - eh + oy, 3, eh * 2 + 1, 1, col::BG);
    for (int k = 0; k < 3; k++) {                            // typing dots
      float on = fmodf(ph * 3 + k * 0.33f, 1.0f) < 0.5f ? 1 : 0.35f;
      s.fillSmoothCircle(x - 6 + k * 6 + ox, y - r - 9 + oy, 2, mix(col::CARD, c, on));
    }
  } else {
    s.drawFastHLine(x - r * 0.34f + ox, y + oy, r * 0.22f, col::BG);   // eyes shut
    s.drawFastHLine(x + r * 0.12f + ox, y + oy, r * 0.22f, col::BG);
    float z = fmodf(ph * 0.5f + seed * 0.21f, 1.0f);            // a z drifting up and fading
    text(s, ox, oy, x + r * 0.7f + z * 6, y - r * 0.6f - z * 16, "z", &fonts::Font2, mix(col::DIM, col::CARD, z), middle_center);
  }
}

// the stage: Claude itself on the left, a little Claude for every session running on this machine
static void stage(Spr &s, int ox, int oy, const Rect &q) {
  card(s, ox, oy, q);
  bool work = anyAgentBusy();
  int lx = q.x + 58, ly = q.y + 52;
  float halo = work ? 0.16f + 0.1f * sinf(now / 400.0f) : 0.1f;
  s.fillSmoothCircle(lx + ox, ly + oy, 44, mix(col::CARD, col::CLAUDE, halo));
  icon(s, ox, oy, lx, ly, 36, "claude", col::CLAUDE, work ? now : 0);
  text(s, ox, oy, lx, q.y + 106, work ? "working" : "idle", &fonts::Font2, work ? col::CLAUDE : col::DIM, middle_center);
  int sx = q.x + 124, slot = (q.w - 124 - 8) / 6;
  if (!S.nagents) {
    text(s, ox, oy, sx + 8, q.y + 52, "no Claude Code sessions running", &fonts::FreeSans9pt7b, col::DIM, middle_left);
    return;
  }
  for (int i = 0; i < min((int)S.nagents, 6); i++) {
    uint32_t seed = 0;
    for (const char *p = S.agents[i].id; *p; p++) seed = seed * 31 + *p;   // its colour and rhythm, from its id
    int x = sx + i * slot + slot / 2;
    miniClaude(s, ox, oy, x, q.y + 54, 17, AGENT_C[seed % 8], S.agents[i].busy, seed % 1000);
    char name[12];                               // as much of the project's name as fits its slot (6 px a letter)
    int fit = min((int)sizeof name - 1, (slot - 4) / 6);
    strlcpy(name, S.agents[i].name, fit + 1);
    if ((int)strlen(S.agents[i].name) > fit && fit > 1) name[fit - 1] = '.';
    text(s, ox, oy, x, q.y + 100, name, &fonts::Font0, S.agents[i].busy ? col::TEXT : col::DIM, middle_center);
  }
  if (S.nagents > 6) {
    char b[8];
    snprintf(b, sizeof b, "+%d", S.nagents - 6);
    text(s, ox, oy, q.x + q.w - 10, q.y + 14, b, &fonts::Font2, col::DIM, middle_right);
  }
}

static void draw(Spr &s, int ox, int oy, const Rect &tile, int dx) {
  static const char *L[3] = {"context", "5 hours", "week"};
  int8_t v[3] = {S.ctx, S.s5h, S.wk};
  char b[48];
  for (int i = 0; i < 3; i++) {
    Rect r = gaugeRect(i); r.y -= 4; r.h += 8;
    if (!visible(r, tile, dx)) continue;
    int cx = GX[i] + dx, cy = GY - 6;
    ring(s, ox, oy, cx, cy, 68, 55, v[i] < 0 ? 0 : sClaude[i].x / 100, col::CARD2, col::BG, claudeArc, nullptr);
    if (v[i] < 0) strcpy(b, "-"); else snprintf(b, sizeof b, "%d%%", (int)(sClaude[i].x + 0.5f));
    text(s, ox, oy, cx, cy, b, &fonts::FreeSansBold18pt7b, col::TEXT, middle_center);
    text(s, ox, oy, cx, cy + 60, L[i], &fonts::FreeSansBold9pt7b, col::DIM, middle_center);
    if (i == 1 && S.reset >= 0) {                  // the 5-hour window: when it resets
      snprintf(b, sizeof b, "resets %d:%02d", S.reset / 60, S.reset % 60);
      text(s, ox, oy, cx, cy + 24, b, &fonts::Font2, col::CLAUDE, middle_center);
    }
  }
  if (visible(CL_STAGE, tile, dx)) stage(s, ox, oy, {(int16_t)(CL_STAGE.x + dx), CL_STAGE.y, CL_STAGE.w, CL_STAGE.h});
}

static void regions(Regions &out) {
  uint32_t h = 0;
  for (int i = 0; i < 3; i++) h = mixHash(h, (uint32_t)(sClaude[i].x * 4));
  out.add({8, 32, 464, 166}, mixHash(h, S.reset));
  // the stage moves all the time (the minis breathe even idle): about 25 frames a second
  h = S.nagents;
  for (int i = 0; i < S.nagents; i++) h = mixHash(mixHash(h, strHash(S.agents[i].id)), S.agents[i].busy);
  out.add(CL_STAGE, mixHash(h, now / 40));
}

static void animate() {
  int8_t cv[3] = {S.ctx, S.s5h, S.wk};
  for (int i = 0; i < 3; i++) sClaude[i].step(max(0, (int)cv[i]), dt, 5);
}

static void enter(int) { for (auto &c : sClaude) c.snap(0); }   // its rings sweep in from empty

const Screen claudeScreen = {
  .name = "claude", .title = "Claude", .icon = "claude",
  .draw = draw, .regions = regions, .animate = animate, .enter = enter,
};
