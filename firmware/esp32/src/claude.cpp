// CLAUDE: the three limits as rings, and a stage with the Claude Code mascot, in a mood from the usage, and a little
// one for every session
#include "mascot.h"
#include "ui_core.h"

static const Rect CL_STAGE = {8, 188, 464, 128};
static const Rect CL_TICK = {8, 152, 464, 26};          // the ticker, one row between the rings and the stage
static const int RY = 91, RO = 52, RI = 42;            // the rings' centre line and radii; the clock ring is 3-7 px outside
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

// Which session's context the first gauge shows: the one the user touched on the stage (for 30 s), else the newest.
static char selId[10];
static uint32_t selUntil;
static int selIdx() {
  if (!selId[0] || now >= selUntil) return -1;
  for (int i = 0; i < S.nagents; i++) if (!strcmp(S.agents[i].id, selId)) return i;
  return -1;
}
struct CtxView { int pct, tok, win, who; };        // who: the touched session's index (-1: the newest one)
static CtxView ctxView() {
  int w = selIdx();
  if (w >= 0) {                                    // its own, or nothing: never the newest session's under its name
    if (S.agents[w].win < 0) return {-2, 0, 0, w};   // still being read (an agent on another machine)
    if (S.agents[w].win == 0) return {-1, 0, 0, w};
    return {min(100, (S.agents[w].tok * 100 + S.agents[w].win / 2) / S.agents[w].win), S.agents[w].tok, S.agents[w].win, w};
  }
  return {S.ctx, S.tok, S.win, -1};
}

// Where each session stands on the stage. Up to 4: a row of big ones. Up to 6: a row where the sleeping ones take less
// room (and stand smaller), so the others keep theirs. More: a grid of four columns and two rows, smaller.
struct Slot { int16_t x, feet, w; uint8_t u; };
static void layout(Slot *sl, int n, const Rect &q) {
  const int X0 = q.x + 124, W = q.w - 124 - 8;
  if (n >= 7) {
    int cw = W / 4;
    for (int i = 0; i < n; i++) sl[i] = {(int16_t)(X0 + (i % 4) * cw + cw / 2), (int16_t)(q.y + (i / 4 ? 92 : 36)), (int16_t)cw, 2};
    return;
  }
  float tot = 0;
  for (int i = 0; i < n; i++) tot += agentMood(i) == Mood::Sleepy && n > 2 ? 0.7f : 1.0f;
  float unit = min(W / max(tot, 1.0f), 90.0f), x = X0 + (W - unit * tot) / 2;
  for (int i = 0; i < n; i++) {
    bool sleep = agentMood(i) == Mood::Sleepy && n > 2;
    float w = unit * (sleep ? 0.7f : 1.0f);
    sl[i] = {(int16_t)(x + w / 2), (int16_t)(q.y + 76), (int16_t)w, (uint8_t)(unit >= 54 && !(sleep && n > 4) ? 3 : 2)};
    x += w;
  }
}

