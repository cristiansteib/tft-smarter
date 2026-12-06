// CLAUDE: the three limits as rings, and a stage with the Claude Code mascot, in a mood from the usage, and a little
// one for every session
#include "mascot.h"
#include "ui_core.h"

static const Rect CL_STAGE = {8, 194, 464, 122};
static const int RY = 90, RO = 55, RI = 44;            // the rings' centre line and radii (smaller than the Overview's: the strip fits under)
static const int CELL_Y = 152, CELL_H = 38;            // the strip: one cell under each ring
static const uint16_t AGENT_C[8] = {rgb(217, 119, 87), rgb(79, 230, 255), rgb(180, 140, 255), rgb(39, 214, 180),
                                    rgb(255, 176, 32), rgb(255, 79, 163), rgb(74, 168, 255), rgb(155, 225, 93)};
static Spring sClaude[3];
static float wave(float ms, float period) { return sinf(ms * 6.2831853f / period); }
static float frac(float v) { return v - floorf(v); }

static uint16_t claudeArc(float t, void *) {   // peach to Claude's terra cotta, coral near the limit
  return t < 0.8f ? mix(rgb(246, 196, 166), col::CLAUDE, t / 0.8f) : mix(col::CLAUDE, col::CORAL, (t - 0.8f) / 0.2f);
}

// What the sessions are doing. A session that ended its turn stays awake a while (it is the user's move), then dozes; one
// that asks the user something (a permission prompt, a question) waves until answered, more insistently after a minute.
static const uint16_t AWAKE_S = 180, WAIT_LONG_S = 60;
struct Tally { int working, waiting, awake, longest; };   // longest: the session waiting longest (-1: none)
static Tally tally() {
  Tally t = {0, 0, 0, -1};
  for (int i = 0; i < S.nagents; i++) {
    const auto &a = S.agents[i];
    if (a.st == AG_BUSY || a.st == AG_SHELL) t.working++;
    else if (a.st == AG_WAIT) {
      t.waiting++;
      if (t.longest < 0 || a.secs > S.agents[t.longest].secs) t.longest = i;
    } else if (a.secs < AWAKE_S) t.awake++;
  }
  if (!S.nagents) t.working = S.busy;               // an older tft-esp: only the newest session's busy
  return t;
}

// How Claude feels, from the sessions and the usage: waving when a session waits for the user; awake between turns and
// asleep once nothing has run for a while; angry when it burns the 5-hour budget much faster than the window passes
// (pace: the share used over the share of the window gone) or juggles many sessions; worried near a limit; happy with
// room to spare; otherwise focused. why says it in a few words.
static float pace5h() {                            // the 5-hour budget's use over the share of the window gone (-1: too early)
  if (S.s5h >= 0 && S.reset >= 0 && S.reset < 300) {
    float gone = (300 - S.reset) / 3.0f;           // % of the window gone
    if (gone >= 5) return S.s5h / gone;
  }
  return -1;
}

static Mood moodNow(char *why, size_t n) {
  Tally t = tally();
  float pace = pace5h();
  if (t.waiting) {
    const auto &a = S.agents[t.longest];
    char who[10];
    strlcpy(who, a.name, sizeof who);
    if (t.waiting > 1) snprintf(why, n, "%d need you", t.waiting);
    else if (a.secs >= WAIT_LONG_S) snprintf(why, n, "%s: %dm", who, a.secs / 60);
    else snprintf(why, n, "%s asks", who);
    return Mood::Waiting;
  }
  if (!t.working) {
    if (t.awake) { snprintf(why, n, "your turn"); return Mood::Idle; }
    snprintf(why, n, "resting");
    return Mood::Sleepy;
  }
  if (pace > 1.4f) { snprintf(why, n, "burning %.1fx", pace); return Mood::Angry; }
  if (t.working >= 3) { snprintf(why, n, "juggling %d", t.working); return Mood::Angry; }
  if (S.ctx >= 85) { snprintf(why, n, "context full"); return Mood::Worried; }
  if (S.s5h >= 80 || S.wk >= 85) { snprintf(why, n, "running low"); return Mood::Worried; }
  if (S.s5h < 50 && pace <= 1.0f) { snprintf(why, n, "all good"); return Mood::Happy; }
  snprintf(why, n, pace > 0 ? "on it, %.1fx" : "on it", pace);
  return Mood::Focused;
}

