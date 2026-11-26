// notices: a card that springs in from the top, over any screen
#include "ui_core.h"
#include <ArduinoJson.h>

static Spring noteY; static int noteIdx; static uint32_t noteSince; static char noteShown[ID_LEN];
static Spring noteProg;
static char dismissed[ID_LEN];              // dismissed here: hidden until the PC's list says so too
static int pressedBtn = -1;

static Note *curNote() {
  int k = 0;
  for (int i = 0; i < nnotes; i++) {
    if (!strcmp(notes[i].id, dismissed)) continue;
    if (k++ == noteIdx % max(1, (int)nnotes)) return &notes[i];
  }
  for (int i = 0; i < nnotes; i++) if (strcmp(notes[i].id, dismissed)) return &notes[i];
  return nullptr;
}
static int liveNotes() { int k = 0; for (int i = 0; i < nnotes; i++) if (strcmp(notes[i].id, dismissed)) k++; return k; }
bool noteShowing() { return curNote(); }

struct NoteLayout { int h, titleN, bodyN, chartY, progY, fieldsY, actY, btnY; char title[2][96], body[4][96]; Rect btn[MAX_BTN]; };
static NoteLayout NL;
static const int NX = 16, NW = 448;

static Spr *measure;   // a sprite used only to measure text
static void doLayoutNote(const Note &n) {
  Spr &s = *measure;
  int y = 16;
  NL.titleN = wrap(s, n.title, &fonts::FreeSansBold12pt7b, NW - 120, NL.title, 2);
  y += 28 * NL.titleN + 4;
  if (y < 62) y = 62;
  NL.bodyN = n.body[0] ? wrap(s, n.body, &fonts::FreeSans9pt7b, NW - 40, NL.body, 4) : 0;
  y += 20 * NL.bodyN;
  NL.actY = -1; if (n.act[0]) { NL.actY = y + 6; y += 28; }
  NL.progY = -1; if (n.prog >= 0) { NL.progY = y + 8; y += 26; }
  NL.chartY = -1; if (n.nchart > 1) { NL.chartY = y + 6; y += 56; }
  NL.fieldsY = -1; if (n.nfields) { NL.fieldsY = y + 6; y += 6 + 20 * ((n.nfields + 1) / 2); }
  NL.btnY = -1;
  if (n.nbtn) {
    NL.btnY = y + 10;
    int bw = (NW - 32 - (n.nbtn - 1) * 10) / n.nbtn;
    for (int i = 0; i < n.nbtn; i++) NL.btn[i] = {(int16_t)(NX + 16 + i * (bw + 10)), (int16_t)(NL.btnY), (int16_t)bw, 36};
    y += 50;
  }
  NL.h = min(y + 14, H - HDR - 8);
}

void noteBegin() {
  static Spr m(&lcd);
  m.setColorDepth(1); m.createSprite(8, 8);   // fonts are measured on it, never drawn
  measure = &m;
  noteY.snap(-200);
  NL.h = 100;
}

void noteListChanged() {
  bool still = false;
  for (int i = 0; i < nnotes; i++) if (!strcmp(notes[i].id, dismissed)) still = true;
  if (!still) dismissed[0] = 0;
  Note *n = curNote();
  if (n && strcmp(n->id, noteShown)) {
    strlcpy(noteShown, n->id, sizeof noteShown); noteSince = now; noteIdx = 0;
    doLayoutNote(*n); noteProg.snap(0);
  } else if (n) doLayoutNote(*n);
  if (!n) noteShown[0] = 0;
}

void noteAnimate() {
  Note *n = curNote();
  float target = n ? HDR + 8 : -NL.h - 20;
  noteY.step(target, dt, n ? 11 : 14);
  if (n && n->prog >= 0) noteProg.step(n->prog, dt, 7);
}

static uint32_t noteAge(const Note &n) { return now - n.at; }
static Rect noteRect() { return {(int16_t)(NX - 4), (int16_t)noteY.x - 4, (int16_t)(NW + 8), (int16_t)(NL.h + 8)}; }

