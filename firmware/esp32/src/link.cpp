// The link's transport: WiFi (joining, USB commands to set it), the TCP server, USB, line buffers and what goes
// back to the PC. What the lines say is proto.cpp's.
#include "link.h"
#include "video.h"
#include "model.h"
#include "gfx.h"
#include "proto.h"
#include <ESPmDNS.h>
#include <Preferences.h>
#include <WiFi.h>
#include <freertos/stream_buffer.h>
#if __has_include("wifi_secrets.h")
#include "wifi_secrets.h"   // WIFI_NETWORKS {{"ssid", "password"}, ...}: not in git, see wifi_secrets.example.h
#endif
#ifndef WIFI_NETWORKS
#define WIFI_NETWORKS {}
#endif
#ifndef FW_VERSION
#define FW_VERSION "dev"
#endif

#define TCP_PORT 7777
#define HOSTNAME "tft-esp"
#define LINE_MAX 4096

volatile uint16_t statFps, statLoops, statBusy, statWorst;

// ---- WiFi: the networks built in at compile time, and one set at run time over USB (wins) ----
struct WifiNet { const char *ssid, *pass; };
static const WifiNet BUILTIN[] = WIFI_NETWORKS;
static Preferences prefs;
static String prefSsid, prefPass;
static bool wifiWanted, serverUp;
static uint8_t wfTry;
static uint32_t wfT;
static WiFiServer server(TCP_PORT);
static WiFiClient client;
static bool clientUp;
static StreamBufferHandle_t txNet;   // core 1 -> core 0: lines for the TCP client (the USB side writes directly)
uint32_t pcAt;
static volatile bool keepBright;   // the Settings screen changed the brightness: kept in flash by the link task
void linkKeepBright() { keepBright = true; }
void linkSaveBright() { prefs.putUChar("bright", gfxBright()); }
static SemaphoreHandle_t txLock;   // core 0 (hello, WiFi log) and core 1 (taps, screenshots) both write to the PC

// printf to the USB log, as one piece (never in the middle of another line)
// Never waits long for the lock: the link task calls it too, and a screenshot holds the lock until that task has
// drained the network buffer. A line that cannot get the lock in time is dropped.
static void logf(const char *fmt, ...) {
  char b[160];
  va_list ap; va_start(ap, fmt); vsnprintf(b, sizeof b, fmt, ap); va_end(ap);
  if (xSemaphoreTake(txLock, pdMS_TO_TICKS(20)) != pdTRUE) return;
  Serial.print(b);
  xSemaphoreGive(txLock);
}

static size_t candidates() { return (prefSsid.length() ? 1 : 0) + sizeof BUILTIN / sizeof BUILTIN[0]; }
static void pick(size_t i, const char *&ssid, const char *&pass) {
  if (prefSsid.length()) { if (i == 0) { ssid = prefSsid.c_str(); pass = prefPass.c_str(); return; } i--; }
  ssid = BUILTIN[i].ssid; pass = BUILTIN[i].pass;
}

static void wifiStep() {
  if (!wifiWanted) return;
  if (WiFi.status() == WL_CONNECTED) {
    if (!serverUp) {
      WiFi.setSleep(false);                       // modem sleep adds up to 100 ms to every line
      MDNS.begin(HOSTNAME);
      MDNS.addService("tftesp", "tcp", TCP_PORT);
      server.begin(); server.setNoDelay(true);
      serverUp = true;
      logf("WIFI up %s %s:%d (%s.local)\n", WiFi.SSID().c_str(), WiFi.localIP().toString().c_str(), TCP_PORT, HOSTNAME);
    }
    return;
  }
  if (serverUp) { serverUp = false; server.end(); client.stop(); clientUp = false; MDNS.end(); }
  uint32_t now = millis();
  if (wfT && now - wfT < 10000) return;           // give the attempt time
  // Not while a video plays: a join blocks this task (the one reading USB) long enough for a frame's bytes to overflow
  // the UART's buffer.
  if (videoPlaying()) return;
  const char *ssid, *pass;
  pick(wfTry++ % candidates(), ssid, pass);
  WiFi.disconnect(false, true);
  delay(50);
  WiFi.setTxPower(WIFI_POWER_19_5dBm);          // the most it has: the router may be far
  logf("WIFI joining %s\n", ssid);
  WiFi.begin(ssid, pass);
  wfT = now ? now : 1;
}

