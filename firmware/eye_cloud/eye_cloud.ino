// ESP32-C3 Super Mini - cloud animation player for a 128x64 SSD1306 OLED.
// Downloads index.txt + NAME.anim files from GitHub Pages and plays them.
//
// Wiring: OLED SDA -> GPIO5, SCL -> GPIO6, VCC -> 3V3, GND -> GND
// Serial (115200): type an animation name to play it, "next" to skip, "list" to list.
#include <Wire.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include "secrets.h"   // WIFI_SSID, WIFI_PASS, BASE_URL

#define SCREEN_W 128
#define SCREEN_H 64
#define OLED_ADDR 0x3C
#define FRAME_BYTES 1024
#define MAX_ANIMS 200
#define MAX_FILE_BYTES (150 * 1024)  // largest .anim we will hold in RAM
#define LOOPS_PER_ANIM 2             // auto mode: loops before moving to the next one

Adafruit_SSD1306 display(SCREEN_W, SCREEN_H, &Wire, -1);

String names[MAX_ANIMS];
int nameCount = 0;
int currentIdx = -1;

uint8_t prevFrame[FRAME_BYTES];
uint8_t curFrame[FRAME_BYTES];

void showText(const char *l1, const char *l2 = "") {
  display.clearDisplay();
  display.setTextSize(1);
  display.setTextColor(SSD1306_WHITE);
  display.setCursor(0, 8);
  display.println(l1);
  display.setCursor(0, 24);
  display.println(l2);
  display.display();
}

void connectWiFi() {
  showText("Connecting WiFi...", WIFI_SSID);
  WiFi.mode(WIFI_STA);
  WiFi.setTxPower(WIFI_POWER_8_5dBm);  // many C3 Super Minis fail to join at full power
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  unsigned long t0 = millis();
  while (WiFi.status() != WL_CONNECTED) {
    if (millis() - t0 > 20000) {
      showText("WiFi failed", "check secrets.h");
      Serial.printf("WiFi failed, status=%d\n", (int)WiFi.status());
      delay(3000);
      t0 = millis();
      WiFi.disconnect();
      WiFi.begin(WIFI_SSID, WIFI_PASS);
    }
    delay(200);
  }
  Serial.print("WiFi OK, IP ");
  Serial.println(WiFi.localIP());
}

// Download url into a freshly malloc'd buffer. Returns nullptr on failure.
uint8_t *download(const String &url, size_t &len) {
  len = 0;
  WiFiClientSecure client;
  client.setInsecure();  // public data only; no certificate check
  HTTPClient http;
  http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
  http.setTimeout(15000);
  if (!http.begin(client, url)) return nullptr;
  int code = http.GET();
  if (code != 200) {
    Serial.printf("GET %s -> %d\n", url.c_str(), code);
    http.end();
    return nullptr;
  }
  int total = http.getSize();  // -1 if chunked
  size_t cap = (total > 0) ? (size_t)total : 32 * 1024;
  if (cap > MAX_FILE_BYTES) { http.end(); return nullptr; }
  uint8_t *buf = (uint8_t *)malloc(cap + 1);
  if (!buf) { http.end(); return nullptr; }
  WiFiClient *stream = http.getStreamPtr();
  unsigned long lastData = millis();
  while (http.connected() && (total < 0 || len < (size_t)total)) {
    size_t avail = stream->available();
    if (avail) {
      if (len + avail > cap) {
        if (total > 0 || cap * 2 > MAX_FILE_BYTES) { free(buf); http.end(); return nullptr; }
        cap *= 2;
        uint8_t *nb = (uint8_t *)realloc(buf, cap + 1);
        if (!nb) { free(buf); http.end(); return nullptr; }
        buf = nb;
      }
      len += stream->readBytes(buf + len, avail);
      lastData = millis();
    } else {
      if (millis() - lastData > 10000) break;
      delay(2);
    }
  }
  http.end();
  buf[len] = 0;
  return buf;
}

