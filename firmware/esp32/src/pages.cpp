// custom pages (tft-notify page): widgets flow in two columns. They come after the built-in screens, all through
// one table entry: the page on screen is the copy in `page`.
#include "ui_core.h"

static Rect slots[MAX_WIDGETS];
static int pageH;                       // the page's full height: taller than the screen scrolls
static Spring sPage[MAX_WIDGETS];

void layoutPage() {
  int x = 8, y = 36, rowH = 0, col2 = 0;
  for (int i = 0; i < page.nw; i++) {
    Widget &w = page.w[i];
    bool half = !strcmp(w.type, "gauge") || !strcmp(w.type, "big") || (!strcmp(w.type, "kv") && w.nrows <= 3);
    int h = !strcmp(w.type, "gauge") ? 132 : !strcmp(w.type, "big") ? 84 : !strcmp(w.type, "bar") ? 52 : !strcmp(w.type, "spark") ? 88
            : !strcmp(w.type, "kv") ? 30 + 22 * w.nrows : 76;
    if (!half && col2) { y += rowH + 6; col2 = 0; rowH = 0; }
    int wd = half ? 229 : 464;
    slots[i] = {(int16_t)(x + (col2 ? 235 : 0)), (int16_t)y, (int16_t)wd, (int16_t)h};
    rowH = max(rowH, h);
    if (half && !col2) col2 = 1;
    else { y += rowH + 6; col2 = 0; rowH = 0; }
  }
  pageH = y + rowH - 36;
}

static void widget(Spr &s, int ox, int oy, const Widget &w, const Rect &r, int i) {
  card(s, ox, oy, r);
  uint16_t c = w.hasColor ? w.color : page.color;
  char b[48];
  float v = sPage[i].x;
  if (!strcmp(w.type, "gauge")) {
    int cx = r.x + r.w / 2, cy = r.y + 62;
    if (w.hasColor) ring(s, ox, oy, cx, cy, 50, 40, v / w.max, col::CARD2, col::CARD, solidArc, (void *)(uintptr_t)c);
    else ring(s, ox, oy, cx, cy, 50, 40, v / w.max, col::CARD2, col::CARD, heatArc, nullptr);
    snprintf(b, sizeof b, "%g", roundf(v * 10) / 10);
    text(s, ox, oy, cx, cy, b, &fonts::FreeSansBold18pt7b, col::TEXT, middle_center);
    if (w.unit[0]) text(s, ox, oy, cx, cy + 22, w.unit, &fonts::FreeSans9pt7b, col::DIM, middle_center);
    text(s, ox, oy, cx, r.y + r.h - 12, w.label, &fonts::FreeSansBold9pt7b, col::DIM, middle_center);
  } else if (!strcmp(w.type, "big")) {
    cardTitle(s, ox, oy, r, w.label);
    if (w.hasValue) snprintf(b, sizeof b, "%g", roundf(v * 10) / 10); else strlcpy(b, w.text, sizeof b);
    const lgfx::IFont *f = w.hasValue ? &fonts::FreeSansBold24pt7b : &fonts::FreeSansBold18pt7b;
    text(s, ox, oy, r.x + 14, r.y + 56, b, f, c, middle_left);
    if (w.unit[0]) text(s, ox, oy, r.x + 22 + textW(s, b, f), r.y + 62, w.unit, &fonts::FreeSans12pt7b, col::DIM, middle_left);
  } else if (!strcmp(w.type, "bar")) {
    cardTitle(s, ox, oy, r, w.label);
    snprintf(b, sizeof b, "%g / %g %s", roundf(v * 10) / 10, w.max, w.unit);
    text(s, ox, oy, r.x + r.w - 14, r.y + 16, b, &fonts::FreeSans9pt7b, col::TEXT, middle_right);
    hbar(s, ox, oy, r.x + 14, r.y + 32, r.w - 28, 10, v / w.max, w.hasColor ? c : heat(v / w.max * 100));
  } else if (!strcmp(w.type, "spark")) {
    cardTitle(s, ox, oy, r, w.label);
    if (w.nvalues) {
      snprintf(b, sizeof b, "%g %s", w.values[w.nvalues - 1], w.unit);
      text(s, ox, oy, r.x + r.w - 14, r.y + 16, b, &fonts::FreeSansBold9pt7b, col::TEXT, middle_right);
      float lo = w.values[0], hi = w.values[0];
      for (int k = 0; k < w.nvalues; k++) { lo = fminf(lo, w.values[k]); hi = fmaxf(hi, w.values[k]); }
      spark(s, ox, oy, {(int16_t)(r.x + 14), (int16_t)(r.y + 30), (int16_t)(r.w - 28), (int16_t)(r.h - 40)}, w.values, w.nvalues, c, true, lo, hi);
    }
  } else if (!strcmp(w.type, "kv")) {
    for (int k = 0; k < w.nrows; k++) {
      int y = r.y + 20 + k * 22;
      text(s, ox, oy, r.x + 14, y, w.rows[k].k, &fonts::FreeSans9pt7b, col::DIM, middle_left);
      text(s, ox, oy, r.x + r.w - 14, y, w.rows[k].v, &fonts::FreeSansBold9pt7b, col::TEXT, middle_right);
    }
  } else {   // text
    char lines[3][96];
    int n = wrap(s, w.text, &fonts::FreeSans9pt7b, r.w - 28, lines, 3);
    for (int k = 0; k < n; k++) text(s, ox, oy, r.x + 14, r.y + 18 + k * 20, lines[k], &fonts::FreeSans9pt7b, col::TEXT, middle_left);
  }
}

static void draw(Spr &s, int ox, int oy, const Rect &tile, int dx) {
  for (int i = 0; i < page.nw; i++) if (visible(slots[i], tile, dx)) widget(s, ox + dx, oy, page.w[i], slots[i], i);
}

static void regions(Regions &out) {
  uint32_t h = strHash(page.id) ^ page.show;
  for (int i = 0; i < page.nw; i++) h = mixHash(h, (uint32_t)(sPage[i].x * 10));
  out.add(CONTENT, h);
}

static int height() { return pageH + 8; }

static void animate() { for (int i = 0; i < page.nw && screen >= SC_BUILTIN; i++) sPage[i].step(page.w[i].value, dt, 6); }

static void enter(int sc) {   // copy it out of the model
  xSemaphoreTake(modelLock, portMAX_DELAY);
  page = model.pages[sc - SC_BUILTIN];
  xSemaphoreGive(modelLock);
  layoutPage();
  for (int i = 0; i < page.nw; i++) sPage[i].snap(page.w[i].value);
}

const Screen pageScreen = {   // no name: tft-esp screen finds a page by its id; title and icon: the page's own
  .name = nullptr, .title = nullptr, .icon = nullptr,
  .draw = draw, .regions = regions, .animate = animate, .height = height, .enter = enter,
};
