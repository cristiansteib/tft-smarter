#include "video.h"
#include "gfx.h"
#include "link.h"
#include <lgfx/utility/lgfx_tjpgd.h>

// The handoff between the cores: OFF (the UI composes), WANTED (a frame came: the UI should stop and lend its tiles),
// ON (frames go into the tiles). Two tiles, two frames: the next one arrives while the last is decoded, so a frame
// costs the longer of the two, not both. A spinlock guards every move, so the UI never takes the memory back while a
// frame is being written into it.
enum { OFF, WANTED, ON };
struct Slot { uint8_t *buf; volatile uint32_t len, seq, rx; volatile bool ready, writing; };
static volatile uint8_t state = OFF;
static Slot slot[2];
static size_t cap;
static uint32_t seq, lastFrame;
static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;

static void dropped() { linkSend("{\"t\":\"vack\",\"ms\":-1}"); }
static Slot *writingSlot;

uint8_t *videoClaim(uint32_t n) {
  portENTER_CRITICAL(&mux);
  uint8_t *dst = nullptr;
  if (state == OFF) state = WANTED;
  else if (state == ON && n <= cap)
    for (Slot &s : slot)
      if (!s.ready && !s.writing) { s.writing = true; s.len = n; s.seq = ++seq; dst = s.buf; writingSlot = &s; break; }
  portEXIT_CRITICAL(&mux);
  if (!dst) dropped();
  return dst;
}

void videoCommit(uint32_t rxMs) {
  portENTER_CRITICAL(&mux);
  if (writingSlot) { writingSlot->rx = rxMs; writingSlot->writing = false; writingSlot->ready = true; writingSlot = nullptr; }
  portEXIT_CRITICAL(&mux);
}
void videoAbort() {
  portENTER_CRITICAL(&mux);
  if (writingSlot) { writingSlot->writing = false; writingSlot = nullptr; }
  portEXIT_CRITICAL(&mux);
}

// JPEG decoding without the heap: LovyanGFX's drawJpg takes 3.9 KB from it for every frame, and on this heap (WiFi
// leaves it in small pieces) that fails often. The same decoder (TJpgDec) works from a pool we keep, and each block it
// produces goes straight to the panel. Frames are drawn 1:1: tft-esp sends them at the screen's width.
static uint8_t pool[3900];
struct JpgSrc { const uint8_t *p; uint32_t n, pos; int x, y; };
static uint32_t jpgIn(void *dev, uint8_t *buf, uint32_t len) {
  JpgSrc *src = (JpgSrc *)dev;
  len = min(len, src->n - src->pos);
  if (buf) memcpy(buf, src->p + src->pos, len);
  src->pos += len;
  return len;
}
static uint32_t jpgOut(void *dev, void *bitmap, JRECT *r) {
  JpgSrc *src = (JpgSrc *)dev;
  lcd.pushImage(src->x + r->left, src->y + r->top, r->right - r->left + 1, r->bottom - r->top + 1, (const lgfx::bgr888_t *)bitmap);
  return 1;
}
static bool drawFrame(const uint8_t *p, uint32_t n) {
  lgfxJdec jd;
  JpgSrc src = {p, n, 0, 0, 0};
  if (lgfx_jd_prepare(&jd, jpgIn, pool, sizeof pool, &src) != JDR_OK) return false;
  src.x = max(0, (480 - (int)jd.width) / 2);     // centred
  src.y = max(0, (320 - (int)jd.height) / 2);
  lcd.startWrite();
  bool ok = lgfx_jd_decomp(&jd, jpgOut, 0) == JDR_OK;
  lcd.endWrite();
  return ok;
}

bool videoShow() {
  if (state == WANTED) {                        // lend the tiles: the dashboard stops until the video ends
    for (int i = 0; i < 2; i++) { slot[i].buf = gfxScratch(i, cap); slot[i].ready = slot[i].writing = false; }
    lcd.fillScreen(TFT_BLACK);
    lastFrame = millis();
    state = ON;
  }
  if (state != ON) return false;
  Slot *f = nullptr;                            // the oldest frame waiting
  for (Slot &s : slot) if (s.ready && (!f || (int32_t)(s.seq - f->seq) < 0)) f = &s;
  if (!f) {
    portENTER_CRITICAL(&mux);
    bool over = !slot[0].writing && !slot[1].writing && millis() - lastFrame > 1500;   // stopped: the tiles go back
    if (over) state = OFF;
    portEXIT_CRITICAL(&mux);
    return !over;
  }
  uint32_t t0 = millis();
  bool ok = drawFrame(f->buf, f->len);
  lastFrame = millis();
  f->ready = false;
  char b[64];
  snprintf(b, sizeof b, "{\"t\":\"vack\",\"ms\":%lu,\"rx\":%lu%s}", (unsigned long)(millis() - t0), (unsigned long)f->rx, ok ? "" : ",\"fail\":true");
  linkSend(b);
  return true;
}
