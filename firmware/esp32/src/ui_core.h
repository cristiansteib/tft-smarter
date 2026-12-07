// What the screens share, internal to the UI (the rest of the firmware sees ui.h): the frame's copy of what the PC
// said, the screen table, the layout, and the small helpers several screens use.
#pragma once
#include "gfx.h"
#include "link.h"
#include "model.h"
#include <math.h>

constexpr int W = 480, H = 320, HDR = 32;
constexpr Rect CONTENT = {0, HDR, W, H - HDR};
constexpr int PAGE_H = H - HDR;   // a page of a paged screen (the Clock): the space under the header

// ---- the frame (ui.cpp) ----
// what the PC said, copied once per frame (notices and the page on screen: when they change)
extern Metrics M;
extern Slow S;
extern bool hasM;
extern Note notes[MAX_NOTES];
extern uint8_t nnotes;
extern Page page;                       // the custom page on screen (copied when it changes)
extern char host[24];
extern uint32_t now;                    // ms
extern float dt;                        // s since the last frame
bool linkLive();

enum { SC_HOME, SC_CORES, SC_PROCS, SC_MEM, SC_GPU, SC_AI, SC_NET, SC_DISK, SC_DOCKER, SC_CLAUDE, SC_AGENTS, SC_CLOCK, SC_SETTINGS, SC_INSIGHT, SC_BUILTIN };   // SC_INSIGHT: under the Overview (swipe up on it), not in the sideways round
extern int screen, nscreens;            // custom pages come after the built-in screens
extern int trFrom;                      // a slide between two screens: from (-1 = none), since trT0
extern uint32_t trT0;
constexpr uint32_t TR_MS = 280;
extern uint16_t fps;
extern uint32_t busyShown;
extern bool pinned;                     // nothing moves the screen by itself (tap the title in the header)
extern bool fullRepaint;                // the next frame repaints everything (after a calibration, at start)
void goTo(int sc, int dir);
void repaint(const Rect &r);            // paint r now (from a screen's paintParts, the notice)

// ---- the screen table ----
struct Regions {   // a screen's parts and their signatures: a part repaints when its signature changes
  Rect r[12]; uint32_t sig[12]; int n = 0;
  void add(const Rect &q, uint32_t s) { r[n] = q; sig[n] = s; n++; }
};
struct Lead { Rect r; int8_t to; };     // tap a card to see more about it
struct Screen {
  const char *name, *title, *icon;      // name: for tft-esp screen NAME
  // draw any part of it (tile), shifted dx to the right for the slide
  void (*draw)(Spr &s, int ox, int oy, const Rect &tile, int dx);
  void (*regions)(Regions &out);
  void (*animate)();                    // every frame, whichever screen is on
  int (*height)();                      // the content's height under the header (none: just that space); taller scrolls
  void (*enter)(int sc);                // goTo arrives here
  void (*tap)(int x, int cy);           // instead of the leads; cy in content coordinates (scroll added)
  void (*paintParts)(bool fresh);       // paints parts of itself its own way, besides the regions
  const Lead *leads; uint8_t nleads;
  bool paged;                           // scrolls a page at a time, with dots instead of a scroll bar
};
extern const Screen homeScreen, coresScreen, procsScreen, memScreen, gpuScreen, aiScreen, netScreen, diskScreen, dockerScreen,
    claudeScreen, agentsScreen, clockScreen, settingsScreen, insightScreen, pageScreen;
const Screen &screenOf(int sc);         // pageScreen for the custom pages

// ---- shared by several screens ----
extern Spring sG[3], sT[3];             // home.cpp: CPU / RAM / GPU and their temperature (swap for RAM)
extern Spring sProc[MAX_TOP], sMemP[MAX_TOP];   // procs.cpp: the busiest processes, by CPU and by memory
extern const int GX[3];                 // home.cpp: the three big rings' centres
constexpr int GY = 108;
Rect gaugeRect(int i);

// charts.cpp: the network history as an area chart, and its scale
extern Spring sNetMax;
extern float netScale;
void chartsBegin();
void netChart(Spr &s, int ox, int oy, const Rect &r, uint32_t spanMs);
void netScaleStep();
uint32_t netSig(int w);

// settings.cpp: how the screen behaves, kept in flash
struct Cfg { uint8_t idle, rotate, chart, fps, follow; };   // follow: show Local AI after it writes a while
extern Cfg cfg;
void cfgLoad();
int savedScreen();                     // the screen that was open before the restart (-1: none)
void rememberScreen(int sc, int builtin);
void saveCfg();
uint32_t chartMs();                     // the time the charts span
const char *chartLabel();
uint32_t idleMs(), rotateMs(), followMs();   // followMs: 0 = never

// pages.cpp
void layoutPage();

// header.cpp
void drawHeader(Spr &s, int ox, int oy, const Rect &tile, void *);
uint32_t headerSig();
void waitScreen(Spr &s, int ox, int oy, const Rect &tile);

// notice.cpp: a card that springs in from the top, over any screen
void noteBegin();
void noteListChanged();                 // after a new list from the PC
void noteAnimate();
bool noteShowing();
bool noteTap(int x, int y, bool longPress);   // true: it was on the notice
bool noteSwipe(int y0);
bool noteHit(int x, int y);                    // a touch starting here is the notice's
void noteRelease();                     // the finger lifted
void drawNote(Spr &s, int ox, int oy, const Rect &tile, void *);
void noteSync();                        // just painted in full
void noteRepaint();                     // repaint where it moved or changed

// ---- small helpers ----
inline uint32_t mixHash(uint32_t h, uint32_t v) { h ^= v + 0x9E3779B9 + (h << 6) + (h >> 2); return h; }
inline uint32_t strHash(const char *s) { uint32_t h = 2166136261u; while (*s) { h ^= (uint8_t)*s++; h *= 16777619u; } return h; }
inline uint16_t heatArc(float t, void *) { return heat(t * 100); }
inline uint16_t solidArc(float, void *ctx) { return (uint16_t)(uintptr_t)ctx; }
inline uint16_t tempArc(float t, void *) { return tempColor(20 + t * 80); }
inline bool visible(const Rect &r, const Rect &tile, int dx) { Rect q = {(int16_t)(r.x + dx), r.y, r.w, r.h}; return q.overlaps(tile); }

// parts.cpp
void fmtMB(char *b, size_t n, float mb);   // "512 MB" / "1.5 GB"
void fmtBps(char *b, size_t n, float bytesPerSec);   // "0" / "340K" / "12M" / "1.4G": short enough for a small card
float peak(const Named *l, int n, float floor);
uint32_t namedSig(uint32_t h, const Named *l, int n, const Spring *sp, float scale = 1);
void stepNamed(Spring *sp, const Named *l, int n);
void cardTitle(Spr &s, int x, int oy, const Rect &r, const char *t, uint16_t c = col::DIM);
// a list row: the name at the left, a bar from bx, the value at the right
void barRow(Spr &s, int x, int oy, int y, const char *name, int bx, int bw, float f, uint16_t c, const char *value);
// a big ring in a card (Memory, GPU): pct outside, inner inside, the percentage in the middle, the label under it
void bigRing(Spr &s, int x, int oy, const Rect &r, float pct, float inner, ArcColor ic, void *ctx, const char *label);
