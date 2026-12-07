// The frame: read the model, take touches, step the animations, repaint what changed. Every screen is an entry of
// SCREENS, in its own file; ui_core.h is what they share.
#include "ui.h"
#include "ui_core.h"
#include "video.h"

// ============================================================================================================
// state
// ============================================================================================================

Metrics M; Slow S;
bool hasM;
static uint32_t linkAt;
Note notes[MAX_NOTES]; uint8_t nnotes; static uint32_t notesGen = ~0u;
Page page;
static uint8_t npages; static uint32_t pagesGen = ~0u;
static char pageIds[MAX_PAGES][ID_LEN]; static uint16_t pageShow[MAX_PAGES];
char host[24];

uint32_t now; static uint32_t frameT;
float dt;

static const Screen *const SCREENS[] = {&homeScreen, &coresScreen, &procsScreen, &memScreen, &gpuScreen, &aiScreen, &netScreen,
                                        &diskScreen, &dockerScreen, &claudeScreen, &agentsScreen, &clockScreen, &settingsScreen, &insightScreen};
static_assert(sizeof SCREENS / sizeof *SCREENS == SC_BUILTIN, "one entry per SC_ id, in that order");
const Screen &screenOf(int sc) { return sc < SC_BUILTIN ? *SCREENS[sc] : pageScreen; }

int screen = SC_HOME, nscreens = SC_BUILTIN;
int trFrom = -1; uint32_t trT0; static int trDir;
static bool trVert;                              // the slide is down / up (Overview <-> Insight), not sideways
static uint32_t lastTouch, lastRotate;
// scrolling: any screen whose content is taller than the space under the header (swipe up / down)
static Spring scroll; static float scrollTo, trScroll;
uint16_t fps; uint32_t busyShown;
static uint16_t fpsCount, loops; static uint32_t fpsT, busyMs, worst;

bool fullRepaint = true;
bool pinned;
bool linkLive() { return hasM && now - linkAt < 5000; }

// ============================================================================================================
// scrolling
// ============================================================================================================

// how tall a screen's content is, from the header down: taller than the space there, it scrolls
static int contentH(int sc) { const Screen &s = screenOf(sc); return s.height ? s.height() : H - HDR; }
static float maxScroll() { return fmaxf(0, contentH(screen) - (H - HDR)); }

// a screen drawn scrolled up by sy: the tile it is drawn into moves down the content instead
static void drawScrolled(Spr &s, int ox, int oy, const Rect &tile, int sc, int dx, int sy) {
  Rect t = tile; t.y += sy;
  screenOf(sc).draw(s, ox, oy - sy, t, dx);
  float mx = fmaxf(0, contentH(sc) - (H - HDR));
  if (screenOf(sc).paged && dx == 0) {           // its pages: a dot for each down the right edge
    for (int i = 0; i < contentH(sc) / PAGE_H; i++) {
      bool on = fabsf(sy - i * PAGE_H) < PAGE_H / 2;
      s.fillSmoothCircle(W - 8 + ox, H / 2 - 14 + i * 14 + oy, on ? 3.5f : 2.5f, on ? col::CYAN : col::FAINT);
    }
  } else if (mx > 0 && dx == 0) {                // the scroll bar
    int track = H - HDR - 12, len = max(24, (int)(track * (H - HDR) / (float)contentH(sc)));
    int pos = HDR + 6 + (int)((track - len) * (sy / mx));
    roundBox(s, ox, oy, W - 6, HDR + 6, 4, track, 2, col::CARD);
    roundBox(s, ox, oy, W - 6, pos, 4, len, 2, col::DIM);
  }
}

// ============================================================================================================
// painting
// ============================================================================================================

