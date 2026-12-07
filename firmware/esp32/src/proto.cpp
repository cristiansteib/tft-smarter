// The protocol (PROTOCOL.md): JSON lines from the PC, read into the model.
#include "proto.h"
#include "gfx.h"
#include "link.h"
#include "model.h"
#include <ArduinoJson.h>

Model *modelPtr;
SemaphoreHandle_t modelLock;
volatile bool shotWanted;
char gotoWanted[65];
FakeTouch fakeTouch;

uint16_t parse565(const char *hex, uint16_t fallback) {
  if (!hex || hex[0] != '#' || strlen(hex) != 7) return fallback;
  uint32_t v = strtoul(hex + 1, nullptr, 16);
  return ((v >> 19) & 0x1F) << 11 | ((v >> 10) & 0x3F) << 5 | ((v >> 3) & 0x1F);
}

static void copyStr(char *dst, size_t n, JsonVariantConst v) { strlcpy(dst, v.is<const char *>() ? v.as<const char *>() : "", n); }
static void readPair(Pair &p, JsonArrayConst a) { copyStr(p.k, sizeof p.k, a[0]); copyStr(p.v, sizeof p.v, a[1]); }

static void readNote(Note &n, JsonObjectConst o, uint32_t now) {
  memset(&n, 0, sizeof n);
  copyStr(n.id, sizeof n.id, o["id"]); copyStr(n.lvl, sizeof n.lvl, o["lvl"]);
  copyStr(n.title, sizeof n.title, o["title"]); copyStr(n.body, sizeof n.body, o["body"]);
  copyStr(n.src, sizeof n.src, o["src"]); copyStr(n.act, sizeof n.act, o["act"]); copyStr(n.icon, sizeof n.icon, o["icon"]);
  n.prog = o["prog"].is<int>() ? constrain(o["prog"].as<int>(), 0, 100) : -1;
  for (JsonArrayConst f : o["fields"].as<JsonArrayConst>()) {
    if (n.nfields >= MAX_FIELDS) break;
    readPair(n.fields[n.nfields++], f);
  }
  n.color = parse565(o["color"] | "", 0x4D5F);
  for (float v : o["chart"].as<JsonArrayConst>()) { if (n.nchart < MAX_CHART) n.chart[n.nchart++] = v; }
  for (JsonVariantConst b : o["btn"].as<JsonArrayConst>()) { if (n.nbtn < MAX_BTN) copyStr(n.btn[n.nbtn++], sizeof n.btn[0], b); }
  n.ttl = o["ttl"] | 0;
  n.at = now;   // the time left counts from when it arrived
}

static void readPage(Page &p, JsonObjectConst o) {
  memset(&p, 0, sizeof p);
  copyStr(p.id, sizeof p.id, o["id"]); copyStr(p.title, sizeof p.title, o["title"]); copyStr(p.icon, sizeof p.icon, o["icon"]);
  p.color = parse565(o["color"] | "", 0x4D5F);
  p.show = o["show"] | 0;
  for (JsonObjectConst w : o["w"].as<JsonArrayConst>()) {
    if (p.nw >= MAX_WIDGETS) break;
    Widget &x = p.w[p.nw++];
    copyStr(x.type, sizeof x.type, w["type"]); copyStr(x.label, sizeof x.label, w["label"]);
    copyStr(x.unit, sizeof x.unit, w["unit"]); copyStr(x.text, sizeof x.text, w["text"]);
    x.hasValue = w["value"].is<float>(); x.value = w["value"] | 0.0f; x.max = w["max"] | 100.0f;
    if (x.max <= 0) x.max = 100;
    x.hasColor = w["color"].is<const char *>(); x.color = parse565(w["color"] | "", p.color);
    for (float v : w["values"].as<JsonArrayConst>()) { if (x.nvalues < MAX_CHART) x.values[x.nvalues++] = v; }
    for (JsonArrayConst r : w["rows"].as<JsonArrayConst>()) {
      if (x.nrows >= MAX_ROWS) break;
      readPair(x.rows[x.nrows++], r);
    }
  }
}

static void readNamed(Named *dst, uint8_t &n, JsonArrayConst a, uint8_t most = MAX_TOP) {
  n = 0;
  for (JsonArrayConst e : a) {
    if (n >= most) break;
    copyStr(dst[n].name, sizeof dst[0].name, e[0]); dst[n].v = e[1] | 0.0f; n++;
  }
}