static int slotAt(int x, int cy, const Rect &q) {   // the session under a touch (-1: none)
  Slot sl[8];
  int n = min((int)S.nagents, 8);
  layout(sl, n, q);
  for (int i = 0; i < n; i++)
    if (abs(x - sl[i].x) <= sl[i].w / 2 && cy >= sl[i].feet - 36 && cy <= sl[i].feet + 30) return i;
  return -1;
}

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
  if (!S.nagents) {
    text(s, ox, oy, q.x + 132, q.y + 52, "no Claude Code sessions running", &fonts::FreeSans9pt7b, col::DIM, middle_left);
    return;
  }
  Slot sl[8];
  int n = min((int)S.nagents, 8);
  layout(sl, n, q);
  for (int i = 0; i < n; i++) {
    uint32_t seed = agentSeed(i);                    // its colour and rhythm, from its id
    const auto &a = S.agents[i];
    uint16_t c = agentColor(i);
    int x = sl[i].x, feet = sl[i].feet, u = sl[i].u, top = feet - 10 * u;
    bool urgent = agentUrgent(i);
    Mood m = agentMood(i);
    if (a.st == AG_BUSY) x += (int)(sinf((now + seed % 5000) / (1700.0f + seed % 900)) * (u == 3 ? 3 : 2));   // wandering
    if (urgent) {                                    // waited long: hopping too
      float h = frac((now + seed % 700) / 1100.0f);
      if (h < 0.25f) feet -= (int)(sinf(h / 0.25f * 3.14159f) * 5);
    }
    mascot(s, ox, oy, x, feet, u, c, m, seed % 1000);
    if (a.st == AG_BUSY || a.st == AG_SHELL) {
      float period = a.st == AG_BUSY ? 333.0f : 900.0f;   // typing; slowly while a background command runs
      for (int k = 0; k < 3; k++) {
        float on = fmodf((now + seed % 1000) / period + k * 0.33f, 1.0f) < 0.5f ? 1 : 0.35f;
        s.fillRect(x - 7 + k * 6 + ox, top - 12 + oy, 3, 3, mix(col::CARD, c, on));
      }
    } else if (a.st == AG_WAIT) bang(s, ox, oy, x + 6, top - 16, false, urgent);
    // its subagents: a little one each, working beside its feet (as many as fit, then a count)
    if (a.sub) {
      int shown = min((int)a.sub, 4), subFeet = sl[i].feet + 16;
      int step = 14, x0 = sl[i].x - (shown - 1) * step / 2;
      for (int k = 0; k < shown; k++) {
        int jx = (int)(sinf((now + seed % 3000 + k * 700) / 520.0f) * 1.5f);
        mascot(s, ox, oy, x0 + k * step + jx, subFeet, 1, c, Mood::Focused, seed % 1000 + k * 37);
      }
      if (a.sub > shown) {
        char b[6];
        snprintf(b, sizeof b, "+%d", a.sub - shown);
        text(s, ox, oy, x0 + shown * step + 2, subFeet - 4, b, &fonts::Font0, col::DIM, middle_left);
      }
    }
    bool awake = m != Mood::Sleepy;
    char name[12];                                   // as much of the project's name as fits its slot (6 px a letter)
    int fit = min((int)sizeof name - 1, max(2, (sl[i].w - 4) / 6));
    strlcpy(name, a.name, fit + 1);
    if ((int)strlen(a.name) > fit && fit > 1) name[fit - 1] = '.';
    uint16_t nc = a.st == AG_WAIT ? (urgent ? col::CORAL : col::AMBER) : awake ? col::TEXT : col::DIM;
    int ny = sl[i].feet + (n >= 7 ? 26 : 24);
    text(s, ox, oy, sl[i].x, ny, name, &fonts::Font0, nc, middle_center);
    if (i == selIdx()) s.fillRect(sl[i].x - min((int)sl[i].w, 60) / 2 + 3 + ox, ny + 8 + oy, min((int)sl[i].w, 60) - 6, 2, c);   // whose context the gauge shows
  }
}