static void layerScreen(Spr &s, int ox, int oy, const Rect &tile, void *) {
  if (!tile.overlaps(CONTENT)) return;
  if (!linkLive()) { waitScreen(s, ox, oy, tile); return; }
  if (trFrom >= 0) {
    float p = easeInOut((now - trT0) / (float)TR_MS);
    if (trVert) {                                // the old screen moves up (or down) out, the new one follows it in
      int off = (int)(p * (H - HDR));
      drawScrolled(s, ox, oy, tile, trFrom, 0, (int)trScroll + trDir * off);
      drawScrolled(s, ox, oy, tile, screen, 0, trDir * (off - (H - HDR)));
    } else {
      int off = (int)(p * W) * trDir;
      drawScrolled(s, ox, oy, tile, trFrom, -off, (int)trScroll);
      drawScrolled(s, ox, oy, tile, screen, W * trDir - off, 0);
    }
  } else drawScrolled(s, ox, oy, tile, screen, 0, (int)scroll.x);
}

static Layer layers[3] = {layerScreen, drawHeader, drawNote};
static void *ctxs[3] = {nullptr, nullptr, nullptr};
static bool painted;
void repaint(const Rect &r) { paint(r, col::BG, layers, ctxs, 3); painted = true; }

static uint32_t lastHdr, lastWait;
// Every minute the whole panel is painted again, a band a frame (each frame costs a band more, not a whole frame):
// whatever a partial paint left wrong (a glitch on the bus, a stray line) is repaired, and painting the same pixels
// again shows nothing.
static const int SWEEP_BAND = 32;
static const uint32_t SWEEP_EVERY = 60000;
static uint32_t sweepAt; static int sweepY = -1;
static uint32_t regS[12]; static int regN, regScreen = -2;

static void paintAll() {
  uint32_t t0 = millis();
  painted = false;
  if (fullRepaint) {
    repaint({0, 0, W, H});
    fullRepaint = false;
    sweepAt = now; sweepY = -1;
    lastHdr = headerSig(); noteSync();
    regScreen = -2;
  }
  uint32_t hs = headerSig();
  if (hs != lastHdr) { repaint({0, 0, W, HDR}); lastHdr = hs; }
  if (!linkLive()) {
    uint32_t ws = now / 33;
    if (ws != lastWait) { repaint(CONTENT); lastWait = ws; }
    regScreen = -2;
  } else if (trFrom >= 0) {
    repaint(CONTENT);
    if (now - trT0 >= TR_MS) { trFrom = -1; regScreen = -2; }
  } else {
    const Screen &sc = screenOf(screen);
    Regions rg;
    sc.regions(rg);
    if (maxScroll() > 0) {                        // regions are in content coordinates: repaint the whole screen
      uint32_t all = (uint32_t)scroll.x;
      for (int i = 0; i < rg.n; i++) all = mixHash(all, rg.sig[i]);
      rg.r[0] = CONTENT; rg.sig[0] = all; rg.n = 1;
    }
    bool fresh = regScreen != screen || rg.n != regN;
    if (sc.paintParts) sc.paintParts(fresh);
    for (int i = 0; i < rg.n; i++) if (fresh || rg.sig[i] != regS[i]) repaint(rg.r[i]);
    memcpy(regS, rg.sig, sizeof regS); regN = rg.n; regScreen = screen;
  }
  noteRepaint();
  if (sweepY < 0 && now - sweepAt >= SWEEP_EVERY) sweepY = 0;
  if (sweepY >= 0 && trFrom < 0) {               // a slide repaints the content anyway: the sweep waits for it
    repaint({0, (int16_t)sweepY, W, (int16_t)min(SWEEP_BAND, H - sweepY)});
    sweepY += SWEEP_BAND;
    if (sweepY >= H) { sweepY = -1; sweepAt = now; }
  }
  if (painted) { fpsCount++; busyMs += millis() - t0; }
}

// ============================================================================================================
// input
// ============================================================================================================

void goTo(int sc, int dir) {
  if (sc == screen || sc < 0 || sc >= nscreens) return;
  trVert = (sc == SC_INSIGHT && screen == SC_HOME) || (sc == SC_HOME && screen == SC_INSIGHT);
  trFrom = screen; screen = sc; trT0 = now; trDir = dir;
  trScroll = scroll.x; scroll.snap(0); scrollTo = 0;
  if (screenOf(sc).enter) screenOf(sc).enter(sc);
}

