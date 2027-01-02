// Custom Tidbyt firmware: joins Wi-Fi (setup portal if it can't), downloads
// a GIF from IMAGE_URL, loops it, and re-checks for a new image periodically.
#include <Arduino.h>
#include <WiFi.h>
#include <WiFiManager.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>
#include <Preferences.h>
#include <ESP32-HUB75-MatrixPanel-I2S-DMA.h>
#include <AnimatedGIF.h>
#include <time.h>
#include <HTTPUpdate.h>
#include "version.h"
#include <WebServer.h>
#include <ESPmDNS.h>
#include <Fonts/FreeSansBold9pt7b.h>
#include <Fonts/TomThumb.h>

static const char *DEFAULT_URL = "https://jonfak.github.io/tidbyt-push/";
static const uint32_t REFRESH_MS = 60 * 1000;

// Pin map read from the board's own boot log (Tidbyt Gen 1, FM6124 panel).
static HUB75_I2S_CFG::i2s_pins PINS = {5, 23, 4, 2, 22, 32, 25, 21, 26, 19, -1, 18, 27, 15};

MatrixPanel_I2S_DMA *panel;
AnimatedGIF gif;
Preferences prefs;
String imageUrl;
struct Slide { uint8_t *buf; size_t len; uint32_t secs; char tz[48]; };  // tz set = on-board clock
static const int MAX_SLIDES = 16;
Slide slides[MAX_SLIDES];
int slideCount = 0, current = 0;
String lastEtag;
uint32_t lastCheck = 0;

void showText(const char *l1, const char *l2 = "") {
  panel->clearScreen();
  panel->setTextColor(panel->color565(0, 180, 255));
  panel->setCursor(1, 4);  panel->print(l1);
  panel->setCursor(1, 18); panel->print(l2);
}

void drawLine(GIFDRAW *d) {
  uint8_t *s = d->pPixels;
  uint16_t *pal = d->pPalette;
  int y = d->iY + d->y;
  for (int x = 0; x < d->iWidth; x++) {
    uint8_t c = s[x];
    if (d->ucHasTransparency && c == d->ucTransparent) continue;
    uint16_t p = pal[c];
    panel->drawPixelRGB888(d->iX + x, y, (p >> 8) & 0xF8, (p >> 3) & 0xFC, (p << 3) & 0xF8);
  }
}

// GET a URL into a new PSRAM buffer. Returns HTTP code; 304 = unchanged.
int download(const String &url, uint8_t **out, size_t *outLen, const char *etag = nullptr, String *newEtag = nullptr) {
  WiFiClientSecure tls; tls.setInsecure();
  HTTPClient http;
  http.begin(tls, url);
  const char *keys[] = {"ETag"}; http.collectHeaders(keys, 1);
  if (etag && *etag) http.addHeader("If-None-Match", etag);
  int code = http.GET();
  if (code != 200) { http.end(); return code; }
  int len = http.getSize();
  if (len <= 0 || len > 400000) { http.end(); return -2; }
  uint8_t *buf = (uint8_t *)ps_malloc(len + 1);
  if (!buf) buf = (uint8_t *)malloc(len + 1);
  if (!buf) { http.end(); return -3; }
  WiFiClient *st = http.getStreamPtr();
  size_t got = 0; uint32_t t0 = millis();
  while (got < (size_t)len && millis() - t0 < 20000) {
    int n = st->readBytes(buf + got, len - got);
    if (n > 0) got += n;
  }
  if (newEtag) *newEtag = http.header("ETag");
  http.end();
  if (got != (size_t)len) { free(buf); return -4; }
  buf[len] = 0;
  *out = buf; *outLen = len;
  return 200;
}

// Check playlist.txt; if it changed, download every slide and swap them in.
void refresh() {
  uint8_t *pl; size_t plLen; String etag;
  int code = download(imageUrl + "playlist.txt", &pl, &plLen, lastEtag.c_str(), &etag);
  if (code != 200) { if (code != 304) Serial.printf("playlist -> %d\n", code); return; }
  Slide fresh[MAX_SLIDES]; int n = 0;
  char *save; char *line = strtok_r((char *)pl, "\n", &save);
  for (; line && n < MAX_SLIDES; line = strtok_r(nullptr, "\n", &save)) {
    if (line[0] == '#' || !line[0]) continue;
    char file[64]; unsigned secs = 8;
    if (sscanf(line, "%63s %u", file, &secs) < 1) continue;
    Slide s{nullptr, 0, secs ? secs : 8, ""};
    if (!strncmp(file, "clock:", 6)) { strlcpy(s.tz, file + 6, sizeof s.tz); fresh[n++] = s; continue; }
    int c = download(imageUrl + file, &s.buf, &s.len);
    if (c == 200) fresh[n++] = s; else Serial.printf("%s -> %d\n", file, c);
  }
  free(pl);
  if (!n) return;  // keep showing the old set
  for (int i = 0; i < slideCount; i++) free(slides[i].buf);
  memcpy(slides, fresh, sizeof(Slide) * n);
  slideCount = n; current = 0; lastEtag = etag;
  Serial.printf("playlist: %d apps\n", n);
}