// one session as the screens draw it: its colour (from its id), its mood, and whether it has waited long
uint16_t agentColor(int i) {
  uint32_t seed = 0;
  for (const char *p = S.agents[i].id; *p; p++) seed = seed * 31 + *p;
  return AGENT_C[seed % 8];
}
uint32_t agentSeed(int i) {
  uint32_t seed = 0;
  for (const char *p = S.agents[i].id; *p; p++) seed = seed * 31 + *p;
  return seed;
}
Mood agentMood(int i) {
  const auto &a = S.agents[i];
  return a.st == AG_BUSY || a.st == AG_SHELL ? Mood::Focused
       : a.st == AG_WAIT                    ? Mood::Waiting
       : a.secs < AWAKE_S                   ? Mood::Idle
                                            : Mood::Sleepy;
}
bool agentUrgent(int i) { return S.agents[i].st == AG_WAIT && S.agents[i].secs >= WAIT_LONG_S; }

// a "!" over a head that waits for the user: amber, then coral and flashing once it has waited long
void bang(Spr &s, int ox, int oy, int x, int y, bool big, bool urgent) {
  bool on = !urgent || (now / 300) % 2;
  uint16_t c = urgent ? (on ? col::CORAL : mix(col::CORAL, col::CARD, 0.5f)) : col::AMBER;
  int bob = (int)(wave((float)now, 900) * (big ? 2 : 1));
  text(s, ox, oy, x, y + bob, "!", big ? (const lgfx::IFont *)&fonts::FreeSansBold12pt7b : &fonts::FreeSansBold9pt7b, c,
       middle_center);
}

// The mood shown holds for 3 s at least: numbers near a threshold would make it flicker. A tap on Claude shows the
// next mood for a few seconds (all seven, one tap at a time).
static Mood shownMood;
static char shownWhy[24];
static uint32_t moodSince, demoUntil;
static uint8_t demoMood;
static void updateMood() {
  static const char *DEMO[7] = {"sleepy", "happy", "focused", "worried", "angry", "idle", "waiting"};
  if (now < demoUntil) { shownMood = (Mood)demoMood; strlcpy(shownWhy, DEMO[demoMood], sizeof shownWhy); return; }
  char why[24];
  Mood m = moodNow(why, sizeof why);
  if (m != shownMood && now - moodSince < 3000) return;
  if (m != shownMood) moodSince = now;
  shownMood = m;
  strlcpy(shownWhy, why, sizeof shownWhy);
}