static void onTap(int x, int y, bool longPress) {
  if (noteTap(x, y, longPress)) return;
  if (y < HDR) {
    if (longPress) { touchCalibrate(); fullRepaint = true; }
    else if (x < 40) goTo(SC_HOME, -1);           // the home button
    else if (x < 220) pinned = !pinned;           // the title: pin this screen (nothing moves it by itself) or not
    else if (x > W - 140) { cfg.fps = !cfg.fps; saveCfg(); }
    return;
  }
  const Screen &sc = screenOf(screen);
  int cy = y + (int)scroll.x;
  if (sc.tap) { sc.tap(x, cy); return; }
  for (int i = 0; i < sc.nleads; i++)
    if (sc.leads[i].r.hit(x, cy)) { int to = sc.leads[i].to; goTo(to, to > screen ? 1 : -1); return; }
}

static void onSwipe(int dx, int y0) {
  if (noteSwipe(y0)) return;
  int to = (screen == SC_INSIGHT ? SC_HOME : screen) + (dx < 0 ? 1 : -1);   // Insight hangs under the Overview
  if (to == SC_INSIGHT) to += dx < 0 ? 1 : -1;
  if (to < 0) to = nscreens - 1;
  if (to >= nscreens) to = 0;
  goTo(to, dx < 0 ? 1 : -1);
}

static void pollTouch() {
  static uint32_t last, t0; static bool down; static int16_t x0, y0, x1, y1; static bool longSent;
  if (now - last < 20) return;
  last = now;
  int16_t x, y;
  bool d;
  static uint32_t fakeT0; static bool faking;      // a virtual finger from the PC: pressed, moving, then lifted
  if (fakeTouch.pending) { fakeTouch.pending = false; faking = true; fakeT0 = now; }
  if (faking) {
    float p = clamp01((now - fakeT0) / (float)fakeTouch.ms);
    x = fakeTouch.x + fakeTouch.dx * p; y = fakeTouch.y + fakeTouch.dy * p;
    d = now - fakeT0 < fakeTouch.ms;
    if (!d) faking = false;
  } else d = touchRead(x, y);
  if (d) {
    lastTouch = now;
    if (!down) { down = true; longSent = false; t0 = now; x0 = x1 = x; y0 = y1 = y; return; }
    x1 = x; y1 = y;
    if (!longSent && now - t0 > 700 && abs(x1 - x0) < 20 && abs(y1 - y0) < 20) { longSent = true; onTap(x0, y0, true); }
    return;
  }
  if (!down) return;
  down = false;
  noteRelease();
  if (longSent) return;
  int dx = x1 - x0, dy = y1 - y0;
  // on a notice: a sideways swipe shows the next one, anything else dismisses it (a resistive panel jitters as the
  // finger lifts, so a tap there must not fall between a tap and a swipe, nor scroll the screen under it)
  if (noteHit(x0, y0)) {
    if (abs(dx) > 60 && abs(dx) > abs(dy)) noteSwipe(y0);
    else noteTap(x0, y0, false);
    return;
  }
  if (abs(dy) > 40 && abs(dy) > abs(dx) && ((screen == SC_HOME && dy < 0) || (screen == SC_INSIGHT && dy > 0))) {
    goTo(screen == SC_HOME ? SC_INSIGHT : SC_HOME, dy < 0 ? 1 : -1);          // swipe up on the Overview: what is going on under it
    return;
  }
  if (abs(dy) > 40 && abs(dy) > abs(dx) && maxScroll() > 0) {   // scroll a tall screen
    if (screenOf(screen).paged)                                  // a page at a time
      scrollTo = constrain(roundf(scrollTo / PAGE_H) + (dy < 0 ? 1 : -1), 0, contentH(screen) / PAGE_H - 1) * PAGE_H;
    else scrollTo = constrain(scrollTo - dy * 1.6f, 0.0f, maxScroll());
    return;
  }
  if (abs(dx) > 60 && abs(dx) > abs(dy)) onSwipe(dx, y0);
  else if (abs(dx) < 25 && abs(dy) < 25) onTap(x0, y0, false);
}

