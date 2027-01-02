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
  showText("Loading", "");
  configTime(0, 0, "pool.ntp.org", "time.google.com");
  gif.begin(LITTLE_ENDIAN_PIXELS);
  refresh();
  lastCheck = millis();
}

// Draw the time from the board's own clock (synced from the internet).
void drawClock(const char *tz) {
  setenv("TZ", tz, 1); tzset();
  struct tm t;
  panel->clearScreen();
  if (!getLocalTime(&t, 100)) { showText("Syncing", "time..."); return; }
  char hm[6], ap[3], date[12];
  strftime(hm, sizeof hm, "%I:%M", &t);
  const char *h = hm[0] == '0' ? hm + 1 : hm;          // 7:20, not 07:20
  strftime(ap, sizeof ap, "%p", &t);
  strftime(date, sizeof date, "%a %b %e", &t);
  panel->setTextSize(2);
  panel->setTextColor(panel->color565(255, 255, 255));
  int w = strlen(h) * 12 - 2;
  panel->setCursor((64 - w - 12) / 2, 3); panel->print(h);
  panel->setTextSize(1);
  panel->setTextColor(panel->color565(0, 180, 255));
  panel->setCursor((64 - w - 12) / 2 + w + 2, 3); panel->print(ap);
  panel->setTextColor(panel->color565(120, 120, 120));
  panel->setCursor((64 - (int)strlen(date) * 6) / 2 + 1, 23); panel->print(date);
}

void loop() {
  if (millis() - lastCheck > REFRESH_MS) { lastCheck = millis(); refresh(); }
  if (!slideCount) { delay(1000); return; }
  Slide &sl = slides[current % slideCount];
  uint32_t until = millis() + sl.secs * 1000;

  if (sl.tz[0]) {
    // Redraw only when the minute changes, so it never flickers.
    int lastMin = -1;
    while (millis() < until) {
      time_t now = time(nullptr);
      int m = now / 60;
      if (m != lastMin) { drawClock(sl.tz); lastMin = m; }
      delay(200);
    }
  } else {
    panel->clearScreen();  // once per app, not every loop
    while (millis() < until) {
      if (!gif.open(sl.buf, sl.len, drawLine)) { delay(until - millis()); break; }
      int frames = 0;
      while (millis() < until && gif.playFrame(true, nullptr)) frames++;
      gif.close();
      // A still image (one frame): it's drawn, so just hold it.
      if (frames == 0 && millis() < until) delay(until - millis());
    }
  }
  current = (current + 1) % slideCount;
}
