#include "video.h"
#include "gfx.h"
#include "link.h"
#include <lgfx/utility/lgfx_tjpgd.h>

// The handoff between the cores: OFF (the UI composes), WANTED (a frame came: the UI should stop and lend its tiles),
// ON (frames go into the tiles). Two tiles, two frames: the next one arrives while the last is decoded, so a frame
// costs the longer of the two, not both. A spinlock guards every move, so the UI never takes the memory back while a
// frame is being written into it.
//
// Each slot's last VIDEO_TAIL bytes are the drawing's workspace (two DMA buffers and the tile positions), used only
// while that slot's frame is drawn: packets fill the rest.
enum { OFF, WANTED, ON };
struct Slot { uint8_t *buf; volatile uint32_t len, seq, rx; volatile bool ready, writing; };
static volatile uint8_t state = OFF;
static Slot slot[2];
static size_t cap;
static uint32_t seq, lastFrame;
static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;

#define TILE 16
#define MAX_TILES (480 / TILE * 320 / TILE)
#define DMA_PX (2 * TILE * 2 * TILE)                       // one decoded block (16x16 at most), doubled
#define VIDEO_TAIL (2 * DMA_PX * 2 + MAX_TILES * 2)

static Slot *writingSlot;

uint8_t *videoClaim(uint32_t n) {
  portENTER_CRITICAL(&mux);
  uint8_t *dst = nullptr;
  if (state == OFF) state = WANTED;
  else if (state == ON && n + VIDEO_TAIL <= cap)
    for (Slot &s : slot)
      if (!s.ready && !s.writing) { s.writing = true; s.len = n; s.seq = ++seq; dst = s.buf; writingSlot = &s; break; }
  portEXIT_CRITICAL(&mux);
  return dst;
}