// ---- USB-only text commands: WIFI ssid|password, WIFI-, WIFI? ----
static void wifiCommand(const char *c) {
  if (!strncmp(c, "BRIGHT ", 7)) {               // BRIGHT 10..100
    gfxSetBright(atoi(c + 7)); linkSaveBright();
    logf("BRIGHT %u\n", gfxBright());
    return;
  }
  if (!strncmp(c, "WIFI scan", 9)) {             // what the board can hear (2.4 GHz only)
    WiFi.disconnect();                           // a join in progress makes the scan fail: stop it, retry after
    delay(100);
    int n = WiFi.scanNetworks();
    wfT = 0;
    for (int i = 0; i < n; i++) logf("WIFI net %d dBm ch %d %s\n", WiFi.RSSI(i), WiFi.channel(i), WiFi.SSID(i).c_str());
    logf("WIFI scan %d networks\n", n);
    WiFi.scanDelete();
    return;
  }
  if (!strncmp(c, "WIFI?", 5)) {
    logf("WIFI %s %s %s\n", !wifiWanted ? "off" : WiFi.status() == WL_CONNECTED ? "up" : "joining", WiFi.SSID().c_str(), WiFi.localIP().toString().c_str());
  } else if (!strncmp(c, "WIFI-", 5)) {
    prefs.clear(); prefSsid = ""; prefPass = ""; wfT = 0; WiFi.disconnect();
    wifiWanted = candidates() > 0;
    logf("WIFI forgotten\n");
  } else if (!strncmp(c, "WIFI ", 5)) {
    const char *bar = strchr(c + 5, '|');
    if (!bar || bar == c + 5) { logf("WIFI usage: WIFI ssid|password\n"); return; }
    prefSsid = String(c + 5).substring(0, bar - (c + 5)); prefPass = String(bar + 1);
    prefs.putString("ssid", prefSsid); prefs.putString("pass", prefPass);
    if (!wifiWanted) { WiFi.mode(WIFI_STA); WiFi.setHostname(HOSTNAME); }
    wifiWanted = true; wfT = 0; wfTry = 0; WiFi.disconnect();
    logf("WIFI saved %s\n", prefSsid.c_str());
  }
}

// one line buffer per source: USB and the network can both be talking
struct LineBuf {
  char b[LINE_MAX + 1]; size_t n; bool skip;
  uint8_t vhdr, vseq; uint32_t vlen, vgot, vstart; uint8_t *vdst;   // a video packet: its length bytes, then the frame
};
static volatile uint32_t uartErrors;   // bytes the UART lost (its buffer overflowed): in the hello line
// A packet that has not finished in 1 s lost bytes on the way: dropped, so the stream finds its feet again.
static void videoDeadline(LineBuf &L) {
  if ((L.vhdr || L.vlen) && millis() - L.vstart > 1000) {
    if (L.vdst) videoAbort();
    L.vhdr = 0; L.vlen = 0; L.vdst = nullptr; L.n = 0; L.skip = false;
  }
}
static LineBuf usbBuf, netBuf;
static void feed(LineBuf &L, uint8_t c, bool usb) {
  if (L.vhdr) {                                  // the 3 length bytes of a video packet
    L.vlen |= (uint32_t)c << (8 * (3 - L.vhdr));
    if (--L.vhdr == 0) { L.vgot = 0; L.vdst = videoClaim(L.vlen); }
    return;
  }
  if (L.vlen) {                                  // its JPEG (dropped when there is nowhere to put it)
    if (L.vdst) L.vdst[L.vgot] = c;
    if (L.vgot == VIDEO_SEQ_AT) L.vseq = c;      // its number, for the answer even when it is refused
    if (++L.vgot == L.vlen) {
      if (L.vdst) videoCommit(millis() - L.vstart); else videoRefused(L.vseq);
      L.vlen = 0; L.vdst = nullptr;
    }
    return;
  }
  if (c == 0x02 && L.n == 0) { L.vhdr = 3; L.vlen = 0; L.vstart = millis(); return; }   // a line never starts with 0x02: a video packet
  if (c == '\n' || c == '\r') {
    if (L.n && !L.skip) {
      L.b[L.n] = 0;
      if (usb && (!strncmp(L.b, "WIFI", 4) || !strncmp(L.b, "BRIGHT", 6))) wifiCommand(L.b); else handleLine(L.b, L.n);
    }
    L.n = 0; L.skip = false;
    return;
  }
  if (L.n >= LINE_MAX) { L.skip = true; return; }   // too long: dropped whole
  L.b[L.n++] = c;
}

static void linkWrite(const char *line);

// Runs on the link task, so it never waits for the lock (see logf): when a screenshot holds it, false, and it is
// tried again on the next pass.
static bool sendHello() {
  char b[256];
  snprintf(b, sizeof b, "{\"t\":\"hi\",\"proto\":1,\"fw\":\"%s\",\"board\":\"esp32\",\"w\":480,\"h\":320,\"fps\":%u,\"loops\":%u,\"busy\":%u,\"worst\":%u,\"heap\":%u,\"block\":%u,\"rssi\":%d,\"uartErr\":%u,\"up\":%lu}",
           FW_VERSION, statFps, statLoops, statBusy, statWorst, (unsigned)ESP.getFreeHeap(), (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT), linkRssi(), (unsigned)uartErrors, (unsigned long)millis());
  if (xSemaphoreTake(txLock, 0) != pdTRUE) return false;
  linkWrite(b);
  xSemaphoreGive(txLock);
  return true;
}

void linkUartWatch() { Serial.onReceiveError([](hardwareSerial_error_t) { uartErrors++; }); }