// The context as /context draws it: a field of cells, each a share of the window. Used ones are filled (peach to coral
// as it fills, the newest breathing, a glint running over them), free ones are corner brackets, and the last ones, where
// Claude Code starts compacting, carry a cross.
static void ctxGrid(Spr &s, int ox, int oy, int cx, float pct, bool loading) {
  const int COLS = 10, ROWS = 5, N = COLS * ROWS, P = 14, X0 = cx - COLS * P / 2, Y0 = 62, FULL = N * 92 / 100;
  float used = pct * N / 100;
  int whole = (int)used;
  float glint = fmodf(now / 55.0f, N + 24) - 6;
  for (int k = 0; k < N; k++) {
    int x = X0 + (k % COLS) * P + 2 + ox, y = Y0 + (k / COLS) * P + 2 + oy;
    if (loading) {                                    // a wave of light over the empty field, row after row
      float d = fabsf(fmodf(now / 45.0f, N + 12) - 6 - k);
      float g = d < 5 ? 1 - d / 5 : 0;
      uint16_t c = mix(mix(col::CARD, col::DIM, 0.5f), col::CLAUDE, g);
      s.fillRect(x + 1, y + 1, 8, 8, mix(col::CARD, col::CLAUDE, g * 0.8f));
      s.drawRect(x, y, 10, 10, c);
      continue;
    }
    if (k < whole || (k == whole && used - whole > 0.05f)) {
      float part = k < whole ? 1 : used - whole;
      uint16_t c = claudeArc((k + 0.5f) / N, nullptr);
      float gl = 1 - fabsf(k - glint) / 2.5f;
      if (gl > 0) c = mix(c, col::TEXT, 0.45f * gl);
      if (k == whole || k == whole - 1) c = mix(c, col::TEXT, 0.18f + 0.18f * wave((float)now, 1400));   // the newest breathes
      s.fillRect(x + 1, y + 1, 8, 8, mix(col::CARD2, c, 0.35f + 0.65f * part));
      s.fillRect(x, y + 3, 10, 4, mix(col::CARD2, c, 0.35f + 0.65f * part));
      s.fillRect(x + 3, y, 4, 10, mix(col::CARD2, c, 0.35f + 0.65f * part));
    } else {
      uint16_t c = mix(col::CARD, col::DIM, k >= FULL ? 0.85f : 0.62f);
      s.drawFastHLine(x, y, 3, c); s.drawFastHLine(x + 7, y, 3, c); s.drawFastHLine(x, y + 9, 3, c); s.drawFastHLine(x + 7, y + 9, 3, c);
      s.drawFastVLine(x, y, 3, c); s.drawFastVLine(x + 9, y, 3, c); s.drawFastVLine(x, y + 7, 3, c); s.drawFastVLine(x + 9, y + 7, 3, c);
      if (k >= FULL) { s.drawLine(x + 3, y + 3, x + 6, y + 6, c); s.drawLine(x + 6, y + 3, x + 3, y + 6, c); }
    }
  }
}

// ---- the clock rings and the pace ----
// Around the 5-hour and week rings runs a thinner one that is the time left to the reset: full when the window opens and
// emptying toward the reset (in segments of an hour, or of a day), its head pulsing once a second. Inside, a tick marks
// where an even spend would be by now; when the arc is ahead of it (the budget goes faster than the time passes) coral
// dots run from the arc's head to where it ends up, and the number's second line alternates the countdown with the
// time to the limit: "full in 1h40m" with 4 days to go says it all.
static float timeLeft(int i) {                      // seconds to the 5-hour window's end / the week's reset (-1: unknown)
  int32_t v = i == 0 ? S.rs : S.ws;
  if (v < 0) return i == 0 && S.reset >= 0 ? S.reset * 60.0f : -1;
  return max(0.0f, v - (now - S.slowAt) / 1000.0f);
}
struct Pace { bool ok, over; float gone, p, toFull; };   // gone: % of the period passed; p: use over gone; toFull: seconds
static Pace paceOf(float used, float rem, float total, float minGone) {
  Pace k = {false, false, 0, 0, -1};
  if (rem < 0 || used < 0) return k;
  float el = total - rem;
  k.gone = 100 * el / total;
  if (k.gone < minGone || used <= 0) return k;
  k.ok = true; k.p = used / k.gone;
  k.toFull = used < 100 ? (100 - used) * el / used : 0;
  k.over = k.p > 1.0f && used < 100 && k.toFull < rem;
  return k;
}
static const float T5H = 5 * 3600.0f, TWK = 7 * 86400.0f;
static Pace pace(int i) { return i == 0 ? paceOf(S.s5h, timeLeft(0), T5H, 5) : paceOf(S.wk, timeLeft(1), TWK, 3); }