bool loadIndex() {
  size_t len;
  uint8_t *buf = download(String(BASE_URL) + "index.txt", len);
  if (!buf) return false;
  nameCount = 0;
  String text((char *)buf);
  free(buf);
  int start = 0;
  while (start < (int)text.length() && nameCount < MAX_ANIMS) {
    int end = text.indexOf('\n', start);
    if (end < 0) end = text.length();
    String line = text.substring(start, end);
    line.trim();
    if (line.length()) names[nameCount++] = line;
    start = end + 1;
  }
  Serial.printf("%d animation(s) in index\n", nameCount);
  return nameCount > 0;
}

// Decode the next frame from data (pos advances). Returns false if data ran out.
bool decodeFrame(const uint8_t *data, size_t len, size_t &pos) {
  int n = 0;
  while (n < FRAME_BYTES) {
    if (pos >= len) return false;
    uint8_t b = data[pos++];
    if (b == 0) {
      if (pos >= len) return false;
      uint8_t run = data[pos++];
      while (run-- && n < FRAME_BYTES) curFrame[n++] = 0;
    } else {
      curFrame[n++] = b;
    }
  }
  for (int i = 0; i < FRAME_BYTES; i++) {
    prevFrame[i] ^= curFrame[i];  // prevFrame now holds the real frame
  }
  return true;
}

// Plays one animation. loops<=0 means play until a serial command arrives.
// Returns a typed-in command (if any) via cmd.
bool playAnim(const String &name, int loops, String &cmd) {
  showText("Loading...", name.c_str());
  size_t len;
  uint8_t *data = download(String(BASE_URL) + "anims/" + name + ".anim", len);
  if (!data) { showText("Download failed", name.c_str()); delay(1500); return false; }
  if (len < 8 || memcmp(data, "ANIM", 4) != 0) { free(data); showText("Bad file", name.c_str()); delay(1500); return false; }
  uint16_t frames = data[4] | (data[5] << 8);
  uint16_t delayMs = data[6] | (data[7] << 8);
  Serial.printf("Playing %s: %u frames, %u ms, %u bytes\n", name.c_str(), frames, delayMs, (unsigned)len);

  int done = 0;
  while (loops <= 0 || done < loops) {
    memset(prevFrame, 0, FRAME_BYTES);
    size_t pos = 8;
    for (uint16_t f = 0; f < frames; f++) {
      unsigned long t0 = millis();
      if (!decodeFrame(data, len, pos)) break;
      display.clearDisplay();
      display.drawBitmap(0, 0, prevFrame, SCREEN_W, SCREEN_H, SSD1306_WHITE);
      display.display();
      if (Serial.available()) {
        cmd = Serial.readStringUntil('\n');
        cmd.trim();
        if (cmd.length()) { free(data); return true; }
      }
      long wait = (long)delayMs - (long)(millis() - t0);
      if (wait > 0) delay(wait);
    }
    done++;
  }
  free(data);
  return true;
}

void setup() {
  Serial.begin(115200);
  Wire.begin(5, 6);
  if (!display.begin(SSD1306_SWITCHCAPVCC, OLED_ADDR)) {
    Serial.println("SSD1306 not found");
    for (;;) delay(1000);
  }
  display.clearDisplay();
  connectWiFi();
  showText("Loading list...");
  while (!loadIndex()) {
    showText("No index found", "check BASE_URL");
    delay(4000);
    if (WiFi.status() != WL_CONNECTED) connectWiFi();
  }
}

void loop() {
  if (WiFi.status() != WL_CONNECTED) connectWiFi();

  String cmd = "";
  currentIdx = (currentIdx + 1) % nameCount;
  playAnim(names[currentIdx], LOOPS_PER_ANIM, cmd);

  // A typed command interrupts auto mode.
  while (cmd.length()) {
    String c = cmd;
    cmd = "";
    if (c.equalsIgnoreCase("next")) break;
    if (c.equalsIgnoreCase("list")) {
      for (int i = 0; i < nameCount; i++) Serial.println(names[i]);
      break;
    }
    if (c.equalsIgnoreCase("reload")) { loadIndex(); currentIdx = -1; break; }
    for (int i = 0; i < nameCount; i++) {
      if (names[i].equalsIgnoreCase(c)) {
        currentIdx = i;
        playAnim(names[i], 0, cmd);  // loop until another command
        break;
      }
    }
  }
}