void videoRefused(uint8_t seq) {
  char b[48];
  snprintf(b, sizeof b, "{\"t\":\"vack\",\"s\":%u,\"ms\":-1}", seq);
  linkSend(b);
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

// ---- a frame: the tiles that changed (see PROTOCOL.md) ----
// 'T', scale, cols, rows, flags (1: key frame), its number, a bitmap of the tiles it carries (cols x rows, LSB first),
// then one
// JPEG: those tiles side by side, cols to a row. A key frame's JPEG is whole; the others leave out the tables
// (quantisation and Huffman), which the key frame's are kept for: a third of a small frame otherwise.
//
// Decoding is TJpgDec from a pool we keep (LovyanGFX's drawJpg takes 3.9 KB of the heap a frame, which fails often
// here). Each block it yields is turned into the panel's pixels here, doubled when the scale is 2, and sent by DMA
// while the next is decoded.
static uint8_t pool[3900];
static uint8_t tables[640];
static uint16_t tablesLen;

struct Frame {
  const uint8_t *hdr, *jpg; uint32_t jpgLen, pos;    // the JPEG is read as SOI, tables, rest when they are left out
  bool abbreviated;
  int k, cols, x0, y0, ntiles;
  const uint16_t *at;                                // where each tile of the strip goes, as a grid index
  lgfx::swap565_t *dma[2]; uint8_t flip;
};

static uint32_t jpgIn(void *dev, uint8_t *buf, uint32_t len) {
  Frame *f = (Frame *)dev;
  uint32_t total = f->jpgLen + (f->abbreviated ? tablesLen : 0), done = 0;
  len = min(len, total - f->pos);
  while (done < len) {
    uint32_t p = f->pos, n;
    const uint8_t *src;
    if (!f->abbreviated || p < 2) { src = f->jpg + p; n = (f->abbreviated ? 2 : f->jpgLen) - p; }
    else if (p < 2u + tablesLen) { src = tables + p - 2; n = 2 + tablesLen - p; }
    else { src = f->jpg + p - tablesLen; n = f->jpgLen + tablesLen - p; }
    n = min(n, len - done);
    if (buf) memcpy(buf + done, src, n);
    done += n; f->pos += n;
  }
  return len;
}

static uint32_t jpgOut(void *dev, void *bitmap, JRECT *r) {
  Frame *f = (Frame *)dev;
  int w = r->right - r->left + 1, h = r->bottom - r->top + 1;
  int t = (r->top / TILE) * f->cols + r->left / TILE;  // which tile of the strip
  if (t >= f->ntiles) return 1;                        // the strip's padding
  int gx = (f->at[t] % f->cols) * TILE + r->left % TILE, gy = (f->at[t] / f->cols) * TILE + r->top % TILE;
  const lgfx::bgr888_t *px = (const lgfx::bgr888_t *)bitmap;
  lgfx::swap565_t *out = f->dma[f->flip ^= 1];         // the other one may still be going out
  int k = f->k, W = w * k;
  for (int y = 0; y < h; y++) {
    lgfx::swap565_t *row = out + y * k * W;
    for (int x = 0; x < w; x++, px++) {
      lgfx::swap565_t c(px->r, px->g, px->b);
      for (int i = 0; i < k; i++) row[x * k + i] = c;
    }
    for (int i = 1; i < k; i++) memcpy(row + i * W, row, W * sizeof *row);
  }
  lcd.pushImageDMA(f->x0 + gx * k, f->y0 + gy * k, W, h * k, out);
  return 1;
}

// Keeps a key frame's tables (every segment before its SOF).
static bool keepTables(const uint8_t *j, uint32_t n) {
  uint32_t i = 2;
  while (i + 4 <= n && j[i] == 0xFF && j[i + 1] != 0xC0) i += 2 + (j[i + 2] << 8 | j[i + 3]);
  if (i + 4 > n || i - 2 > sizeof tables) return false;
  tablesLen = i - 2;
  memcpy(tables, j + 2, tablesLen);
  return true;
}

static bool drawFrame(uint8_t *p, uint32_t n) {
  if (n < VIDEO_SEQ_AT + 2 || p[0] != 'T') return false;
  Frame f = {};
  f.k = p[1]; f.cols = p[2];
  int rows = p[3], bits = f.cols * rows;
  bool key = p[4] & 1;
  uint32_t hdr = VIDEO_SEQ_AT + 1 + (bits + 7) / 8;
  if (f.k < 1 || f.k > 2 || !bits || bits > MAX_TILES || f.cols * TILE * f.k > 480 || rows * TILE * f.k > 320 || hdr >= n) return false;
  uint8_t *tail = p + cap - VIDEO_TAIL;               // this slot's workspace
  f.dma[0] = (lgfx::swap565_t *)tail; f.dma[1] = f.dma[0] + DMA_PX;
  uint16_t *at = (uint16_t *)(tail + 2 * DMA_PX * 2);
  for (int i = 0; i < bits; i++) if (p[VIDEO_SEQ_AT + 1 + i / 8] >> (i % 8) & 1) at[f.ntiles++] = i;
  f.at = at;
  f.jpg = p + hdr; f.jpgLen = n - hdr;
  if (key && !keepTables(f.jpg, f.jpgLen)) return false;
  f.abbreviated = !key;
  if (f.abbreviated && !tablesLen) return false;      // no key frame yet
  f.x0 = (480 - f.cols * TILE * f.k) / 2;
  f.y0 = (320 - rows * TILE * f.k) / 2;
  lgfxJdec jd;
  if (lgfx_jd_prepare(&jd, jpgIn, pool, sizeof pool, &f) != JDR_OK) return false;
  lcd.startWrite();
  bool ok = lgfx_jd_decomp(&jd, jpgOut, 0) == JDR_OK;
  lcd.endWrite();
  lcd.waitDMA();                                       // the slot is given back next: nothing may still read it
  return ok;
}

bool videoPlaying() { return state != OFF; }

bool videoShow() {
  if (state == WANTED) {                        // lend the tiles: the dashboard stops until the video ends
    for (int i = 0; i < 2; i++) { slot[i].buf = gfxScratch(i, cap); slot[i].ready = slot[i].writing = false; }
    lcd.fillScreen(TFT_BLACK);
    tablesLen = 0;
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
  uint32_t t0 = micros();
  bool ok = drawFrame(f->buf, f->len);
  lastFrame = millis();
  f->ready = false;
  char b[80];
  snprintf(b, sizeof b, "{\"t\":\"vack\",\"s\":%u,\"ms\":%lu,\"rx\":%lu%s}", f->len > VIDEO_SEQ_AT ? f->buf[VIDEO_SEQ_AT] : 0,
           (unsigned long)((micros() - t0 + 500) / 1000), (unsigned long)f->rx, ok ? "" : ",\"fail\":true");
  linkSend(b);
  return true;
}