static void fmtLeft(char *b, size_t n, float s) {   // 4d 03h | 3:42:15 | 42:15
  int t = (int)s;
  if (t >= 86400) snprintf(b, n, "%dd %02dh", t / 86400, t % 86400 / 3600);
  else if (t >= 3600) snprintf(b, n, "%d:%02d:%02d", t / 3600, t % 3600 / 60, t % 60);
  else snprintf(b, n, "%d:%02d", t / 60, t % 60);
}
static void fmtShort(char *b, size_t n, float s) {  // 4d 3h | 1h40m | 42m
  int t = (int)s;
  if (t >= 86400) snprintf(b, n, "%dd %dh", t / 86400, t % 86400 / 3600);
  else if (t >= 3600) snprintf(b, n, "%dh%02dm", t / 3600, t % 3600 / 60);
  else snprintf(b, n, "%dm", t / 60);
}

// The ticker: one row under the rings that rotates through what is behind their numbers, a fact at a time (fading in
// and out, a thin line counting down to the next, a dot for each). Numbers the PC could not read leave their fact out;
// usage numbers that stopped being fetched say so first, in amber, instead of looking current.
struct Fact { char lab[10]; char val[52]; uint16_t c; };
static int facts(Fact *f) {
  int n = 0;
  auto add = [&](const char *lab, uint16_t c) -> Fact & {
    Fact &x = f[n++];
    strlcpy(x.lab, lab, sizeof x.lab); x.c = c; x.val[0] = 0;
    return x;
  };
  if (S.age >= 30) snprintf(add("USAGE", col::AMBER).val, 52, "last fetched %dm ago, the numbers may be old", S.age);
  if (S.s5h >= 0) {
    Pace k = pace(0);
    uint16_t c = k.p > 1.4f ? col::CORAL : k.p > 1.0f ? col::AMBER : col::TEAL;
    if (timeLeft(0) >= 0) {
      Fact &x = add("5 HOURS", c);
      char d[12], e[12];
      fmtShort(d, sizeof d, timeLeft(0));
      if (k.over) { fmtShort(e, sizeof e, k.toFull); snprintf(x.val, 52, "full in %s, %s before the window ends", e, d); x.c = col::CORAL; }
      else {
        int n2 = snprintf(x.val, 52, "%s left%s%s", d, S.endAt[0] ? ", ends " : "", S.endAt);
        if (k.ok) snprintf(x.val + n2, 52 - n2, ", %.1fx the pace", k.p);
      }
    } else strlcpy(add("5 HOURS", col::DIM).val, "no window open, it starts with your next prompt", 52);
  }
  if (S.wk >= 0) {
    Pace k = pace(1);
    uint16_t c = k.over || S.proj >= 100 ? col::CORAL : S.proj >= 85 || k.p > 1.0f ? col::AMBER : col::TEAL;
    Fact &x = add("WEEK", c);
    char d[12], e[12];
    if (timeLeft(1) >= 0) fmtShort(d, sizeof d, timeLeft(1)); else d[0] = 0;
    if (k.over) { fmtShort(e, sizeof e, k.toFull); snprintf(x.val, 52, "full in %s, %s before the reset", e, d); }
    else {
      int n2 = S.wkAt[0] ? snprintf(x.val, 52, "resets %s", S.wkAt) : 0;
      if (d[0]) n2 += snprintf(x.val + n2, 52 - n2, "%s%s left", n2 ? ", " : "", d);
      if (S.proj >= 0) snprintf(x.val + n2, 52 - n2, "%sheading for %d%%", n2 ? ", " : "", S.proj);
    }
  }
  if (S.ctx >= 0 && S.win > 0) {
    Fact &x = add("CONTEXT", S.ctx >= 85 ? col::CORAL : S.ctx >= 70 ? col::AMBER : col::CLAUDE);
    int n2 = S.win >= 1000 ? snprintf(x.val, 52, "%dk of %dM tokens", S.tok, S.win / 1000) : snprintf(x.val, 52, "%dk of %dk tokens", S.tok, S.win);
    if (S.mdl[0]) snprintf(x.val + n2, 52 - n2, ", %s", S.mdl);
  }
  Tally t = tally();
  if (S.nagents) {
    Fact &x = add("SESSIONS", t.waiting ? col::AMBER : col::CLAUDE);
    int n2 = snprintf(x.val, 52, "%d running", S.nagents);
    if (t.working) n2 += snprintf(x.val + n2, 52 - n2, ", %d working", t.working);
    if (t.waiting) snprintf(x.val + n2, 52 - n2, ", %d waiting for you", t.waiting);
    else if (t.awake) snprintf(x.val + n2, 52 - n2, ", %d awake", t.awake);
  }
  return n;
}