static void readMetrics(JsonDocument &doc, uint32_t now) {
  Metrics &m = model.m;
  m.cpu = doc["cpu"] | 0.0f; m.ram = doc["ram"] | 0.0f;
  m.ncores = 0;
  for (int v : doc["cores"].as<JsonArrayConst>()) { if (m.ncores < MAX_CORES) m.cores[m.ncores++] = constrain(v, 0, 100); }
  m.swap = doc["swap"] | 0; m.ct = doc["ct"] | 0; m.gpu = doc["gpu"] | 0; m.gt = doc["gt"] | 0; m.vram = doc["vram"] | 0;
  m.gw = doc["gw"] | 0; m.gl = doc["gl"] | 0; m.dn = doc["dn"] | 0; m.up = doc["up"] | 0;
  for (int i = 0; i < 3; i++) m.load[i] = doc["load"][i] | 0.0f;
  copyStr(m.time, sizeof m.time, doc["time"]); m.upt = doc["upt"] | 0; m.at = now;
  m.dr = doc["dr"] | 0; m.dw = doc["dw"] | 0; m.db = doc["db"] | 0;
  if (now - model.ioHAt >= 1000) {                    // the disk history: a second apart
    model.ioHAt = now;
    uint8_t j = (model.ioHHead + model.ioHLen) % 60;
    if (model.ioHLen == 60) model.ioHHead = (model.ioHHead + 1) % 60; else model.ioHLen++;
    model.ioHist[0][j] = (uint16_t)min(m.dr / 100000u, (uint32_t)65535); model.ioHist[1][j] = (uint16_t)min(m.dw / 100000u, (uint32_t)65535);
    float use[3] = {m.cpu, m.ram, (float)m.db};
    for (int k = 0; k < 3; k++) {
      model.useHist[k][j] = (uint8_t)constrain(use[k] + 0.5f, 0.0f, 100.0f);
      model.waitHist[k][j] = (uint8_t)constrain(model.s.psi[k] + 0.5f, 0.0f, 100.0f);
    }
  }
  model.hasM = true;
  uint16_t i = (model.hHead + model.hLen) % HIST;     // history ring
  if (model.hLen == HIST) model.hHead = (model.hHead + 1) % HIST; else model.hLen++;
  model.hCpu[i] = (uint8_t)constrain(m.cpu + 0.5f, 0, 100); model.hGpu[i] = m.gpu;
  model.hDn[i] = m.dn; model.hUp[i] = m.up; model.hAt[i] = now;
}

