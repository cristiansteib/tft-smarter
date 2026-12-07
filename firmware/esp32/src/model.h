// What the PC told us (PROTOCOL.md), as the screens read it. The link task on core 0 writes it, the renderer on
// core 1 takes a copy under the lock once per frame: the screens never see half an update.
#pragma once
#include <Arduino.h>

#define MAX_CORES 32
#define MAX_NOTES 5
#define MAX_FIELDS 6
#define MAX_BTN 3
#define MAX_CHART 48
#define MAX_PAGES 4   // each is ~5 KB of heap, which WiFi needs too
#define MAX_WIDGETS 8
#define MAX_ROWS 6
#define MAX_TOP 10
#define HIST 600   // 60 s of metrics at 10 per second, for the charts

struct Metrics {
  float cpu, ram;
  uint8_t cores[MAX_CORES], ncores;
  uint8_t swap, ct, gpu, gt, vram;
  uint16_t gw, gl;
  uint32_t dn, up;        // bit/s
  float load[3];
  char time[9];           // HH:MM:SS
  uint32_t upt;
  uint32_t dr, dw;        // disk read / write, byte/s
  uint8_t db;             // how busy the busiest disk is, %
  uint32_t at;            // millis() when it arrived
};

struct Named { char name[16]; float v; };

enum : uint8_t { AG_IDLE, AG_BUSY, AG_SHELL, AG_WAIT };
enum : uint8_t { IO_PROC, IO_DOCKER, IO_SERVICE, IO_KERNEL, IO_USERS };   // who uses the disks   // what a Claude Code session is doing

struct Slow {
  bool docker, claude;
  uint8_t dUp, dTotal, dBad;
  Named dTop[8]; uint8_t ndTop;        // the biggest containers, MB
  char dBadList[5][24]; uint8_t ndBad;  // the unhealthy ones
  char date[24];                        // "Thu 26 Nov 2026"
  char user[12];                        // who sits at the machine ("" unknown)
  // live Claude Code sessions: st is AG_IDLE (its turn ended), AG_BUSY (a turn runs), AG_SHELL (a background command
  // runs), AG_WAIT (it asks the user something); secs, how long it has been so; kind: claude-code, codex...
  struct { char id[10], name[20], kind[12], title[32]; uint8_t st; uint16_t secs; int16_t tok, win; uint8_t sub; } agents[8]; uint8_t nagents;
  struct { char city[20], cc[3]; int32_t off; } zones[4]; uint8_t nzones;   // the Clock's world page (off: s ahead of local)
  int8_t ctx, s5h, wk; int16_t reset; bool busy;
  // the Claude screen's strip under the rings: tokens and window (thousands), the 5-hour window's end and the week's
  // reset (local clock text), the week projected to its end, points ahead of an even spread, age of the usage (minutes)
  int16_t tok, win, proj, plan, age; int32_t rs, ws; uint32_t slowAt; char mdl[18], endAt[8], wkAt[12];
  Named top[MAX_TOP]; uint8_t ntop;
  Named mem[MAX_TOP]; uint8_t nmem;
  Named disks[MAX_TOP]; uint8_t ndisks;
  int16_t lat;
  // the local AI (Ollama): its servers, the models loaded, what runs (ph: 0 idle, 1 reading a prompt, 2 writing)
  bool ai;
  struct { char v[12], at[24]; uint8_t n; float gb; } aiSrv[3]; uint8_t naiSrv;
  struct { char n[32], p[8], q[10]; float gb, vgb; uint32_t ctx; int32_t exp; uint8_t s; } aiRun[3]; uint8_t naiRun;
  // the Insight screen: who uses the disks (name, read, write byte/s), the disks (busy %, ms a request), how long tasks
  // wait for CPU / memory / disk (%), and the verdict that reads them together (vl: 0 calm, 1 waits, 2 hurts)
  bool io;
  struct { char name[16]; float r, w; uint8_t kind; } iow[6]; uint8_t niow;   // kind: IO_PROC, IO_DOCKER...
  struct { char name[12]; uint8_t busy; float ms; } iod[2]; uint8_t niod;
  float psi[3], fullMem, fullIo; uint8_t vl; char vTitle[48], vWhy[72];
  uint8_t aiPh, aiProg; float aiTps, aiPps, aiLast; uint16_t aiGen, aiLastN, aiReq, aiCpu, vu, vt;
};

struct Pair { char k[20], v[32]; };

#define ID_LEN 65   // notice and page ids: up to 64 characters (the PC's limit), and the terminator

struct Note {
  char id[ID_LEN], lvl[8], title[96], body[360], src[24], act[96], icon[12];
  int8_t prog;                       // -1 = no progress bar
  Pair fields[MAX_FIELDS]; uint8_t nfields;
  uint16_t color;
  float chart[MAX_CHART]; uint8_t nchart;
  char btn[MAX_BTN][16]; uint8_t nbtn;
  uint16_t ttl;                      // seconds left when it arrived (0 = stays)
  uint32_t at;                       // millis() when it arrived
};

struct Widget {
  char type[6], label[24], unit[8], text[96];
  bool hasValue; float value, max;
  uint16_t color; bool hasColor;
  float values[MAX_CHART]; uint8_t nvalues;
  Pair rows[MAX_ROWS]; uint8_t nrows;
};

struct Page {
  char id[ID_LEN], title[40], icon[12];
  uint16_t color;
  Widget w[MAX_WIDGETS]; uint8_t nw;
  uint16_t show;
};

struct Model {
  Metrics m; bool hasM;
  Slow s; bool hasS;
  Note notes[MAX_NOTES]; uint8_t nnotes; uint32_t notesGen;
  Page pages[MAX_PAGES]; uint8_t npages; uint32_t pagesGen;
  // the history behind the charts, filled as metrics arrive
  uint8_t hCpu[HIST], hGpu[HIST]; uint32_t hDn[HIST], hUp[HIST]; uint32_t hAt[HIST];
  uint16_t hHead, hLen;
  uint16_t ioHist[2][60]; uint8_t ioHLen, ioHHead; uint32_t ioHAt;   // disk read / write, 0.1 MB/s, one per second
  uint8_t useHist[3][60], waitHist[3][60];   // alongside it: CPU / RAM / disk busy %, and how long tasks waited for each (%)
  uint16_t aiHist[60]; uint8_t aiHLen, aiHHead;   // tokens/s written (tenths), one per slow line: two minutes
  char host[24];
  uint32_t linkAt;   // last line from the PC (millis)
};

// The model lives on the heap (static RAM is tight), allocated by linkStart() in setup(): not during static
// initialisation, where taking 55 KB before FreeRTOS has created its tasks leaves it no room to start them.
extern Model *modelPtr;
#define model (*modelPtr)
extern SemaphoreHandle_t modelLock;

// colours arrive as "#RRGGBB"
uint16_t parse565(const char *hex, uint16_t fallback);