static const uint32_t FACT_MS = 4000, FADE_MS = 320;
static void ticker(Spr &s, int ox, int oy, const Rect &r) {
  card(s, ox, oy, r, col::CARD, 10);
  Fact f[5];
  int n = facts(f);
  if (!n) return;
  uint32_t slot = now / FACT_MS, ph = now % FACT_MS;
  const Fact &k = f[slot % n];
  float a = ph < FADE_MS ? ph / (float)FADE_MS : ph > FACT_MS - FADE_MS ? (FACT_MS - ph) / (float)FADE_MS : 1;
  int cy = r.y + r.h / 2 - 1;
  uint16_t lc = mix(col::CARD, k.c, a), vc = mix(col::CARD, col::TEXT, a);
  s.fillSmoothCircle(r.x + 14 + ox, cy + oy, 3, lc);
  text(s, ox, oy, r.x + 24, cy, k.lab, &fonts::Font2, lc, middle_left);
  text(s, ox, oy, r.x + 24 + 66, cy, k.val, &fonts::Font2, vc, middle_left);
  for (int i = 0; i < n; i++)                           // which fact, and the next one's countdown below
    s.fillSmoothCircle(r.x + r.w - 14 - (n - 1 - i) * 9 + ox, cy + oy, i == (int)(slot % n) ? 2.5f : 1.5f,
                       i == (int)(slot % n) ? k.c : col::CARD2);
  s.fillRect(r.x + 12 + ox, r.y + r.h - 3 + oy, (int)((r.w - 24) * ph / (float)FACT_MS), 1, mix(col::CARD, k.c, 0.6f));
}

static uint16_t clockArc(float, void *c) { return *(uint16_t *)c; }

static void clockRing(Spr &s, int ox, int oy, int cx, int cy, int i) {
  float rem = timeLeft(i), total = i == 0 ? T5H : TWK;
  if (rem < 0) return;
  const int N = i == 0 ? 20 : 14;                   // a dash is 15 minutes of the 5 hours, 12 hours of the week
  float e = 1 - min(1.0f, rem / total) , pos = e * N;
  int cur = min(N - 1, (int)pos);
  uint16_t c = rem < 600 && i == 0 ? col::CORAL : rem < 3600 && i == 0 ? col::AMBER : rem < 86400 && i == 1 ? col::AMBER : col::TEAL;
  const float R = RO + 5, GAP = 1.6f, K = 0.0174533f;
  auto pt = [&](float deg, float &x, float &y) { x = cx + ox + cosf((135 + deg) * K) * R; y = cy + oy + sinf((135 + deg) * K) * R; };
  float x0, y0, x1, y1, w = 270.0f / N;
  for (int k = 0; k < N; k++) {
    float a0 = k * w + GAP, a1 = (k + 1) * w - GAP;
    if (k < cur) {                                  // time that has passed: the dash rests, a small dim dot
      pt((a0 + a1) / 2, x0, y0);
      s.fillSmoothCircle(x0, y0, 1.2f, mix(col::CARD, col::DIM, 0.45f));
      continue;
    }
    uint16_t dc = c;
    if (k == cur) {                                 // the one running: what is left of it, shrinking, breathing
      a0 = max(a0, pos * w);
      dc = mix(c, col::TEXT, 0.35f + 0.35f * wave((float)now, 1000));
      if (a1 - a0 < 1.5f) a0 = a1 - 1.5f;
    }
    pt(a0, x0, y0); pt(a1, x1, y1);
    s.drawWideLine(x0, y0, x1, y1, k == cur ? 2.4f : 2.0f, dc);
  }
}