static void readSlow(JsonDocument &doc) {
  Slow &s = model.s;
  JsonVariantConst dk = doc["docker"], cl = doc["claude"];
  s.docker = dk.is<JsonObjectConst>();
  s.dUp = dk["up"] | 0; s.dTotal = dk["total"] | 0; s.dBad = dk["bad"] | 0;
  s.claude = cl.is<JsonObjectConst>();
  s.ctx = cl["ctx"] | -1; s.s5h = cl["s5h"] | -1; s.wk = cl["wk"] | -1;
  s.reset = cl["reset"] | -1; s.busy = (cl["busy"] | 0) != 0;
  s.tok = cl["tok"] | 0; s.win = cl["win"] | 0; s.proj = cl["proj"] | -1; s.plan = cl["plan"] | 0; s.age = cl["age"] | -1;
  s.rs = cl["rs"] | -1; s.ws = cl["ws"] | -1; s.slowAt = millis();
  copyStr(s.mdl, sizeof s.mdl, cl["model"]); copyStr(s.endAt, sizeof s.endAt, cl["end"]); copyStr(s.wkAt, sizeof s.wkAt, cl["wkat"]);
  readNamed(s.top, s.ntop, doc["top"]); readNamed(s.mem, s.nmem, doc["mem"]); readNamed(s.disks, s.ndisks, doc["disks"]);
  readNamed(s.dTop, s.ndTop, dk["top"].as<JsonArrayConst>(), 8);
  s.ndBad = 0;
  for (JsonVariantConst e : dk["badList"].as<JsonArrayConst>()) { if (s.ndBad < 5) copyStr(s.dBadList[s.ndBad++], sizeof s.dBadList[0], e); }
  copyStr(s.date, sizeof s.date, doc["date"]);
  copyStr(s.user, sizeof s.user, doc["user"]);
  s.nzones = 0;
  for (JsonObjectConst e : doc["zones"].as<JsonArrayConst>()) {
    if (s.nzones >= 4) break;
    copyStr(s.zones[s.nzones].city, sizeof s.zones[0].city, e["city"]); copyStr(s.zones[s.nzones].cc, sizeof s.zones[0].cc, e["cc"]);
    s.zones[s.nzones].off = e["off"] | 0;
    s.nzones++;
  }
  s.nagents = 0;
  for (JsonObjectConst e : doc["agents"].as<JsonArrayConst>()) {
    if (s.nagents >= 8) break;
    copyStr(s.agents[s.nagents].id, sizeof s.agents[0].id, e["id"]); copyStr(s.agents[s.nagents].name, sizeof s.agents[0].name, e["n"]);
    s.agents[s.nagents].st = e["st"] | ((e["b"] | false) ? (int)AG_BUSY : (int)AG_IDLE);   // "b": an older tft-esp
    s.agents[s.nagents].secs = e["for"] | 0;
    s.agents[s.nagents].tok = e["tok"] | 0; s.agents[s.nagents].win = e["win"] | 0; s.agents[s.nagents].sub = e["sub"] | 0;
    copyStr(s.agents[s.nagents].kind, sizeof s.agents[0].kind, e["k"]); copyStr(s.agents[s.nagents].title, sizeof s.agents[0].title, e["ti"]);
    s.nagents++;
  }
  s.lat = doc["lat"] | -1;
  JsonVariantConst ai = doc["ai"];
  s.ai = ai.is<JsonObjectConst>();
  s.naiSrv = s.naiRun = 0;
  for (JsonObjectConst e : ai["srv"].as<JsonArrayConst>()) {
    if (s.naiSrv >= 3) break;
    auto &v = s.aiSrv[s.naiSrv++];
    copyStr(v.v, sizeof v.v, e["v"]); copyStr(v.at, sizeof v.at, e["at"]); v.n = e["n"] | 0; v.gb = e["gb"] | 0.0f;
  }
  for (JsonObjectConst e : ai["run"].as<JsonArrayConst>()) {
    if (s.naiRun >= 3) break;
    auto &r = s.aiRun[s.naiRun++];
    copyStr(r.n, sizeof r.n, e["n"]); copyStr(r.p, sizeof r.p, e["p"]); copyStr(r.q, sizeof r.q, e["q"]);
    r.gb = e["gb"] | 0.0f; r.vgb = e["vgb"] | 0.0f; r.ctx = e["ctx"] | 0; r.exp = e["exp"] | -1; r.s = e["s"] | 0;
  }
  JsonVariantConst io = doc["io"];
  s.io = io.is<JsonObjectConst>();
  s.niow = s.niod = 0;
  for (JsonArrayConst e : io["who"].as<JsonArrayConst>()) {
    if (s.niow >= 6) break;
    auto &w = s.iow[s.niow++];
    copyStr(w.name, sizeof w.name, e[0]); w.r = e[1] | 0.0f; w.w = e[2] | 0.0f;
    const char *k = e[3] | "";
    w.kind = !strcmp(k, "docker") ? IO_DOCKER : !strcmp(k, "service") ? IO_SERVICE : !strcmp(k, "kernel") ? IO_KERNEL : !strcmp(k, "users") ? IO_USERS : IO_PROC;
  }
  for (JsonArrayConst e : io["dev"].as<JsonArrayConst>()) {
    if (s.niod >= 2) break;
    copyStr(s.iod[s.niod].name, sizeof s.iod[0].name, e[0]); s.iod[s.niod].busy = e[1] | 0; s.iod[s.niod].ms = e[2] | 0.0f; s.niod++;
  }
  for (int i = 0; i < 3; i++) s.psi[i] = io["psi"][i] | 0.0f;
  s.fullMem = io["full"][0] | 0.0f; s.fullIo = io["full"][1] | 0.0f; s.vl = io["lvl"] | 0;
  copyStr(s.vTitle, sizeof s.vTitle, io["vt"]); copyStr(s.vWhy, sizeof s.vWhy, io["vd"]);
  s.aiPh = ai["ph"] | 0; s.aiProg = ai["prog"] | 0;
  s.aiTps = ai["tps"] | 0.0f; s.aiPps = ai["pps"] | 0.0f; s.aiLast = ai["last"] | 0.0f;
  s.aiGen = ai["gen"] | 0; s.aiLastN = ai["lastn"] | 0; s.aiReq = ai["req"] | 0; s.aiCpu = ai["cpu"] | 0;
  s.vu = ai["vu"] | 0; s.vt = ai["vt"] | 0;
  if (s.ai) {                                         // the speed history
    uint8_t i = (model.aiHHead + model.aiHLen) % 60;
    if (model.aiHLen == 60) model.aiHHead = (model.aiHHead + 1) % 60; else model.aiHLen++;
    model.aiHist[i] = s.aiPh == 2 ? (uint16_t)constrain(s.aiTps * 10, 0, 65535) : 0;
  }
  model.hasS = true;
}

