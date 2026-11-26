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
#define POOL 3900                                          // TJpgDec's working memory
// a slot's workspace: two DMA buffers for each core, the tile positions, the second core's decoder pool
#define TAIL_DMA (4 * DMA_PX * 2)
#define TAIL_AT (MAX_TILES * 2)
#define VIDEO_TAIL (TAIL_DMA + TAIL_AT + POOL)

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

// ---- a packet: tiles of the picture (see PROTOCOL.md) ----
// 'T', scale, cols, rows, flags (1: carries the JPEG tables), its number, a bitmap of the tiles it carries (cols x
// rows, LSB first), the first JPEG's length (2 bytes, LE), then two JPEGs: the tiles side by side, cols to a row, in
// grid order, the top rows in the first and the rest in the second (which may be empty). Each core decodes one, so a
// frame takes about half the time. Only the first may carry the tables; the board keeps them for the packets after.
//
// Decoding is TJpgDec from pools we keep (LovyanGFX's drawJpg takes 3.9 KB of the heap a frame, which fails often
// here). Each block it yields is turned into the panel's pixels here, doubled when the scale is 2, and sent by DMA
// while the next is decoded; the two cores take turns on the bus.
static uint8_t pool[POOL];
static uint8_t tables[640];
static uint16_t tablesLen;
static SemaphoreHandle_t busLock;

struct Part {
  const uint8_t *jpg; uint32_t jpgLen, pos;          // read as SOI, tables, the rest when it has none of its own
  bool abbreviated;
  int k, cols, x0, y0, ntiles, base;                 // base: the first strip tile this part holds
  const uint16_t *at;                                // where each tile of the strip goes, as a grid index
  lgfx::swap565_t *dma[2]; uint8_t flip;
  uint8_t *pool;
  bool ok;
};

static uint32_t jpgIn(void *dev, uint8_t *buf, uint32_t len) {
  Part *f = (Part *)dev;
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
  Part *f = (Part *)dev;
  int w = r->right - r->left + 1, h = r->bottom - r->top + 1;
  int t = f->base + (r->top / TILE) * f->cols + r->left / TILE;   // which tile of the strip
  if (t >= f->ntiles) return 1;                                   // the strip's padding
  int gx = (f->at[t] % f->cols) * TILE + r->left % TILE, gy = (f->at[t] / f->cols) * TILE + r->top % TILE;
  const lgfx::bgr888_t *px = (const lgfx::bgr888_t *)bitmap;
  lgfx::swap565_t *out = f->dma[f->flip ^= 1];        // the other one may still be going out
  int k = f->k, W = w * k;
  for (int y = 0; y < h; y++) {
    lgfx::swap565_t *row = out + y * k * W;
    for (int x = 0; x < w; x++, px++) {
      lgfx::swap565_t c(px->r, px->g, px->b);
      for (int i = 0; i < k; i++) row[x * k + i] = c;
    }
    for (int i = 1; i < k; i++) memcpy(row + i * W, row, W * sizeof *row);
  }
  xSemaphoreTake(busLock, portMAX_DELAY);
  lcd.pushImageDMA(f->x0 + gx * k, f->y0 + gy * k, W, h * k, out);
  xSemaphoreGive(busLock);
  return 1;
}

static bool decodePart(Part *f) {
  lgfxJdec jd;
  if (lgfx_jd_prepare(&jd, jpgIn, f->pool, POOL, f) != JDR_OK) return false;
  return lgfx_jd_decomp(&jd, jpgOut, 0) == JDR_OK;
}

// The second core's decoder: a task on core 0 (beside the link, which only needs moments), woken per frame. Its
// stack is taken from the heap at boot (videoBegin), when 4 KB in one piece still exist (static memory is full), and
// the task starts with the first video: started during setup, it kept the board from booting.
#define HELPER_STACK 4096
static Part *job;
static SemaphoreHandle_t jobGo, jobDone;
static StackType_t *helperStack;
static StaticTask_t helperTask;
static bool helperUp;
static void helper(void *) {
  for (;;) {
    xSemaphoreTake(jobGo, portMAX_DELAY);
    job->ok = decodePart(job);
    xSemaphoreGive(jobDone);
  }
}