// ---- Sleep / wake over the home network ----
// GET http://tidbyt.local/sleep  -> screen off      GET /wake -> back on
// GET /toggle                    -> flip it         GET /status -> "asleep" or "awake"
// Sleep ends on its own after 12 hours, in case a wake request is missed.
volatile bool sleeping = false;
volatile uint32_t sleptAt = 0;
const uint32_t MAX_SLEEP_MS = 12UL * 3600 * 1000;
WebServer server(80);

void setSleep(bool on) { sleeping = on; if (on) sleptAt = millis(); }

// Night mode: dark from 10pm to 7am Los Angeles time, every day. A manual /wake or
// /sleep wins until the next switch-over.
const char *NIGHT_TZ = "PST8PDT,M3.2.0,M11.1.0";
const int NIGHT_START = 22, NIGHT_END = 7;
int lastNight = -1;   // -1 until the time is known

void nightCheck() {
  time_t now = time(nullptr);
  if (now < 1700000000) return;          // clock not synced yet
  setenv("TZ", NIGHT_TZ, 1); tzset();
  struct tm t; localtime_r(&now, &t);
  int night = (t.tm_hour >= NIGHT_START || t.tm_hour < NIGHT_END) ? 1 : 0;
  if (night != lastNight) {
    if (lastNight != -1 || night) setSleep(night);   // at boot, only act if it's night
    lastNight = night;
  }
}

void serverTask(void *) {
  server.on("/sleep", [] { setSleep(true); server.send(200, "text/plain", "asleep\n"); });
  server.on("/wake", [] { setSleep(false); server.send(200, "text/plain", "awake\n"); });
  server.on("/toggle", [] { setSleep(!sleeping); server.send(200, "text/plain", sleeping ? "asleep\n" : "awake\n"); });
  server.on("/status", [] { server.send(200, "text/plain", String(sleeping ? "asleep" : "awake") + " (night mode 10pm-7am), slide " + String(current + 1) + " of " + String(slideCount) + ", firmware v" + String(FW_VERSION) + "\n"); });
  server.begin();
  for (;;) { server.handleClient(); vTaskDelay(pdMS_TO_TICKS(20)); }
}

// Wait up to ms, but stop early if the sign is told to sleep.
void nap(uint32_t ms) {
  uint32_t end = millis() + ms;
  while ((int32_t)(end - millis()) > 0 && !sleeping) delay(min<uint32_t>(50, end - millis()));
}

// ---- Over-the-air updates ----
// Every 30 minutes (and at boot), read fw-version.txt from the site. If it's higher than
// this build's FW_VERSION, download firmware.bin, install it into the spare slot and reboot.
// A failed or partial download changes nothing: the current firmware keeps running.
const uint32_t OTA_CHECK_MS = 30UL * 60 * 1000;
uint32_t lastOta = 0;

void otaCheck() {
  // Up to 3 tries, a few seconds apart: right after boot the network is often not quite ready.
  int latest = 0, code = 0;
  for (int attempt = 1; attempt <= 3 && latest <= 0; attempt++) {
    if (attempt > 1) delay(3000 * (attempt - 1));
    WiFiClientSecure tls; tls.setInsecure();
    HTTPClient http;
    http.begin(tls, imageUrl + "fw-version.txt?t=" + String(millis()));
    code = http.GET();
    latest = code == 200 ? http.getString().toInt() : 0;
    http.end();
    if (latest <= 0) Serial.printf("ota: check %d failed (HTTP %d)\n", attempt, code);
  }
  Serial.printf("ota: running v%d, site has v%d\n", FW_VERSION, latest);
  if (latest <= FW_VERSION) return;
  showText("Updating", ("to v" + String(latest)).c_str());
  WiFiClientSecure tls2; tls2.setInsecure();
  httpUpdate.rebootOnUpdate(true);
  t_httpUpdate_return r = httpUpdate.update(tls2, imageUrl + "firmware.bin");
  Serial.printf("ota: result %d %s\n", r, httpUpdate.getLastErrorString().c_str());
}