// the stage: Claude itself on the left, a little one for every session running on this machine (in its colour,
// wandering and typing while a turn runs, still and typing slowly while a background command runs, a hand up while it
// waits for the user, standing between turns, asleep once idle a while)
static void stage(Spr &s, int ox, int oy, const Rect &q) {
  card(s, ox, oy, q);
  updateMood();
  int lx = q.x + 60;
  mascot(s, ox, oy, lx, q.y + 84, 6, col::CLAUDE, shownMood, 1);
  bool urgent = false;
  if (shownMood == Mood::Waiting) {
    int w = tally().longest;
    urgent = w >= 0 && S.agents[w].secs >= WAIT_LONG_S;
    bang(s, ox, oy, lx + 44, q.y + 14, true, urgent);
  }
  uint16_t wc = shownMood == Mood::Sleepy ? col::DIM : shownMood == Mood::Waiting ? (urgent ? col::CORAL : col::AMBER) : col::CLAUDE;
  text(s, ox, oy, lx, q.y + 104, shownWhy, &fonts::Font2, wc, middle_center);
  int sx = q.x + 124, slot = (q.w - 124 - 8) / 6;
  if (!S.nagents) {
    text(s, ox, oy, sx + 8, q.y + 52, "no Claude Code sessions running", &fonts::FreeSans9pt7b, col::DIM, middle_left);
    return;
  }
  for (int i = 0; i < min((int)S.nagents, 6); i++) {
    uint32_t seed = 0;
    for (const char *p = S.agents[i].id; *p; p++) seed = seed * 31 + *p;   // its colour and rhythm, from its id
    const auto &a = S.agents[i];
    uint16_t c = AGENT_C[seed % 8];
    int x = sx + i * slot + slot / 2, feet = q.y + 76;
    bool urgent = a.st == AG_WAIT && a.secs >= WAIT_LONG_S;
    Mood m = a.st == AG_BUSY || a.st == AG_SHELL ? Mood::Focused
           : a.st == AG_WAIT                    ? Mood::Waiting
           : a.secs < AWAKE_S                   ? Mood::Idle
                                                : Mood::Sleepy;
    if (a.st == AG_BUSY) x += (int)(sinf((now + seed % 5000) / (1700.0f + seed % 900)) * 3);   // wandering
    if (urgent) {                                // waited long: hopping too
      float h = frac((now + seed % 700) / 1100.0f);
      if (h < 0.25f) feet -= (int)(sinf(h / 0.25f * 3.14159f) * 5);
    }
    mascot(s, ox, oy, x, feet, 3, c, m, seed % 1000);
    if (a.st == AG_BUSY || a.st == AG_SHELL) {
      float period = a.st == AG_BUSY ? 333.0f : 900.0f;   // typing; slowly while a background command runs
      for (int k = 0; k < 3; k++) {
        float on = fmodf((now + seed % 1000) / period + k * 0.33f, 1.0f) < 0.5f ? 1 : 0.35f;
        s.fillRect(x - 7 + k * 6 + ox, q.y + 32 + oy, 3, 3, mix(col::CARD, c, on));
      }
    } else if (a.st == AG_WAIT) bang(s, ox, oy, x + 6, q.y + 30, false, urgent);
    bool awake = m != Mood::Sleepy;
    char name[12];                               // as much of the project's name as fits its slot (6 px a letter)
    int fit = min((int)sizeof name - 1, (slot - 4) / 6);
    strlcpy(name, S.agents[i].name, fit + 1);
    if ((int)strlen(S.agents[i].name) > fit && fit > 1) name[fit - 1] = '.';
    uint16_t nc = a.st == AG_WAIT ? (urgent ? col::CORAL : col::AMBER) : awake ? col::TEXT : col::DIM;
    text(s, ox, oy, x, q.y + 100, name, &fonts::Font0, nc, middle_center);
  }
  if (S.nagents > 6) {
    char b[8];
    snprintf(b, sizeof b, "+%d", S.nagents - 6);
    text(s, ox, oy, q.x + q.w - 10, q.y + 14, b, &fonts::Font2, col::DIM, middle_right);
  }
}

// one cell of the strip, two lines: what the ring's number is made of, and where it is heading. Numbers the PC could
// not read ("-") leave their cell empty; usage numbers that stopped being fetched say so instead of looking current.
static void cell(Spr &s, int ox, int oy, const Rect &r, int i) {
  card(s, ox, oy, r, col::CARD, 8);
  char a[32] = "", b[32] = "";
  uint16_t ca = col::TEXT, cb = col::DIM;
  bool stale = S.age >= 30;                           // the daemon that fetches it polls every 10 minutes
  if (i == 0 && S.ctx >= 0 && S.win > 0) {
    if (S.win >= 1000) snprintf(a, sizeof a, "%dk of %dM", S.tok, S.win / 1000); else snprintf(a, sizeof a, "%dk of %dk", S.tok, S.win);
    strlcpy(b, S.mdl, sizeof b);
  } else if (i == 1 && S.s5h >= 0) {
    if (S.reset >= 0) {
      snprintf(a, sizeof a, "ends %s", S.endAt);
      float p = pace5h();
      if (p >= 0) { snprintf(b, sizeof b, "%.1fx the pace", p); cb = p > 1.4f ? col::CORAL : p > 1.0f ? col::AMBER : col::TEAL; }
      else strlcpy(b, "just started", sizeof b);
    } else { strlcpy(a, "no window open", sizeof a); ca = col::DIM; strlcpy(b, "opens on next use", sizeof b); }
  } else if (i == 2 && S.wk >= 0) {
    if (S.wkAt[0]) snprintf(a, sizeof a, "resets %s", S.wkAt); else strlcpy(a, "this week", sizeof a);
    if (S.proj >= 0) {
      snprintf(b, sizeof b, "proj %d%%, %d %s", S.proj, abs(S.plan), S.plan < 0 ? "under" : "over");
      cb = S.proj >= 100 ? col::CORAL : S.proj >= 85 ? col::AMBER : col::DIM;
    }
  }
  if (stale && i > 0 && a[0]) { snprintf(b, sizeof b, "usage %dm old", S.age); cb = col::AMBER; }
  text(s, ox, oy, r.x + r.w / 2, r.y + 12, a, &fonts::Font2, ca, middle_center);
  text(s, ox, oy, r.x + r.w / 2, r.y + 28, b, &fonts::Font2, cb, middle_center);
}

