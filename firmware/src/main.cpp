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

static const char *DEFAULT_URL = "https://jonfak.github.io/tidbyt-push/frame.gif";
static const uint32_t REFRESH_MS = 60 * 1000;

// Pin map read from the board's own boot log (Tidbyt Gen 1, FM6124 panel).
static HUB75_I2S_CFG::i2s_pins PINS = {5, 23, 4, 2, 22, 32, 25, 21, 26, 19, -1, 18, 27, 15};

MatrixPanel_I2S_DMA *panel;
AnimatedGIF gif;
Preferences prefs;
String imageUrl;
uint8_t *gifBuf = nullptr;
size_t gifLen = 0;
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

// Download the image; returns true if a new one replaced the old.
bool fetch() {
  WiFiClientSecure tls; tls.setInsecure();
  HTTPClient http;
  http.begin(tls, imageUrl);
  const char *keys[] = {"ETag"}; http.collectHeaders(keys, 1);
  if (lastEtag.length()) http.addHeader("If-None-Match", lastEtag);
  int code = http.GET();
  if (code != 200) { Serial.printf("fetch %s -> %d\n", imageUrl.c_str(), code); http.end(); return false; }
  int len = http.getSize();
  if (len <= 0 || len > 300000) { Serial.printf("bad size %d\n", len); http.end(); return false; }
  uint8_t *buf = (uint8_t *)ps_malloc(len);
  if (!buf) buf = (uint8_t *)malloc(len);
  if (!buf) { http.end(); return false; }
  WiFiClient *st = http.getStreamPtr();
  size_t got = 0; uint32_t t0 = millis();
  while (got < (size_t)len && millis() - t0 < 15000) {
    int n = st->readBytes(buf + got, len - got);
    if (n > 0) got += n;
  }
  lastEtag = http.header("ETag");
  http.end();
  if (got != (size_t)len) { free(buf); return false; }
  if (gifBuf) { gif.close(); free(gifBuf); }
  gifBuf = buf; gifLen = len;
  Serial.printf("new image: %u bytes\n", (unsigned)len);
  return true;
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

  showText("Wi-Fi...", "");
  WiFiManager wm;
  WiFiManagerParameter urlParam("url", "Image URL (.gif)", imageUrl.c_str(), 200);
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
  gif.begin(LITTLE_ENDIAN_PIXELS);
  fetch();
  lastCheck = millis();
}

void loop() {
  if (millis() - lastCheck > REFRESH_MS) { lastCheck = millis(); fetch(); }
  if (!gifBuf) { delay(1000); return; }
  if (gif.open(gifBuf, gifLen, drawLine)) {
    while (gif.playFrame(true, nullptr)) {}
    gif.close();
  }
}