// ============================================================================================================
// the frame
// ============================================================================================================

static void readModel() {
  xSemaphoreTake(modelLock, portMAX_DELAY);
  M = model.m; S = model.s; hasM = model.hasM; linkAt = model.linkAt;
  strlcpy(host, model.host, sizeof host);
  bool notesChanged = model.notesGen != notesGen;
  if (notesChanged) { memcpy(notes, model.notes, sizeof notes); nnotes = model.nnotes; notesGen = model.notesGen; }
  bool pagesChanged = model.pagesGen != pagesGen;
  int jump = -1;
  if (pagesChanged) {
    pagesGen = model.pagesGen;
    for (int i = 0; i < model.npages; i++) {     // a page pushed with --show comes on screen
      bool known = false;
      for (int k = 0; k < npages; k++) if (!strcmp(pageIds[k], model.pages[i].id)) { known = true; if (model.pages[i].show != pageShow[k]) jump = i; }
      if (!known && model.pages[i].show) jump = i;
    }
    npages = model.npages;
    for (int i = 0; i < npages; i++) { strlcpy(pageIds[i], model.pages[i].id, sizeof pageIds[0]); pageShow[i] = model.pages[i].show; }
    if (screen >= SC_BUILTIN) {                   // the page on screen: refresh it, or leave if it went away
      int at = -1;
      for (int i = 0; i < npages; i++) if (!strcmp(model.pages[i].id, page.id)) at = i;
      if (at >= 0) { page = model.pages[at]; screen = SC_BUILTIN + at; }
      else screen = -1;
    }
  }
  xSemaphoreGive(modelLock);
  nscreens = SC_BUILTIN + npages;
  if (screen < 0) { screen = SC_HOME; fullRepaint = true; }
  if (pagesChanged && screen >= SC_BUILTIN) layoutPage();
  if (jump >= 0) goTo(SC_BUILTIN + jump, 1);
  if (notesChanged) noteListChanged();
}

static void animate() {   // every screen's springs move whichever is on: a screen arrives already settled
  for (const Screen *s : SCREENS) if (s->animate) s->animate();
  pageScreen.animate();
  scroll.step(scrollTo, dt, 10);
  noteAnimate();
}

// ============================================================================================================
// the local AI comes on screen while it works
// ============================================================================================================

// A local model reading a prompt or writing for followMs() in a row brings the Local AI screen; once it has been quiet
// for a while, the screen it left comes back (unless the user touched the screen since). Once per burst of work: a
// user who leaves it while it works is not pulled back. Never while pinned, or a notice is up.
static uint32_t aiRunT0, aiLastT, aiMovedAt;     // since when it works without a break; when it last worked
static int aiBack = -1;                           // the screen it came from (-1: it did not move us)
static bool aiBurst, aiHadSay;                    // a burst of work is on; it moved us already (or found us there)
static const uint32_t AI_QUIET = 20000;           // quiet this long, the burst is over

static void followAI() {
  bool working = linkLive() && S.ai && (S.aiPh == 1 || S.aiPh == 2);   // the PC holds the phase between log lines
  if (working) { if (!aiRunT0) aiRunT0 = now; aiLastT = now; aiBurst = true; }
  else aiRunT0 = 0;
  if (aiBurst && !working && now - aiLastT > AI_QUIET) {   // over: back where it was
    if (aiBack >= 0 && screen == SC_AI && !pinned && lastTouch < aiMovedAt && trFrom < 0) goTo(aiBack, aiBack > screen ? 1 : -1);
    aiBurst = aiHadSay = false; aiBack = -1;
  }
  if (!aiRunT0 || aiHadSay || pinned || !followMs() || trFrom >= 0 || noteShowing()) return;
  if (screen == SC_AI) { aiHadSay = true; return; }
  if (now - aiRunT0 < followMs() || now - lastTouch < 5000) return;   // not while a finger is on the screen
  aiHadSay = true; aiBack = screen; aiMovedAt = now;
  goTo(SC_AI, SC_AI > screen ? 1 : -1);
}
static bool aiHolds() { return aiBack >= 0 && aiBurst && screen == SC_AI; }   // idle rotation must not take it away

