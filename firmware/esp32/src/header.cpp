// The header: screen title, page dots, link state, clock. And the waiting screen: no PC yet (or it went away).
#include "ui_core.h"

static const char *screenTitle(int sc, const char **ic) {
  if (sc < SC_BUILTIN) { *ic = screenOf(sc).icon; return screenOf(sc).title; }
  *ic = page.icon[0] ? page.icon : "info";
  return page.title;
}

void drawHeader(Spr &s, int ox, int oy, const Rect &tile, void *) {
  if (tile.y >= HDR) return;
  s.fillGradientRect(ox, oy, W, HDR, col::CARD, col::BG, lgfx::VLINEAR);
  const char *ic; const char *title = linkLive() ? screenTitle(screen, &ic) : "tft-esp";
  if (!linkLive()) ic = "pulse";
  bool home = screen == SC_HOME || !linkLive();   // the home button: back to the Overview from anywhere
  roundBox(s, ox, oy, 4, 4, 32, 24, 7, home ? col::CARD : col::CARD2);
  icon(s, ox, oy, 20, 16, 8, "home", home ? col::FAINT : col::CYAN, now);
  bool cl = !strcmp(ic, "claude");
  icon(s, ox, oy, 52, 16, 8, ic, cl ? col::CLAUDE : col::CYAN, cl && S.busy ? now : 0);
  text(s, ox, oy, 66, 16, title, &fonts::FreeSansBold9pt7b, col::TEXT, middle_left);
  if (pinned && linkLive()) {                    // a push pin: nothing moves this screen by itself
    int px = 66 + textW(s, title, &fonts::FreeSansBold9pt7b) + 12;
    s.drawWideLine(px + ox, 16 + oy, px - 5 + ox, 23 + oy, 1.2f, col::AMBER);
    s.fillSmoothRoundRect(px - 3 + ox, 13 + oy, 9, 4, 2, col::AMBER);
    s.fillSmoothCircle(px + 3 + ox, 10 + oy, 4, col::AMBER);
  }
  // page dots, the current one a sliding pill
  if (linkLive()) {
    int n = nscreens - 1, gap = n > 14 ? 8 : 11, x0 = 250 - (n - 1) * gap / 2;   // Insight has no dot: it hangs under the Overview
    for (int i = 0; i < n; i++) s.fillSmoothCircle(x0 + i * gap + ox, 16 + oy, 2.5f, col::FAINT);
    auto dot = [](int sc) { return sc == SC_INSIGHT ? 0 : sc > SC_INSIGHT ? sc - 1 : sc; };
    float p = dot(screen);
    if (trFrom >= 0) p = dot(trFrom) + (dot(screen) - dot(trFrom)) * easeInOut((now - trT0) / (float)TR_MS);
    s.fillSmoothRoundRect(x0 + p * gap - 6 + ox, 13 + oy, 12, 6, 3, col::CYAN);
  }
  // clock with a breathing colon, link icon
  char b[12];
  if (hasM) {
    snprintf(b, sizeof b, "%.5s", M.time);
    if ((now / 500) % 2) b[2] = ' ';
  } else strcpy(b, "--:--");
  text(s, ox, oy, W - 10, 17, b, &fonts::FreeSansBold12pt7b, col::TEXT, middle_right);
  int lx = W - 92;
  if (linkWifiUp()) {
    int rs = linkRssi(), bars = rs > -55 ? 4 : rs > -65 ? 3 : rs > -75 ? 2 : 1;
    for (int i = 0; i < 4; i++) s.fillSmoothRoundRect(lx + i * 5 + ox, 22 - i * 4 + oy, 3, 4 + i * 4, 1, i < bars ? col::TEAL : col::FAINT);
  }
  s.fillSmoothCircle(lx - 10 + ox, 16 + oy, 3.5f, linkLive() ? col::TEAL : mix(col::CORAL, col::BG, 0.5f + 0.5f * sinf(now / 300.0f)));
  if (cfg.fps) {
    snprintf(b, sizeof b, "%u fps %u%%", fps, busyShown);
    text(s, ox, oy, lx - 20, 16, b, &fonts::Font2, col::AMBER, middle_right);
  } else if (S.user[0] && linkLive()) {          // who sits at the machine: a little head and shoulders, and the name
    int ux = lx - 20 - textW(s, S.user, &fonts::Font2);
    s.fillSmoothCircle(ux - 9 + ox, 12 + oy, 3, col::DIM);
    s.fillSmoothRoundRect(ux - 14 + ox, 17 + oy, 10, 6, 3, col::DIM);
    text(s, ox, oy, lx - 20, 16, S.user, &fonts::Font2, col::DIM, middle_right);
  }
}

uint32_t headerSig() {
  uint32_t h = mixHash(screen, nscreens);
  h = mixHash(h, linkLive()); h = mixHash(h, strHash(M.time) ^ ((now / 500) % 2)); h = mixHash(h, linkWifiUp() * 10 + linkRssi() / 10);
  if (trFrom >= 0) h = mixHash(h, now / 16);
  if (!linkLive()) h = mixHash(h, now / 120);   // the pulsing icon and dot
  if (cfg.fps) h = mixHash(h, fps * 1000 + busyShown);
  h = mixHash(h, strHash(S.user)); h = mixHash(h, pinned);
  if (screen == SC_CLAUDE && S.busy) h = mixHash(h, now / 50);
  if (screen >= SC_BUILTIN) h = mixHash(h, strHash(page.title));
  return h;
}

void waitScreen(Spr &s, int ox, int oy, const Rect &tile) {
  if (!tile.overlaps(CONTENT)) return;
  int cx = W / 2, cy = 140;
  icon(s, ox, oy, cx, cy, 56, "pulse", col::CYAN, now);
  text(s, ox, oy, cx, 226, hasM ? "The PC went quiet" : "Waiting for tft-esp", &fonts::FreeSansBold12pt7b, col::TEXT, middle_center);
  char b[64], nb[40];
  linkNetText(nb, sizeof nb);
  if (linkWifiUp()) snprintf(b, sizeof b, "tft-esp -port %s    (or tft-esp.local)", nb);
  else snprintf(b, sizeof b, "network: %s   -   USB works too", nb);
  text(s, ox, oy, cx, 258, b, &fonts::FreeSans9pt7b, col::DIM, middle_center);
  if (!touchCalibrated()) text(s, ox, oy, cx, 286, "touch not calibrated: hold the header", &fonts::FreeSans9pt7b, col::AMBER, middle_center);
}