void setup() {
  Serial.begin(115200);
  HUB75_I2S_CFG cfg(64, 32, 1, PINS);
  cfg.driver = HUB75_I2S_CFG::FM6124;
  cfg.clkphase = false;
  panel = new MatrixPanel_I2S_DMA(cfg);
  panel->begin();
  panel->setBrightness8(100);

  prefs.begin("tidbyt");
  imageUrl = prefs.getString("url", DEFAULT_URL);
  if (imageUrl.endsWith(".gif") || imageUrl.endsWith(".webp")) { imageUrl = DEFAULT_URL; prefs.putString("url", imageUrl); }  // old single-image setting
  if (!imageUrl.endsWith("/")) imageUrl += "/";

  showText("Wi-Fi...", "");
  WiFiManager wm;
  WiFiManagerParameter urlParam("url", "Playlist base URL", imageUrl.c_str(), 200);
  wm.addParameter(&urlParam);
  wm.setAPCallback([](WiFiManager *) { showText("Join Wi-Fi", "TIDBYT-SETUP"); });
  wm.setConfigPortalTimeout(0);
  wm.autoConnect("TIDBYT-SETUP");
  if (String(urlParam.getValue()) != imageUrl && strlen(urlParam.getValue())) {
    imageUrl = urlParam.getValue();
    prefs.putString("url", imageUrl);
  }
  Serial.printf("connected, url=%s\n", imageUrl.c_str());
  MDNS.begin("tidbyt");
  MDNS.addService("http", "tcp", 80);
  xTaskCreatePinnedToCore(serverTask, "web", 4096, nullptr, 1, nullptr, 0);
  Serial.printf("sleep/wake: http://tidbyt.local/sleep  or  http://%s/sleep\n", WiFi.localIP().toString().c_str());
  showText("Loading", "");
  configTime(0, 0, "pool.ntp.org", "time.google.com");
  gif.begin(LITTLE_ENDIAN_PIXELS);
  otaCheck(); lastOta = millis();
  refresh();
  lastCheck = millis();
}

// ---- Clock, drawn on the board from internet time ----
// Big bold time with a blinking colon, the date underneath, and a "sky line"
// along the bottom: the whole day as a color gradient (night, dawn, day, dusk),
// bright for the part of the day that's passed, with a sun dot at "now".

struct Sky { float h; uint8_t r, g, b; };
static const Sky SKY[] = {
  {0, 10, 15, 60}, {5, 20, 25, 80}, {6.5, 255, 110, 40}, {8, 0, 160, 255}, {16.5, 0, 160, 255},
  {18, 255, 90, 60}, {19.5, 120, 40, 170}, {21, 10, 15, 60}, {24, 10, 15, 60}};

uint16_t skyColor(float h, float bright) {
  int i = 0;
  while (i < 7 && h > SKY[i + 1].h) i++;
  float k = (h - SKY[i].h) / (SKY[i + 1].h - SKY[i].h);
  auto mix = [&](uint8_t a, uint8_t b) { return (uint8_t)((a + (b - a) * k) * bright); };
  return panel->color565(mix(SKY[i].r, SKY[i + 1].r), mix(SKY[i].g, SKY[i + 1].g), mix(SKY[i].b, SKY[i + 1].b));
}

int clockColonX = -1;  // where the colon goes (-1 until the time is drawn), so it can blink without a full redraw

void drawColon(bool on) {
  if (clockColonX < 0) return;
  uint16_t c = on ? panel->color565(255, 255, 255) : 0;
  panel->fillRect(clockColonX, 6, 2, 2, c);
  panel->fillRect(clockColonX, 12, 2, 2, c);
}