// Parsing allocates from a fixed arena instead of the heap: ten lines a second of malloc and free left the heap in
// pieces too small for WiFi's buffers (a TCP client then stalled). Each line starts the arena again; a line that does
// not fit is dropped like a malformed one.
class Arena : public ArduinoJson::Allocator {
  static constexpr size_t SIZE = 16 * 1024;
  uint8_t mem[SIZE] __attribute__((aligned(8)));
  size_t used = 0, last = 0;   // last: where the newest block starts, so it can grow in place
 public:
  void reset() { used = last = 0; }
  void *allocate(size_t n) override {
    n = (n + 7) & ~size_t(7);
    if (used + n + 8 > SIZE) return nullptr;
    *(size_t *)(mem + used) = n;                 // the block's size, for reallocate
    last = used;
    used += n + 8;
    return mem + last + 8;
  }
  void deallocate(void *) override {}            // freed all at once, by reset
  void *reallocate(void *p, size_t n) override {
    if (!p) return allocate(n);
    uint8_t *b = (uint8_t *)p - 8;
    size_t old = *(size_t *)b;
    if (b == mem + last) {                       // the newest block: grow or shrink it where it is
      size_t m = (n + 7) & ~size_t(7);
      if (last + m + 8 > SIZE) return nullptr;
      *(size_t *)b = m;
      used = last + m + 8;
      return p;
    }
    void *q = allocate(n);
    if (q) memcpy(q, p, min(old, n));
    return q;
  }
};
static Arena arena;
static JsonDocument doc(&arena);   // only ever used on this core

void handleLine(const char *line, size_t len) {
  if (len == 0 || line[0] != '{') return;
  doc.clear();
  arena.reset();
  if (deserializeJson(doc, line, len)) return;
  const char *t = doc["t"] | "";
  uint32_t now = millis();
  xSemaphoreTake(modelLock, portMAX_DELAY);
  model.linkAt = now;
  if (!strcmp(t, "m")) readMetrics(doc, now);
  else if (!strcmp(t, "s")) readSlow(doc);
  else if (!strcmp(t, "n")) {
    model.nnotes = 0;
    for (JsonObjectConst o : doc["list"].as<JsonArrayConst>()) { if (model.nnotes < MAX_NOTES) readNote(model.notes[model.nnotes++], o, now); }
    model.notesGen++;
  } else if (!strcmp(t, "p")) {
    model.npages = 0;
    for (JsonObjectConst o : doc["list"].as<JsonArrayConst>()) { if (model.npages < MAX_PAGES) readPage(model.pages[model.npages++], o); }
    model.pagesGen++;
  } else if (!strcmp(t, "hi")) {
    copyStr(model.host, sizeof model.host, doc["host"]);
  } else if (!strcmp(t, "shot")) {
    shotWanted = true;
  } else if (!strcmp(t, "go")) {
    copyStr(gotoWanted, sizeof gotoWanted, doc["to"]);
  } else if (!strcmp(t, "touch")) {
    fakeTouch.x = doc["x"] | 0; fakeTouch.y = doc["y"] | 0; fakeTouch.dx = doc["dx"] | 0; fakeTouch.dy = doc["dy"] | 0;
    fakeTouch.ms = max(40, min(3000, (int)(doc["ms"] | 80)));
    fakeTouch.pending = true;
  } else if (!strcmp(t, "cfg")) {
    if (doc["bright"].is<int>()) { gfxSetBright(doc["bright"].as<int>()); linkSaveBright(); }
  }
  xSemaphoreGive(modelLock);
  if (!strcmp(t, "hi") || !strcmp(t, "m")) pcAt = now;
}