// Keeps a JPEG's tables (every segment before its SOF).
static bool keepTables(const uint8_t *j, uint32_t n) {
  uint32_t i = 2;
  while (i + 4 <= n && j[i] == 0xFF && j[i + 1] != 0xC0) i += 2 + (j[i + 2] << 8 | j[i + 3]);
  if (i + 4 > n || i - 2 > sizeof tables) return false;
  tablesLen = i - 2;
  memcpy(tables, j + 2, tablesLen);
  return true;
}

// Where the top part ends: the first JPEG's height, in strip tiles.
static int jpegTiles(const uint8_t *j, uint32_t n, int cols) {
  for (uint32_t i = 2; i + 9 < n && j[i] == 0xFF;) {
    if (j[i + 1] == 0xC0) return (j[i + 5] << 8 | j[i + 6]) / TILE * cols;
    i += 2 + (j[i + 2] << 8 | j[i + 3]);
  }
  return -1;
}

static bool drawFrame(uint8_t *p, uint32_t n) {
  const uint32_t H = VIDEO_SEQ_AT + 1;
  if (n < H + 3 || p[0] != 'T') return false;
  int k = p[1], cols = p[2], rows = p[3], bits = cols * rows;
  bool key = p[4] & 1;
  uint32_t hdr = H + (bits + 7) / 8;
  if (k < 1 || k > 2 || !bits || bits > MAX_TILES || cols * TILE * k > 480 || rows * TILE * k > 320 || hdr + 2 >= n) return false;
  uint32_t len1 = p[hdr] | p[hdr + 1] << 8;
  const uint8_t *j1 = p + hdr + 2, *j2 = j1 + len1;
  if (hdr + 2 + len1 > n) return false;
  uint32_t len2 = n - (hdr + 2 + len1);

  uint8_t *tail = p + cap - VIDEO_TAIL;               // this slot's workspace
  lgfx::swap565_t *dma = (lgfx::swap565_t *)tail;
  uint16_t *at = (uint16_t *)(tail + TAIL_DMA);
  int ntiles = 0;
  for (int i = 0; i < bits; i++) if (p[H + i / 8] >> (i % 8) & 1) at[ntiles++] = i;
  if (key && !keepTables(j1, len1)) return false;
  if (!tablesLen) return false;                       // no tables yet: the first packet was lost
  Part top = {j1, len1, 0, !key, k, cols, (480 - cols * TILE * k) / 2, (320 - rows * TILE * k) / 2, ntiles, 0, at,
              {dma, dma + DMA_PX}, 0, pool, false};
  Part bottom = top;                                   // base: from the top part's height, below
  bottom.jpg = j2; bottom.jpgLen = len2; bottom.abbreviated = true;
  bottom.dma[0] = dma + 2 * DMA_PX; bottom.dma[1] = dma + 3 * DMA_PX;
  bottom.pool = tail + TAIL_DMA + TAIL_AT;
  if (len2) {
    int split = jpegTiles(j1, len1, cols);
    if (split <= 0) return false;
    bottom.base = split;
  }
  lcd.startWrite();
  bool both = len2 && helperUp;                       // no second decoder (no memory for it): this core does both
  if (both) { job = &bottom; xSemaphoreGive(jobGo); }
  top.ok = decodePart(&top);
  if (both) xSemaphoreTake(jobDone, portMAX_DELAY);
  else if (len2) bottom.ok = decodePart(&bottom);
  lcd.endWrite();
  lcd.waitDMA();                                       // the slot is given back next: nothing may still read it
  return top.ok && (!len2 || bottom.ok);
}

void videoBegin() {
  busLock = xSemaphoreCreateMutex(); jobGo = xSemaphoreCreateBinary(); jobDone = xSemaphoreCreateBinary();
  helperStack = (StackType_t *)malloc(HELPER_STACK);
}

bool videoPlaying() { return state != OFF; }

bool videoShow() {
  if (state == WANTED) {                        // lend the tiles: the dashboard stops until the video ends
    if (!helperUp && helperStack)
      helperUp = xTaskCreateStaticPinnedToCore(helper, "jpeg", HELPER_STACK, nullptr, 1, helperStack, &helperTask, 0);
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