static void linkTask(void *) {
  uint32_t helloAt = 0;
  uint8_t buf[512];
  for (;;) {
    wifiStep();
    if (keepBright) { keepBright = false; linkSaveBright(); }
    int n;
    while ((n = Serial.read(buf, min((int)sizeof buf, Serial.available()))) > 0)   // in blocks: a byte at a time
      for (int i = 0; i < n; i++) feed(usbBuf, buf[i], true);                     // cannot keep up at 921600
    videoDeadline(usbBuf);
    if (serverUp) {
      WiFiClient c = server.accept();
      if (c) {                                     // the newest PC wins: an older connection may be half dead
        client.stop(); client = c; client.setNoDelay(true);
        if (netBuf.vlen && netBuf.vdst) videoAbort();   // the old connection died in the middle of a video frame
        netBuf.n = 0; netBuf.skip = false; netBuf.vhdr = 0; netBuf.vlen = 0; netBuf.vdst = nullptr;
        xStreamBufferReset(txNet); clientUp = true;
        helloAt = 0;                               // say hello right away
        logf("TCP client %s\n", client.remoteIP().toString().c_str());   // the log tells who is connected
      }
      if (clientUp && !client.connected()) { client.stop(); clientUp = false; logf("TCP closed\n"); }
      if (clientUp) {
        while ((n = client.read(buf, sizeof buf)) > 0) for (int i = 0; i < n; i++) feed(netBuf, buf[i], false);
        videoDeadline(netBuf);
        size_t m;
        while ((m = xStreamBufferReceive(txNet, buf, sizeof buf, 0)) > 0) client.write(buf, m);
      }
    }
    if ((!helloAt || millis() - helloAt > 5000) && sendHello()) helloAt = millis();
    vTaskDelay(1);
  }
}

// One line to the PC, on USB and (while it is connected) the network. The lock keeps lines whole: both cores send.
static void linkWrite(const char *line) {   // with txLock held
  Serial.println(line);
  if (clientUp) {
    xStreamBufferSend(txNet, line, strlen(line), 0);
    xStreamBufferSend(txNet, "\n", 1, 0);
  }
}

void linkSend(const char *line) {
  xSemaphoreTake(txLock, portMAX_DELAY);
  linkWrite(line);
  xSemaphoreGive(txLock);
}

// The same, waiting for room instead of dropping: screenshots send far more than the buffers hold.
void linkSendBlocking(const char *line) {
  xSemaphoreTake(txLock, portMAX_DELAY);
  Serial.println(line);                         // over USB the UART driver waits for room by itself
  if (clientUp) {
    size_t n = strlen(line), done = 0;
    while (done < n && clientUp) done += xStreamBufferSend(txNet, line + done, n - done, pdMS_TO_TICKS(2000));
    xStreamBufferSend(txNet, "\n", 1, pdMS_TO_TICKS(2000));
  }
  xSemaphoreGive(txLock);
}

bool linkWifiUp() { return wifiWanted && WiFi.status() == WL_CONNECTED; }
int linkRssi() { return linkWifiUp() ? WiFi.RSSI() : 0; }
bool linkPcConnected() { return pcAt && millis() - pcAt < 4000; }
void linkNetText(char *b, size_t n) {
  if (!wifiWanted) snprintf(b, n, "usb only");
  else if (WiFi.status() == WL_CONNECTED) snprintf(b, n, "%s", WiFi.localIP().toString().c_str());
  else { const char *s, *p; pick((wfTry + candidates() - 1) % candidates(), s, p); snprintf(b, n, "joining %s", s); }
}

void linkAlloc() {
  modelPtr = (Model *)calloc(1, sizeof(Model));
  if (!modelPtr) {                               // nothing works without it: say so, and try again from the start
    Serial.printf("no memory for the model (%u bytes; largest free block %u)\n", (unsigned)sizeof(Model),
                  (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));
    delay(2000);
    ESP.restart();
  }
  modelLock = xSemaphoreCreateMutex();
  txLock = xSemaphoreCreateMutex();
  txNet = xStreamBufferCreate(4096, 1);
}

void linkStart() {
  // the task first: its 8 KB stack needs one piece, which WiFi's setup would leave too small
  if (xTaskCreatePinnedToCore(linkTask, "link", 8192, nullptr, 2, nullptr, 0) != pdPASS)
    Serial.printf("no memory for the link task (largest free block %u)\n", (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));
  prefs.begin("tft", false);
  prefSsid = prefs.getString("ssid", ""); prefPass = prefs.getString("pass", "");
  gfxSetBright(prefs.getUChar("bright", 100));
  wifiWanted = candidates() > 0;
  if (wifiWanted) { WiFi.mode(WIFI_STA); WiFi.setHostname(HOSTNAME); }
  WiFi.onEvent([](WiFiEvent_t, WiFiEventInfo_t info) {   // why a join failed: 201 no such network, 15/202/204 password
    logf("WIFI lost, reason %d\n", info.wifi_sta_disconnected.reason);
  }, ARDUINO_EVENT_WIFI_STA_DISCONNECTED);
}