static void paceRing(Spr &s, int ox, int oy, int cx, int cy, int i) {
  clockRing(s, ox, oy, cx, cy, i);
  float used = i == 0 ? S.s5h : S.wk, rem = timeLeft(i);
  Pace k = pace(i);
  uint16_t c = k.p > 1.4f ? col::CORAL : k.p > 1.0f ? col::AMBER : i == 0 ? col::CLAUDE : col::TEAL;
  char b[24];
  auto at = [&](float pct, float r, float &x, float &y) {
    float a = (135 + pct * 2.7f) * 0.0174533f;
    x = cx + cosf(a) * r + ox; y = cy + sinf(a) * r + oy;
  };
  float x, y, x2, y2;
  if (k.ok) {
    if (k.p > 1.0f && used < 100) {                              // the ghost: from the head to where it ends up
      float end = min(100.0f, used / k.gone * 100), head = sClaude[i + 1].x;
      for (float g = head + 4; g < end; g += 3.4f) {
        float ph = frac((now / 900.0f) - (g - head) / 60.0f);
        at(g, (RO + RI) / 2, x, y);
        s.fillSmoothCircle(x, y, 1.6f + 1.2f * (1 - ph), mix(col::CARD2, col::CORAL, 0.25f + 0.75f * (1 - ph)));
      }
    }
  }
  if (k.over && (now / 3000) % 2) {
    char d[12];
    fmtShort(d, sizeof d, k.toFull);
    snprintf(b, sizeof b, "full %s", d);
    text(s, ox, oy, cx, cy + 16, b, &fonts::Font2, col::CORAL, middle_center);
  } else {
    fmtLeft(b, sizeof b, rem);
    if (rem < 86400 && (int)rem % 2) for (char *p = b; *p; p++) if (*p == ':') *p = ' ';   // the colons blink
    text(s, ox, oy, cx, cy + 16, b, &fonts::Font2, c, middle_center);
  }
}

static void draw(Spr &s, int ox, int oy, const Rect &tile, int dx) {
  static const char *L[3] = {"context", "5 hours", "week"};
  int8_t v[3] = {S.ctx, S.s5h, S.wk};
  char b[48];
  for (int i = 0; i < 3; i++) {
    Rect r = {(int16_t)(GX[i] - 78), 30, 156, 120};
    if (!visible(r, tile, dx)) continue;
    int cx = GX[i] + dx, cy = RY;
    if (i == 0) {                                  // the context: cells, not a ring
      CtxView v = ctxView();
      if (v.pct == -2) {                           // loading: dots count up in the header
        ctxGrid(s, ox, oy, cx, 0, true);
        static const char *D[4] = {"reading", "reading.", "reading..", "reading..."};
        text(s, ox, oy, cx - 70, 44, D[(now / 350) % 4], &fonts::FreeSansBold9pt7b, col::CLAUDE, middle_left);
      } else if (v.pct < 0) {
        ctxGrid(s, ox, oy, cx, 0, false);
        text(s, ox, oy, cx - 70, 44, "no data", &fonts::FreeSansBold9pt7b, col::DIM, middle_left);
      }
      else {
        ctxGrid(s, ox, oy, cx, sClaude[0].x, false);
        snprintf(b, sizeof b, "%d%%", (int)(sClaude[0].x + 0.5f));
        text(s, ox, oy, cx - 70, 44, b, &fonts::FreeSansBold12pt7b, col::TEXT, middle_left);
        if (v.win > 0) {
          if (v.win >= 1000) snprintf(b, sizeof b, "%dk of %dM", v.tok, v.win / 1000); else snprintf(b, sizeof b, "%dk of %dk", v.tok, v.win);
          text(s, ox, oy, cx + 70, 45, b, &fonts::Font2, col::DIM, middle_right);
        }
      }
      if (v.who >= 0) text(s, ox, oy, cx, cy + 50, S.agents[v.who].name, &fonts::FreeSansBold9pt7b, agentColor(v.who), middle_center);
      else text(s, ox, oy, cx, cy + 50, L[0], &fonts::FreeSansBold9pt7b, col::DIM, middle_center);
      continue;
    }
    ring(s, ox, oy, cx, cy, RO, RI, v[i] < 0 ? 0 : sClaude[i].x / 100, col::CARD2, col::BG, claudeArc, nullptr);
    if (v[i] < 0) strcpy(b, "-"); else snprintf(b, sizeof b, "%d%%", (int)(sClaude[i].x + 0.5f));
    text(s, ox, oy, cx, cy - 8, b, &fonts::FreeSansBold18pt7b, col::TEXT, middle_center);
    text(s, ox, oy, cx, cy + 50, L[i], &fonts::FreeSansBold9pt7b, col::DIM, middle_center);
    if (i == 1 && S.s5h >= 0 && timeLeft(0) >= 0) paceRing(s, ox, oy, cx, cy, 0);
    if (i == 2 && S.wk >= 0 && timeLeft(1) >= 0) paceRing(s, ox, oy, cx, cy, 1);
  }
  if (visible(CL_TICK, tile, dx)) ticker(s, ox, oy, {(int16_t)(CL_TICK.x + dx), CL_TICK.y, CL_TICK.w, CL_TICK.h});
  if (visible(CL_STAGE, tile, dx)) stage(s, ox, oy, {(int16_t)(CL_STAGE.x + dx), CL_STAGE.y, CL_STAGE.w, CL_STAGE.h});
}