bool noteTap(int x, int y, bool longPress) {
  Note *n = curNote();
  if (!n || !noteRect().hit(x, y)) return false;
  for (int i = 0; i < n->nbtn && NL.btnY >= 0; i++) {
    Rect q = NL.btn[i]; q.y = (int)noteY.x + NL.btnY;
    if (q.hit(x, y)) {
      JsonDocument d;                      // escaped: a label or id may hold quotes or backslashes
      d["t"] = "btn"; d["id"] = n->id; d["b"] = n->btn[i];
      char b[256]; serializeJson(d, b, sizeof b);
      linkSend(b);
      pressedBtn = i;
      strlcpy(dismissed, n->id, sizeof dismissed);
      return true;
    }
  }
  JsonDocument d;
  d["t"] = "dis";
  if (longPress) d["all"] = true; else d["id"] = n->id;
  char b[160]; serializeJson(d, b, sizeof b);
  linkSend(b);
  strlcpy(dismissed, n->id, sizeof dismissed);
  if (longPress) nnotes = 0;
  return true;
}

bool noteSwipe(int y0) {   // the next notice; the last one swiped away is dismissed
  Note *n = curNote();
  if (!n || !noteRect().hit(W / 2, y0)) return false;
  if (liveNotes() <= 1) return noteTap(W / 2, y0, false);
  noteIdx++; noteSince = now;
  return true;
}

// a touch that starts on the card is the card's, wherever the finger goes: a little below it too (fingers are wide)
bool noteHit(int x, int y) {
  if (!curNote()) return false;
  Rect r = noteRect(); r.h += 12;
  return r.hit(x, y);
}

void noteRelease() { pressedBtn = -1; }

void drawNote(Spr &s, int ox, int oy, const Rect &tile, void *) {
  Note *n = curNote();
  if (!n || noteY.x <= -NL.h - 8) return;
  Rect r = noteRect();
  if (!r.overlaps(tile)) return;
  int x = NX, y = (int)noteY.x;
  uint16_t acc = n->color;
  bool action = !strcmp(n->lvl, "action");
  // a soft shadow / glow, pulsing for "action"
  float g = action ? 0.35f + 0.35f * sinf(now / 260.0f) : 0.18f;
  roundBox(s, ox, oy, x - 4, y - 4, NW + 8, NL.h + 8, 16, mix(col::BG, acc, g));
  roundBox(s, ox, oy, x, y, NW, NL.h, 13, col::CARD);
  s.fillSmoothRoundRect(x + ox, y + oy, 6, NL.h, 3, acc);
  // icon, title, source and count
  uint32_t t = now - noteSince;
  s.fillSmoothCircle(x + 38 + ox, y + 36 + oy, 24, mix(col::CARD, acc, 0.18f));
  icon(s, ox, oy, x + 38, y + 36, 16, n->icon[0] ? n->icon : "info", acc, t);
  for (int i = 0; i < NL.titleN; i++) text(s, ox, oy, x + 74, y + 28 + i * 28, NL.title[i], &fonts::FreeSansBold12pt7b, col::TEXT, baseline_left);
  char b[48];
  int live = liveNotes();
  if (live > 1) snprintf(b, sizeof b, "%s  %d/%d", n->src, noteIdx % live + 1, live); else strlcpy(b, n->src, sizeof b);
  text(s, ox, oy, x + NW - 14, y + 18, b, &fonts::FreeSans9pt7b, col::DIM, middle_right);
  int by = y + max(62, 16 + 28 * NL.titleN + 4);
  for (int i = 0; i < NL.bodyN; i++) text(s, ox, oy, x + 20, by + i * 20 + 4, NL.body[i], &fonts::FreeSans9pt7b, col::TEXT, middle_left);
  if (NL.actY >= 0) {
    roundBox(s, ox, oy, x + 16, y + NL.actY - 2, NW - 32, 24, 6, mix(col::CARD, acc, 0.22f));
    text(s, ox, oy, x + 26, y + NL.actY + 10, n->act, &fonts::FreeSansBold9pt7b, acc, middle_left);
  }
  if (NL.progY >= 0) {
    float p = noteProg.x / 100;
    hbar(s, ox, oy, x + 20, y + NL.progY, NW - 90, 10, p, acc);
    // a shimmer running along the filled part
    float sx = fmodf(now / 4.0f, (NW - 90) * p + 40) - 20;
    if (p > 0.05f && sx > 0 && sx < (NW - 90) * p - 6) s.fillSmoothRoundRect(x + 20 + sx + ox, y + NL.progY + 2 + oy, 14, 6, 3, mix(acc, col::TEXT, 0.6f));
    snprintf(b, sizeof b, "%d%%", (int)(noteProg.x + 0.5f));
    text(s, ox, oy, x + NW - 16, y + NL.progY + 5, b, &fonts::FreeSansBold9pt7b, col::TEXT, middle_right);
  }
  if (NL.chartY >= 0) {
    float lo = n->chart[0], hi = n->chart[0];
    for (int i = 0; i < n->nchart; i++) { lo = fminf(lo, n->chart[i]); hi = fmaxf(hi, n->chart[i]); }
    int shown = max(2, min((int)n->nchart, (int)(n->nchart * easeOut(t / 700.0f)) + 1));   // drawn on, left to right
    spark(s, ox, oy, {(int16_t)(x + 20), (int16_t)(y + NL.chartY), (int16_t)(NW - 40), 46}, n->chart, shown, acc, true, lo, hi);
  }
  if (NL.fieldsY >= 0) {
    for (int i = 0; i < n->nfields; i++) {
      int fx = x + 20 + (i % 2) * (NW / 2 - 10), fy = y + NL.fieldsY + (i / 2) * 20 + 8;
      text(s, ox, oy, fx, fy, n->fields[i].k, &fonts::FreeSans9pt7b, col::DIM, middle_left);
      text(s, ox, oy, fx + 90, fy, n->fields[i].v, &fonts::FreeSansBold9pt7b, col::TEXT, middle_left);
    }
  }
  for (int i = 0; i < n->nbtn && NL.btnY >= 0; i++) {
    Rect q = NL.btn[i]; q.y = y + NL.btnY;
    bool down = pressedBtn == i;
    roundBox(s, ox, oy, q.x, q.y, q.w, q.h, 18, down ? acc : i == 0 ? mix(col::CARD2, acc, 0.35f) : col::CARD2);
    text(s, ox, oy, q.x + q.w / 2, q.y + q.h / 2, n->btn[i], &fonts::FreeSansBold9pt7b, down ? col::BG : col::TEXT, middle_center);
  }
  if (n->ttl) {   // the time left, a thin line along the bottom edge
    float left = 1 - clamp01(noteAge(*n) / (n->ttl * 1000.0f));
    s.fillRect(x + 12 + ox, y + NL.h - 4 + oy, (NW - 24) * left, 2, mix(col::CARD, acc, 0.7f));
  }
}