void drawClock(const char *tz) {
  setenv("TZ", tz, 1); tzset();
  struct tm t;
  panel->clearScreen();
  if (!getLocalTime(&t, 100)) { clockColonX = -1; showText("Syncing", "time..."); return; }

  char hh[3], mm[3], ap[3], wd[4], md[8];
  int h12 = t.tm_hour % 12 == 0 ? 12 : t.tm_hour % 12;
  snprintf(hh, sizeof hh, "%d", h12);
  strftime(mm, sizeof mm, "%M", &t);
  strftime(ap, sizeof ap, "%p", &t);
  strftime(wd, sizeof wd, "%a", &t);
  strftime(md, sizeof md, "%b %e", &t);
  for (char *p = wd; *p; p++) *p = toupper(*p);
  for (char *p = md; *p; p++) *p = toupper(*p);

  // Time: measure, then center "H:MM" plus a small AM/PM.
  panel->setFont(&FreeSansBold9pt7b);
  int16_t x1, y1; uint16_t wh, wm, hgt;
  panel->getTextBounds(hh, 0, 15, &x1, &y1, &wh, &hgt);
  panel->getTextBounds(mm, 0, 15, &x1, &y1, &wm, &hgt);
  int total = wh + 4 + wm + 2 + 7;
  int x = (64 - total) / 2;
  panel->setTextColor(panel->color565(255, 255, 255));
  panel->setCursor(x, 15); panel->print(hh);
  clockColonX = x + wh + 1;
  drawColon(true);
  panel->setCursor(x + wh + 4, 15); panel->print(mm);

  panel->setFont(&TomThumb);
  panel->setTextColor(skyColor(t.tm_hour + t.tm_min / 60.0f, 1.0f));
  panel->setCursor(x + wh + 4 + wm + 2, 7); panel->print(ap);

  // Date: weekday in the sky's color, the rest dim.
  int dw = (strlen(wd) + 1 + strlen(md)) * 4 - 1;
  int dx = (64 - dw) / 2;
  panel->setTextColor(skyColor(t.tm_hour + t.tm_min / 60.0f, 1.0f));
  panel->setCursor(dx, 25); panel->print(wd);
  panel->setTextColor(panel->color565(130, 130, 130));
  panel->setCursor(dx + (strlen(wd) + 1) * 4, 25); panel->print(md);
  panel->setFont(nullptr);

  // Sky line: the day left to right; the part that's passed is bright.
  float nowH = t.tm_hour + t.tm_min / 60.0f;
  int sun = (int)(nowH / 24.0f * 64);
  for (int c = 0; c < 64; c++) {
    float ch = c * 24.0f / 64;
    panel->drawFastVLine(c, 30, 2, skyColor(ch, c <= sun ? 1.0f : 0.25f));
  }
  panel->fillRect(max(0, sun - 1), 28, 2, 4, panel->color565(255, 220, 120));
}

void loop() {
  if (millis() - lastCheck > REFRESH_MS) { lastCheck = millis(); refresh(); }
  if (millis() - lastOta > OTA_CHECK_MS) { lastOta = millis(); otaCheck(); }
  nightCheck();
  if (sleeping && millis() - sleptAt > MAX_SLEEP_MS) setSleep(false);
  if (sleeping) {
    panel->setBrightness8(0);
    panel->clearScreen();
    while (sleeping && millis() - sleptAt <= MAX_SLEEP_MS) { delay(500); nightCheck(); }
    panel->setBrightness8(100);
    return;
  }
  if (!slideCount) { delay(1000); return; }
  // Pick the slide from the internet clock: position = (ms since 1970) mod loop length.
  // The manager page does the same math, so its "Now showing" matches the sign.
  uint32_t until;
  {
    uint32_t totalMs = 0;
    for (int i = 0; i < slideCount; i++) totalMs += slides[i].secs * 1000;
    struct timeval tv; gettimeofday(&tv, nullptr);
    if (tv.tv_sec > 1700000000 && totalMs > 0) {
      uint64_t nowMs = (uint64_t)tv.tv_sec * 1000 + tv.tv_usec / 1000;
      uint32_t pos = nowMs % totalMs;
      int i = 0;
      while (pos >= slides[i].secs * 1000) { pos -= slides[i].secs * 1000; i++; }
      current = i;
      until = millis() + (slides[i].secs * 1000 - pos);
    } else {
      until = millis() + slides[current % slideCount].secs * 1000;   // clock not synced yet
    }
  }
  Slide &sl = slides[current % slideCount];

  if (sl.tz[0]) {
    // Redraw only when the minute changes, so it never flickers.
    int lastMin = -1;
    while (millis() < until && !sleeping) {
      time_t now = time(nullptr);
      int m = now / 60;
      if (m != lastMin) { drawClock(sl.tz); lastMin = m; }
      drawColon(now % 2 == 0);   // blink once a second; only the colon's pixels change
      nap(200);
    }
  } else {
    panel->clearScreen();  // once per app, not every loop
    while (millis() < until && !sleeping) {
      if (!gif.open(sl.buf, sl.len, drawLine)) { nap(until - millis()); break; }
      int frames = 0;
      while (millis() < until && !sleeping && gif.playFrame(true, nullptr)) frames++;
      gif.close();
      // A still image (one frame): it's drawn, so just hold it.
      if (frames == 0 && millis() < until) nap(until - millis());
    }
  }
  current = (current + 1) % slideCount;
}