static void regions(Regions &out) {
  uint32_t h = 0;
  for (int i = 0; i < 3; i++) h = mixHash(h, (uint32_t)(sClaude[i].x * 4));
  h = mixHash(h, S.reset); h = mixHash(h, S.tok); h = mixHash(h, selIdx() + 1); h = mixHash(h, ctxView().tok); h = mixHash(h, S.proj); h = mixHash(h, S.plan); h = mixHash(h, S.age >= 30 ? S.age : 0);
  h = mixHash(h, strHash(S.mdl)); h = mixHash(h, strHash(S.endAt)); h = mixHash(h, strHash(S.wkAt));
  out.add({8, 32, 464, 118}, mixHash(mixHash(h, S.s5h), now / 70));   // the glint, the pulses and the clock rings
  h = mixHash(S.age >= 30, S.s5h); h = mixHash(h, S.wk); h = mixHash(h, S.ctx); h = mixHash(h, S.nagents); h = mixHash(h, S.reset);
  out.add(CL_TICK, mixHash(h, now / 60));              // fades and counts down: about 16 frames a second
  // the stage moves all the time (the minis breathe even idle): about 25 frames a second
  h = S.nagents;
  for (int i = 0; i < S.nagents; i++) h = mixHash(mixHash(h, strHash(S.agents[i].id)), S.agents[i].st);
  out.add(CL_STAGE, mixHash(h, now / 40));
}

static void animate() {
  int8_t cv[3] = {(int8_t)ctxView().pct, S.s5h, S.wk};
  for (int i = 0; i < 3; i++) sClaude[i].step(max(0, (int)cv[i]), dt, 5);
}

static void enter(int) { for (auto &c : sClaude) c.snap(0); }   // its rings sweep in from empty

static void tap(int x, int cy) {
  if (cy < CL_STAGE.y) { selId[0] = 0; return; }       // the gauges: back to the newest session
  int i = slotAt(x, cy, CL_STAGE);
  if (i >= 0) {                                        // a session: its context on the first gauge (again: let go)
    if (i == selIdx()) selId[0] = 0;
    else { strlcpy(selId, S.agents[i].id, sizeof selId); selUntil = now + 30000; }
    return;
  }
  if (x >= CL_STAGE.x + 124) return;
  demoMood = now < demoUntil ? (demoMood + 1) % 7 : (uint8_t)shownMood;   // Claude itself: its moods, one tap at a time
  if (now >= demoUntil) demoMood = (demoMood + 1) % 7;
  demoUntil = now + 6000;
  moodSince = now;
}

const Screen claudeScreen = {
  .name = "claude", .title = "Claude", .icon = "claude",
  .draw = draw, .regions = regions, .animate = animate, .enter = enter, .tap = tap,
};