static void draw(Spr &s, int ox, int oy, const Rect &tile, int dx) {
  static const char *L[3] = {"context", "5 hours", "week"};
  int8_t v[3] = {S.ctx, S.s5h, S.wk};
  char b[48];
  for (int i = 0; i < 3; i++) {
    Rect r = {(int16_t)(GX[i] - 78), 34, 156, 114};
    if (!visible(r, tile, dx)) continue;
    int cx = GX[i] + dx, cy = RY;
    ring(s, ox, oy, cx, cy, RO, RI, v[i] < 0 ? 0 : sClaude[i].x / 100, col::CARD2, col::BG, claudeArc, nullptr);
    if (v[i] < 0) strcpy(b, "-"); else snprintf(b, sizeof b, "%d%%", (int)(sClaude[i].x + 0.5f));
    text(s, ox, oy, cx, cy - 4, b, &fonts::FreeSansBold18pt7b, col::TEXT, middle_center);
    text(s, ox, oy, cx, cy + 48, L[i], &fonts::FreeSansBold9pt7b, col::DIM, middle_center);
    if (i == 1 && S.reset >= 0) {                  // the 5-hour window: when it resets
      snprintf(b, sizeof b, "resets %d:%02d", S.reset / 60, S.reset % 60);
      text(s, ox, oy, cx, cy + 20, b, &fonts::Font2, col::CLAUDE, middle_center);
    }
  }
  for (int i = 0; i < 3; i++) {                    // the strip: what is behind each ring
    Rect r = {(int16_t)(GX[i] - 76), CELL_Y, 152, CELL_H};
    if (visible(r, tile, dx)) { r.x += dx; cell(s, ox, oy, r, i); }
  }
  if (visible(CL_STAGE, tile, dx)) stage(s, ox, oy, {(int16_t)(CL_STAGE.x + dx), CL_STAGE.y, CL_STAGE.w, CL_STAGE.h});
}

static void regions(Regions &out) {
  uint32_t h = 0;
  for (int i = 0; i < 3; i++) h = mixHash(h, (uint32_t)(sClaude[i].x * 4));
  h = mixHash(h, S.reset); h = mixHash(h, S.tok); h = mixHash(h, S.proj); h = mixHash(h, S.plan); h = mixHash(h, S.age >= 30 ? S.age : 0);
  h = mixHash(h, strHash(S.mdl)); h = mixHash(h, strHash(S.endAt)); h = mixHash(h, strHash(S.wkAt));
  out.add({8, 32, 464, 160}, mixHash(h, S.s5h));
  // the stage moves all the time (the minis breathe even idle): about 25 frames a second
  h = S.nagents;
  for (int i = 0; i < S.nagents; i++) h = mixHash(mixHash(h, strHash(S.agents[i].id)), S.agents[i].st);
  out.add(CL_STAGE, mixHash(h, now / 40));
}

static void animate() {
  int8_t cv[3] = {S.ctx, S.s5h, S.wk};
  for (int i = 0; i < 3; i++) sClaude[i].step(max(0, (int)cv[i]), dt, 5);
}

static void enter(int) { for (auto &c : sClaude) c.snap(0); }   // its rings sweep in from empty

static void tap(int x, int cy) {
  if (x >= CL_STAGE.x + 124 || cy < 140) return;   // Claude itself, on the stage
  demoMood = now < demoUntil ? (demoMood + 1) % 7 : (uint8_t)shownMood;
  if (now >= demoUntil) demoMood = (demoMood + 1) % 7;
  demoUntil = now + 6000;
  moodSince = now;
}

const Screen claudeScreen = {
  .name = "claude", .title = "Claude", .icon = "claude",
  .draw = draw, .regions = regions, .animate = animate, .enter = enter, .tap = tap,
};