void uiBegin() {
  chartsBegin();
  cfgLoad();
  int back = savedScreen();                      // where it was before the restart
  if (back > 0 && back < SC_BUILTIN && back != SC_SETTINGS) screen = back;
  gfxBegin();
  noteBegin();
  frameT = millis();
}

void uiFrame() {
  uint32_t t = millis();
  dt = fminf((t - frameT) / 1000.0f, 0.05f);
  frameT = now = t;
  static bool wasVideo;
  if (videoShow()) { wasVideo = true; delay(1); return; }   // a video is playing: it has the panel to itself
  if (wasVideo) { wasVideo = false; fullRepaint = true; }    // it stopped: the dashboard comes back whole
  readModel();
  pollTouch();
  animate();
  paintAll();
  if (gotoWanted[0]) {                   // tft-esp screen NAME
    int to = -1, pg = 0;                 // "name" or "name/N": N pages down (the Clock's analog and world pages)
    char *slash = strchr(gotoWanted, '/');
    if (slash) { *slash = 0; pg = atoi(slash + 1); }
    if (!strncmp(gotoWanted, "!pin", 4)) {         // tft-esp pin [on|off]: !pin, !pinon, !pinoff
      pinned = !strcmp(gotoWanted + 4, "on") ? true : !strcmp(gotoWanted + 4, "off") ? false : !pinned;
      gotoWanted[0] = 0;
    }
    for (int i = 0; i < SC_BUILTIN; i++) if (!strcmp(gotoWanted, SCREENS[i]->name)) to = i;
    for (int i = 0; i < npages && to < 0; i++) if (!strcmp(gotoWanted, pageIds[i])) to = SC_BUILTIN + i;
    gotoWanted[0] = 0;
    if (to >= 0) goTo(to, to > screen ? 1 : -1);
    if (to >= 0 && pg > 0) scrollTo = fminf(pg * PAGE_H, maxScroll());
  }
  followAI();
  rememberScreen(screen, SC_BUILTIN);
  if (linkLive() && trFrom < 0 && !noteShowing() && !pinned && !aiHolds()) {
    uint32_t idle = now - lastTouch;
    if (cfg.rotate && idle > rotateMs() && now - lastRotate > rotateMs()) {
      lastRotate = now;
      int to = (screen + 1) % nscreens;
      while (to == SC_SETTINGS || to == SC_INSIGHT) to = (to + 1) % nscreens;
      goTo(to, 1);
    } else if (!cfg.rotate && cfg.idle && screen != SC_HOME && idle > idleMs()) goTo(SC_HOME, -1);
  }
  if (shotWanted) {                      // a screenshot: the same paint, sent to the PC instead of the panel
    shotWanted = false;
    shotMode = true;
    paint({0, 0, W, H}, col::BG, layers, ctxs, 3);
    shotMode = false;
    linkSendBlocking("{\"t\":\"shot\",\"end\":true}");
  }
  loops++;
  worst = max(worst, millis() - t);
  if (now - fpsT >= 1000) {
    fps = fpsCount; busyShown = busyMs * 100 / max((uint32_t)1, now - fpsT);
    statFps = fps; statLoops = loops; statBusy = busyShown; statWorst = worst;
    fpsCount = 0; busyMs = 0; fpsT = now; loops = 0; worst = 0;
  }
  int32_t spare = 16 - (int32_t)(millis() - t);   // at most 60 frames a second; the rest is for the other tasks
  if (spare > 0) delay(spare); else delay(1);
}