static uint32_t noteSig() {
  Note *n = curNote();
  if (!n) return (uint32_t)noteY.x;
  uint32_t h = mixHash(strHash(n->id), (uint32_t)(noteY.x * 2));
  h = mixHash(h, (uint32_t)(noteProg.x * 4)); h = mixHash(h, pressedBtn + 7);
  h = mixHash(h, noteIdx);
  if (n->ttl) h = mixHash(h, (uint32_t)((NW - 24) * clamp01(noteAge(*n) / (n->ttl * 1000.0f))));
  bool anim = !strcmp(n->icon, "spinner") || !strcmp(n->icon, "pulse") || !strcmp(n->icon, "bell") || !strcmp(n->icon, "heart") || !strcmp(n->icon, "bot") ||
              !strcmp(n->icon, "rocket") || !strcmp(n->icon, "deploy") || !strcmp(n->icon, "build") || !strcmp(n->icon, "test") || !strcmp(n->icon, "download") ||
              !strcmp(n->icon, "upload") || !strcmp(n->icon, "clock") || now - noteSince < 800 || n->prog >= 0 || !strcmp(n->lvl, "action");
  if (anim) h = mixHash(h, now / 33);
  return h;
}

static uint32_t lastNote; static Rect lastNoteR;
void noteSync() { lastNote = noteSig(); lastNoteR = noteRect(); }
void noteRepaint() {
  uint32_t ns = noteSig();
  Rect nr = noteRect();
  if (ns == lastNote) return;
  Rect u = nr.unite(lastNoteR);                  // where it is and where it was: both need the screen redrawn
  if (noteY.x > -NL.h - 8 || lastNoteR.y + lastNoteR.h > 0) repaint(u);
  lastNote = ns; lastNoteR = nr;
}
