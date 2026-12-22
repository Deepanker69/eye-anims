// ---------- the fun UI: icons, menu carousel, loading / status / game screens ----------
// Only drawing here; the logic (what happens on a tap or hold) lives in eye_hub.ino.
// (Arduino appends this tab after eye_hub.ino: it sees eye_hub.ino's globals, but eye_hub.ino does not see
//  globals or #defines from here - shared ones live in ui.h / eye_hub.ino. No default arguments in this file:
//  the Arduino prototype generator copies them.)

void textCentered(const char *t, int y, int size, uint16_t color) {
  int w = (int)strlen(t) * 6 * size;
  display.setTextSize(size);
  display.setTextColor(color);
  display.setTextWrap(false);
  display.setCursor((SCREEN_W - w) / 2, y);
  display.print(t);
  display.setTextWrap(true);
}

// inverted title bar; with n > 0 also shows where you are in a list (dots, or "3/12" for long lists)
void headerBar(const char *title, int sel, int n) {
  display.fillRect(0, 0, SCREEN_W, 11, W_);
  display.drawPixel(0, 0, B_); display.drawPixel(127, 0, B_);            // rounded corners
  display.drawPixel(0, 10, B_); display.drawPixel(127, 10, B_);
  display.setTextSize(1);
  display.setTextColor(B_);
  display.setTextWrap(false);
  display.setCursor(4, 2);
  display.print(title);
  if (n > 0 && n <= 9) {
    for (int i = 0; i < n; i++) {
      int x = 123 - (n - 1 - i) * 6;
      if (i == sel) display.fillCircle(x, 5, 2, B_); else display.drawPixel(x, 5, B_);
    }
  } else if (n > 9) {
    char b[10];
    snprintf(b, sizeof b, "%d/%d", sel + 1, n);
    display.setCursor(124 - 6 * strlen(b), 2);
    display.print(b);
  }
  display.setTextColor(W_);
  display.setTextWrap(true);
}

void wifiGlyph(int x, int y, int arcs, uint16_t c) {   // (x, y) = bottom dot; arcs 0..3
  display.fillCircle(x, y, 1, c);
  for (int i = 1; i <= arcs && i <= 3; i++) display.drawCircleHelper(x, y, 3 * i + 1, 0x1 | 0x2, c);
}

// a pair of rounded robot eyes (same style as the built-in face), lookX / lookY shift them
void eyePair(int cx, int cy, int w, int h, int gap, int lookX, int lookY, bool blink) {
  for (int e = -1; e <= 1; e += 2) {
    int ex = cx + e * (gap + w) / 2 - w / 2 + lookX;
    if (blink) display.fillRect(ex, cy + lookY - 1, w, 2, W_);
    else display.fillRoundRect(ex, cy - h / 2 + lookY, w, h, min(w, h) / 4, W_);
  }
}

void sadEyes(int cx, int cy, int w, int h, int gap) {      // eyes with droopy outer lids
  eyePair(cx, cy, w, h, gap, 0, 0, false);
  for (int e = -1; e <= 1; e += 2) {
    int ex = cx + e * (gap + w) / 2 - w / 2;
    int top = cy - h / 2;
    if (e < 0) display.fillTriangle(ex - 1, top - 1, ex + w, top - 1, ex - 1, top + h / 2, B_);
    else display.fillTriangle(ex - 1, top - 1, ex + w, top - 1, ex + w, top + h / 2, B_);
  }
}

void icon(int id, int cx, int cy) {
  uint32_t t = millis();
  switch (id) {
    case IC_EYES: {
      bool blink = (t % 2600) < 150;
      int look = (int)((t / 900) % 3) * 2 - 2;
      eyePair(cx, cy, 12, 17, 6, look, 0, blink);
      break;
    }
    case IC_CLOCK: {
      int sx = cx + 12, sy = cy - 9;                 // a little sun peeks out behind the clock
      float spin = (t / 80 % 360) * PI / 180;
      for (int a = 0; a < 8; a++) {
        float ang = a * PI / 4 + spin;
        display.drawLine(sx + cosf(ang) * 6, sy + sinf(ang) * 6, sx + cosf(ang) * 8, sy + sinf(ang) * 8, W_);
      }
      display.fillCircle(sx, sy, 4, W_);
      display.fillCircle(cx, cy, 13, B_);
      display.drawCircle(cx, cy, 12, W_);
      for (int k = 0; k < 12; k += 3) {
        float a = k * PI / 6;
        display.drawPixel(cx + (int)(10 * sinf(a)), cy - (int)(10 * cosf(a)), W_);
      }
      float hA, mA;
      struct tm tmv;
      if (timeOk() && getLocalTime(&tmv, 0)) { mA = tmv.tm_min * PI / 30; hA = (tmv.tm_hour % 12 + tmv.tm_min / 60.0f) * PI / 6; }
      else { mA = (t / 40 % 360) * PI / 180; hA = mA / 12; }
      display.drawLine(cx, cy, cx + (int)(8 * sinf(mA)), cy - (int)(8 * cosf(mA)), W_);
      display.drawLine(cx, cy, cx + (int)(5 * sinf(hA)), cy - (int)(5 * cosf(hA)), W_);
      display.fillCircle(cx, cy, 1, W_);
      break;
    }
    case IC_GAMES: {
      int b = (t / 400) % 2;
      display.fillRoundRect(cx - 16, cy - 8, 32, 17, 7, W_);
      display.fillRect(cx - 11, cy - 1, 9, 3, B_);
      display.fillRect(cx - 8, cy - 4, 3, 9, B_);
      display.fillCircle(cx + 6, cy + 2, 2, b ? B_ : W_);
      if (!b) display.drawCircle(cx + 6, cy + 2, 2, B_);
      display.fillCircle(cx + 10, cy - 2, 2, B_);
      break;
    }
    case IC_INFO:
      display.drawCircle(cx, cy, 12, W_);
      display.fillCircle(cx, cy - 6, 2, W_);
      display.fillRect(cx - 1, cy - 2, 3, 8, W_);
      display.fillRect(cx - 3, cy + 6, 7, 2, W_);
      break;
    case IC_FLAPPY: {
      int bob = ((t / 250) % 2) ? -1 : 1;
      int y = cy + bob;
      display.fillCircle(cx, y, 9, W_);
      display.fillCircle(cx + 4, y - 3, 3, B_);
      display.drawPixel(cx + 5, y - 3, W_);
      display.fillTriangle(cx + 8, y, cx + 15, y + 2, cx + 8, y + 4, W_);
      if (bob < 0) display.fillRoundRect(cx - 8, y, 9, 5, 2, B_); else display.fillRoundRect(cx - 8, y - 3, 9, 5, 2, B_);
      break;
    }
    case IC_DINO: {
      int leg = (t / 150) % 2;
      display.fillRect(cx - 8, cy - 3, 12, 10, W_);            // body
      display.fillRect(cx - 1, cy - 12, 12, 9, W_);            // head
      display.fillRect(cx + 5, cy - 10, 2, 2, B_);             // eye
      display.fillRect(cx + 6, cy - 5, 5, 1, B_);              // mouth
      display.fillTriangle(cx - 16, cy - 1, cx - 8, cy - 3, cx - 8, cy + 4, W_);   // tail
      display.fillRect(cx + 4, cy, 4, 2, W_);                  // arm
      display.fillRect(cx - 6, cy + 7, 3, leg ? 5 : 3, W_);    // legs
      display.fillRect(cx, cy + 7, 3, leg ? 3 : 5, W_);
      break;
    }
    case IC_CLOUDGAME: {
      int tilt = ((t / 300) % 3) - 1;
      display.fillRoundRect(cx - 13, cy + 4, 26, 9, 3, W_);
      display.drawLine(cx, cy + 4, cx + tilt * 4, cy - 6, W_);
      display.drawLine(cx + 1, cy + 4, cx + 1 + tilt * 4, cy - 6, W_);
      display.fillCircle(cx + tilt * 4, cy - 8, 5, W_);
      display.fillCircle(cx + 8, cy + 8, 2, B_);
      break;
    }
    case IC_CLAUDE: {
      int r = 11 + (((t / 400) % 2) ? 1 : 0);
      for (int k = 0; k < 4; k++) {                       // 4-point sparkle
        float a = k * PI / 2 + (t / 50 % 360) * PI / 720;
        display.fillTriangle(cx + cosf(a) * r, cy + sinf(a) * r, cx + cosf(a + 0.5f) * 3, cy + sinf(a + 0.5f) * 3, cx + cosf(a - 0.5f) * 3, cy + sinf(a - 0.5f) * 3, W_);
      }
      display.fillCircle(cx, cy, 3, W_);
      display.fillCircle(cx + 13, cy - 9, 2, W_);
      break;
    }
    case IC_POWER: {
      display.drawRoundRect(cx - 14, cy - 8, 26, 16, 3, W_);
      display.fillRect(cx + 12, cy - 3, 3, 6, W_);
      int fill = 4 + (int)((t / 300) % 4) * 5;                 // charging animation
      display.fillRect(cx - 12, cy - 6, fill, 12, W_);
      display.fillTriangle(cx - 1, cy - 7, cx - 6, cy + 1, cx, cy + 1, B_);
      display.fillTriangle(cx + 1, cy - 1, cx - 2, cy + 7, cx + 5, cy - 1, B_);
      break;
    }
    case IC_WIFI:
      wifiGlyph(cx, cy + 8, 1 + (int)((t / 350) % 3), W_);
      display.drawCircleHelper(cx, cy + 8, 13, 0x1 | 0x2, W_);
      break;
    case IC_BT:                                               // Bluetooth rune
      display.drawLine(cx - 6, cy - 6, cx + 6, cy + 6, W_);
      display.drawLine(cx - 6, cy + 6, cx + 6, cy - 6, W_);
      display.drawLine(cx, cy - 12, cx, cy + 12, W_);
      display.drawLine(cx, cy - 12, cx + 6, cy - 6, W_);
      display.drawLine(cx, cy + 12, cx + 6, cy + 6, W_);
      break;
    case IC_PET: {                                            // paw print, toes wiggle
      int w = ((t / 350) % 2) ? 1 : 0;
      display.fillRoundRect(cx - 8, cy - 1, 16, 12, 6, W_);
      display.fillCircle(cx - 11, cy - 5 - w, 3, W_);
      display.fillCircle(cx - 4, cy - 10 + w, 3, W_);
      display.fillCircle(cx + 4, cy - 10 - w, 3, W_);
      display.fillCircle(cx + 11, cy - 5 + w, 3, W_);
      break;
    }
    case IC_FOCUS: {                                          // tomato with a ticking hand
      display.fillCircle(cx, cy + 2, 11, W_);
      display.fillTriangle(cx - 5, cy - 11, cx + 5, cy - 11, cx, cy - 6, W_);
      display.drawFastVLine(cx, cy - 14, 4, W_);
      float a = (t / 125 % 60) * PI / 30;
      display.drawLine(cx, cy + 2, cx + (int)(8 * sinf(a)), cy + 2 - (int)(8 * cosf(a)), B_);
      display.fillCircle(cx, cy + 2, 1, B_);
      break;
    }
    case IC_BACK: {
      int nudge = ((t / 300) % 2) ? -2 : 0;
      display.fillTriangle(cx - 13 + nudge, cy, cx - 3 + nudge, cy - 9, cx - 3 + nudge, cy + 9, W_);
      display.fillRect(cx - 3 + nudge, cy - 3, 15, 7, W_);
      break;
    }
  }
}

// One frame of the menu carousel. offset > 0 while the next item slides in from the right.
// press = 0..100 while the sensor is being held (fills the bar at the bottom), -1 = show the hint instead.
void drawCarousel(const char *title, int sel, int n, const char *const *labels, const int *icons, const bool *wifi,
                  int offset, int press) {
  display.clearDisplay();
  headerBar(title, sel, n);
  int cx = SCREEN_W / 2 + offset, cy = 25 + (press > 0 ? 1 : 0);
  icon(icons[sel], cx, cy);
  if (wifi && wifi[sel]) wifiGlyph(cx + 20, cy - 4, 2 + (int)((millis() / 400) % 2), W_);
  if (offset) {
    int prev = (sel - 1 + n) % n;
    icon(icons[prev], cx - 72, 25);
  } else {
    int wig = ((millis() / 350) % 2) ? 1 : 0;                  // little "tap for next" arrow that wiggles
    display.fillTriangle(121 + wig, 22, 121 + wig, 30, 125 + wig, 26, W_);
  }
  const char *lab = labels[sel];
  int size = strlen(lab) <= 10 ? 2 : 1;
  textCentered(lab, size == 2 ? 39 : 43, size, W_);
  if (press > 0) {
    int w = (SCREEN_W - 8) * min(press, 100) / 100;
    display.drawRoundRect(3, 57, SCREEN_W - 6, 7, 3, W_);
    display.fillRoundRect(4, 58, w, 5, 2, W_);
  } else if (press < 0) {
    textCentered("tap=next  hold=go", 56, 1, W_);
  }
  display.display();
}

// "loading" screen with curious little eyes and bouncing dots; call it often, it redraws every 60 ms.
// loadingWhat (global in eye_hub.ino): optional line above "loading", e.g. a game title. Never a file name.
void loadingFrame() {
  static uint32_t last = 0;
  uint32_t t = millis();
  if (t - last < 60) return;
  last = t;
  display.clearDisplay();
  int look = ((t / 700) % 2) ? 5 : -5;
  eyePair(64, 18, 16, 20, 10, look, -2, (t % 1900) < 120);
  if (loadingWhat.length()) textCentered(loadingWhat.c_str(), 36, loadingWhat.length() <= 10 ? 1 : 1, W_);
  textCentered("loading", loadingWhat.length() ? 46 : 40, 1, W_);
  for (int i = 0; i < 3; i++) {
    float ph = (t / 90 + i * 4) % 12;
    int up = ph < 6 ? (int)(sinf(ph / 6.0f * PI) * 4) : 0;
    display.fillCircle(56 + i * 8, 59 - up, 2, W_);
  }
  display.display();
}

void sadScreen(const char *l1, const char *l2) {
  display.clearDisplay();
  sadEyes(64, 16, 18, 20, 12);
  textCentered(l1, 36, 1, W_);
  textCentered(l2, 48, 1, W_);
  display.display();
}

void connectingFrame(const String &ssid) {
  uint32_t t = millis();
  display.clearDisplay();
  wifiGlyph(64, 30, (int)((t / 350) % 4), W_);
  display.drawCircleHelper(64, 30, 13, 0x1 | 0x2, W_);
  textCentered("connecting to", 38, 1, W_);
  String s = ssid.length() > 21 ? ssid.substring(0, 21) : ssid;
  textCentered(s.c_str(), 50, 1, W_);
  display.display();
}

// Eyes open up from a line, look around and blink under the name.
void bootAnimation(const char *version) {
  for (int step = 0; step <= 10; step++) {           // open
    display.clearDisplay();
    eyePair(64, 18, 22, 2 + step * 2, 14, 0, 0, false);
    display.display();
    delay(25);
  }
  for (int i = 0; i < 18; i++) {
    uint32_t t0 = millis();
    display.clearDisplay();
    int look = i < 6 ? -6 * i / 6 : (i < 12 ? -6 + 12 * (i - 6) / 6 : 6 - 6 * (i - 12) / 6);
    eyePair(64, 20, 22, 22, 14, look, 0, i == 14 || i == 15);
    textCentered("EyeBot", 40, 2, W_);
    display.setTextSize(1);
    display.setCursor(SCREEN_W - 6 * strlen(version), 0);
    display.print(version);
    display.display();
    long w = 70 - (long)(millis() - t0);
    if (w > 0) delay(w);
  }
}

// Start screen shared by every game: animated icon, title, alternating hints. Returns false if the player quits.
bool gameStartScreen(const char *title, int iconId) {
  evPress = evTap = evHold = evLong = false;
  while (true) {
    if (gameQuit()) return false;
    if (take(evPress)) return true;
    uint32_t t = millis();
    display.clearDisplay();
    display.drawRoundRect(0, 0, SCREEN_W, SCREEN_H, 6, W_);
    icon(iconId, 64, 15);
    int size = strlen(title) <= 10 ? 2 : 1;
    textCentered(title, size == 2 ? 30 : 33, size, W_);
    if ((t / 1500) % 2 == 0) { if ((t / 300) % 4 != 3) textCentered("tap to start!", 52, 1, W_); }
    else textCentered("hold 2s = quit", 52, 1, W_);
    display.display();
    delay(30);
  }
}

void drawGameOver(const char *title, uint32_t score, uint32_t best, bool isNewBest, uint32_t since) {
  char b[32];
  display.clearDisplay();
  display.fillRect(0, 0, SCREEN_W, 11, W_);
  textCentered(title, 2, 1, B_);
  snprintf(b, sizeof b, "%lu", (unsigned long)score);
  textCentered(b, 16, 3, W_);
  if (isNewBest) {
    if ((since / 250) % 2 == 0) textCentered("NEW BEST!", 42, 1, W_);
    for (int i = 0; i < 4; i++) {                          // sparkles
      int x = (i < 2) ? 10 + i * 12 : 106 + (i - 2) * 12, y = 22 + ((since / 120 + i * 3) % 6);
      display.drawFastHLine(x - 2, y, 5, W_);
      display.drawFastVLine(x, y - 2, 5, W_);
    }
  } else {
    snprintf(b, sizeof b, "best %lu", (unsigned long)best);
    textCentered(b, 42, 1, W_);
  }
  textCentered("tap=again  hold=quit", 55, 1, W_);
  display.display();
}

void infoScreen(const char *version, const char *ble, int phones, const char *ip) {
  display.clearDisplay();
  headerBar("INFO", -1, 0);
  icon(IC_EYES, 18, 30);
  display.setTextSize(1);
  display.setTextColor(W_);
  display.setCursor(38, 15); display.print("v"); display.print(version);
  display.setCursor(38, 26); display.print(ble);
  display.setCursor(38, 37); display.print(phones); display.print(phones == 1 ? " phone" : " phones");
  display.setCursor(38, 48); display.print(ip);
  display.display();
}

// QR code (tools/make_qr.py) as dark modules on a white 64 x 64 square at (x, y): 2 px per module, 3 px quiet zone.
void drawQr(int x, int y) {
  display.fillRect(x, y, 64, 64, W_);
  for (int r = 0; r < QR_APP_SIZE; r++)
    for (int c = 0; c < QR_APP_SIZE; c++)
      if (QR_APP[r * QR_APP_BPR + c / 8] & (0x80 >> (c & 7))) display.fillRect(x + 3 + c * 2, y + 3 + r * 2, 2, 2, B_);
}

void setupScreen(const char *ble, bool authed) {
  uint32_t t = millis();
  display.clearDisplay();
  display.setTextSize(1);
  display.setTextColor(W_);
  if (authed) {
    headerBar("HELLO!", -1, 0);
    eyePair(22, 34, 10, 14, 6, ((t / 800) % 2) ? 2 : -2, 0, (t % 2400) < 140);
    display.setCursor(44, 18); display.print("App connected!");
    display.setCursor(44, 32); display.print("Now enter your");
    display.setCursor(44, 42); display.print("WiFi in the app");
  } else {
    drawQr(0, 0);
    display.setCursor(70, 4); display.print("Hello!");
    display.setCursor(70, 18); display.print("Scan me");
    display.setCursor(70, 28); display.print("to open");
    display.setCursor(70, 38); display.print("the app");
    display.setCursor(70, 54); display.print(ble + (strlen(ble) > 4 ? strlen(ble) - 4 : 0));   // last 4: "CC52"
    if ((t / 500) % 2) display.fillTriangle(66, 30, 66, 36, 63, 33, W_);                       // little arrow at the code
  }
  display.display();
}

// Info, second page: the link code (QR made on the robot, see cloud.ino) that lets a phone control it over the internet.
// state: 0 off, 1 connecting, 2 online.
void linkScreen(int state) {
  display.clearDisplay();
  display.fillRect(0, 0, 64, 64, W_);
  if (linkQrN) {
    int px = 2, off = (64 - linkQrN * px) / 2;
    for (int y = 0; y < linkQrN; y++)
      for (int x = 0; x < linkQrN; x++)
        if (linkQr[y * linkQrN + x]) display.fillRect(off + x * px, off + y * px, px, px, B_);
  }
  display.setTextSize(1);
  display.setTextColor(W_);
  display.setCursor(70, 2); display.print("Internet");
  display.setCursor(70, 12); display.print("link:");
  display.setCursor(70, 26); display.print("scan it");
  display.setCursor(70, 36); display.print("in the app");
  display.setCursor(70, 54); display.print(state == 2 ? "online" : (state == 1 ? "offline" : "off"));
  display.display();
}

// Info, first page: the QR code that opens the app.
// Info, last page: factory reset. pct < 0 = not touched yet; 0..100 = how long the finger has been held.
void resetScreen(int pct) {
  display.clearDisplay();
  headerBar("FACTORY RESET", -1, 0);
  display.setTextSize(1);
  display.setTextColor(W_);
  if (pct < 0) {
    textCentered("Erases Wi-Fi, phones,", 16, 1, W_);
    textCentered("link code and pet", 26, 1, W_);
    textCentered("HOLD 6 s = reset", 42, 1, W_);
    textCentered("tap = cancel", 53, 1, W_);
  } else {
    textCentered("Keep holding...", 18, 1, W_);
    textCentered("let go = cancel", 30, 1, W_);
    display.drawRoundRect(8, 44, 112, 12, 3, W_);
    display.fillRoundRect(10, 46, constrain(pct, 0, 100) * 108 / 100, 8, 2, W_);
  }
  display.display();
}

void qrInfoScreen(const char *version) {
  uint32_t t = millis();
  display.clearDisplay();
  drawQr(0, 0);
  display.setTextSize(1);
  display.setTextColor(W_);
  display.setCursor(70, 4); display.print("Scan me");
  display.setCursor(70, 14); display.print("for the");
  display.setCursor(70, 24); display.print("app!");
  display.setCursor(70, 42); display.print("v"); display.print(version);
  if ((t / 700) % 2) { display.setCursor(70, 54); display.print("tap=more"); }
  display.display();
}

// A new phone wants to connect. pin == 0: touch-to-pair (fallback); otherwise the 6-digit number the phone shows too.
// Both choices are always visible; the bar shows the time left.
void pairScreen(uint32_t elapsed, uint32_t total, uint32_t pin) {
  uint32_t t = millis();
  display.clearDisplay();
  if (pin) {
    char b[10];
    snprintf(b, sizeof b, "%03lu %03lu", (unsigned long)(pin / 1000) % 1000, (unsigned long)pin % 1000);
    textCentered("Same on your phone?", 2, 1, W_);
    textCentered(b, 14, 2, W_);
    display.fillRoundRect(16, 35, 96, 11, 3, W_);
    textCentered("TAP ME = yes", 37, 1, B_);
    textCentered("hold = no", 47, 1, W_);
  } else {
    int bob = ((t / 300) % 2) ? 1 : 0;
    eyePair(64, 12 + bob, 14, 18, 12, ((t / 600) % 2) ? 4 : -4, 0, (t % 2100) < 120);
    textCentered("New phone?", 25, 1, W_);
    display.fillRoundRect(16, 35, 96, 11, 3, W_);                // the main choice, inverted so it stands out
    textCentered("TAP ME = allow", 37, 1, B_);
    textCentered("hold = no", 47, 1, W_);
  }
  int w = (int)((SCREEN_W - 8) * (total - min(elapsed, total)) / total);
  display.drawRoundRect(3, 57, SCREEN_W - 6, 7, 3, W_);
  if (w > 0) display.fillRoundRect(4, 58, w, 5, 2, W_);
  display.display();
}

// ---------- notifications, calls, Claude usage, battery ----------

// word-wrapped text, 21 characters per line at size 1; returns the number of lines drawn
int wrapText(const char *s, int x, int y, int maxLines) {
  int lines = 0, len = strlen(s), i = 0;
  display.setTextSize(1);
  display.setTextColor(W_);
  while (i < len && lines < maxLines) {
    int n = len - i > 21 ? 21 : len - i;
    if (i + n < len) {                                       // break at the last space if there is one
      int sp = n;
      while (sp > 8 && s[i + sp] != ' ') sp--;
      if (sp > 8) n = sp;
    }
    char b[22];
    memcpy(b, s + i, n); b[n] = 0;
    if (lines == maxLines - 1 && i + n < len && n > 2) { b[n - 2] = '.'; b[n - 1] = '.'; }
    display.setCursor(x, y + lines * 10);
    display.print(b);
    lines++;
    i += n;
    while (i < len && s[i] == ' ') i++;
  }
  return lines;
}

void notifScreen(const char *app, const char *title, const char *msg, uint32_t since) {
  display.clearDisplay();
  int slide = since < 200 ? (200 - since) / 12 : 0;          // banner drops in
  display.fillRoundRect(0, -slide, SCREEN_W, 12, 3, W_);
  display.setTextSize(1);
  display.setTextColor(B_);
  display.setCursor(14, 2 - slide); display.print(app);
  display.fillCircle(6, 5 - slide, 3, B_);                   // little "new" dot
  struct tm tmv;
  if (timeOk() && getLocalTime(&tmv, 0)) {
    char b[6]; snprintf(b, sizeof b, "%02d:%02d", tmv.tm_hour, tmv.tm_min);
    display.setCursor(SCREEN_W - 32, 2 - slide); display.print(b);
  }
  display.setTextColor(W_);
  int y = 16;
  if (title[0]) { display.setCursor(0, y); display.print(title); display.drawFastHLine(0, y + 9, min((int)strlen(title) * 6, 127), W_); y += 13; }
  wrapText(msg, 0, y, title[0] ? 3 : 4);
  display.display();
}

void callScreen(const char *app, const char *name, uint32_t since) {
  display.clearDisplay();
  int wob = ((since / 90) % 4) - 1;                          // the handset shakes while it rings
  if (wob > 1) wob = 0;
  int cx = 64 + wob * 2, cy = 13;
  display.fillRoundRect(cx - 12, cy - 6, 8, 12, 3, W_);      // handset: two ends + a bar
  display.fillRoundRect(cx + 4, cy - 6, 8, 12, 3, W_);
  display.fillRect(cx - 8, cy - 6, 16, 4, W_);
  if ((since / 300) % 2) { display.drawCircleHelper(cx, cy, 16, 0x1 | 0x2, W_); display.drawCircleHelper(cx, cy, 20, 0x1 | 0x2, W_); }
  const char *nm = name[0] ? name : "Unknown";
  textCentered(nm, 26, strlen(nm) <= 10 ? 2 : 1, W_);
  textCentered((String(app) + " call").c_str(), 44, 1, W_);
  textCentered("tap=no  hold=answer", 55, 1, W_);
  display.display();
}

void claudeScreen(const char *name, int h5, const char *h5reset, int d7, const char *d7reset, bool have, uint32_t age, int page, int pages) {
  display.clearDisplay();
  char head[24];
  snprintf(head, sizeof head, name[0] ? "CLAUDE %s" : "CLAUDE", name);
  headerBar(head, pages > 1 ? page : -1, pages > 1 ? pages : 0);
  display.setTextSize(1);
  display.setTextColor(W_);
  if (!have) {
    textCentered("no data yet", 22, 1, W_);
    textCentered("set up a computer:", 36, 1, W_);
    textCentered("app > Claude Code", 46, 1, W_);
    display.display();
    return;
  }
  const char *lab[2] = {"Session", "Week"};
  int val[2] = {h5, d7};
  const char *rs[2] = {h5reset, d7reset};
  for (int i = 0; i < 2; i++) {
    int y = 13 + i * 25;
    display.setCursor(0, y); display.print(lab[i]);
    char b[8];
    snprintf(b, sizeof b, val[i] < 0 ? "-" : "%d%%", val[i]);
    display.setCursor(SCREEN_W - 6 * strlen(b), y); display.print(b);
    display.drawRoundRect(0, y + 9, SCREEN_W, 7, 3, W_);
    if (val[i] > 0) display.fillRoundRect(1, y + 10, (SCREEN_W - 2) * min(val[i], 100) / 100, 5, 2, W_);
    if (rs[i][0]) { display.setCursor(0, y + 17); display.print("resets "); display.print(rs[i]); }
  }
  if (age > 600) {                                      // stale: say how old
    display.fillRect(70, 1, 57, 9, W_); display.setTextColor(B_);
    display.setCursor(72, 2); display.print((String(age / 60) + "m old").c_str()); display.setTextColor(W_);
  }
  display.display();
}

// 3 x 5 pixel digits (and '%') for the battery icon: 5 rows of 3 bits, top row in the high bits.
static const uint16_t TINY35[11] = {
  0x7B6F, 0x2C97, 0x73E7, 0x72CF, 0x5BC9, 0x79CF, 0x79EF, 0x7249, 0x7BEF, 0x7BCF,   // 0-9
  0x52A5                                                                    // %
};
static void tinyGlyph(int x, int y, uint16_t g, uint16_t c) {
  for (int i = 0; i < 15; i++)
    if (g & (1 << (14 - i))) display.drawPixel(x + i % 3, y + i / 3, c);
}

// Battery with the percentage inside: 21 x 9 at (x, y) (outline 19 x 9 + nub); a lightning bolt left of it while charging.
void batteryIcon(int x, int y, int pct, bool chg) {
  pct = constrain(pct, 0, 100);
  display.fillRect(chg ? x - 7 : x - 1, y, chg ? 29 : 23, 10, B_);
  display.drawRect(x, y, 19, 9, W_);
  display.fillRect(x + 19, y + 3, 2, 3, W_);
  char s[5];
  int n = snprintf(s, sizeof s, "%d%%", pct);
  int tx = x + (19 - (n * 4 - 1)) / 2;
  for (int i = 0; i < n; i++) tinyGlyph(tx + i * 4, y + 2, TINY35[s[i] == '%' ? 10 : s[i] - '0'], W_);
  if (chg) {
    display.drawLine(x - 3, y, x - 5, y + 4, W_);
    display.drawLine(x - 5, y + 4, x - 2, y + 4, W_);
    display.drawLine(x - 2, y + 4, x - 4, y + 8, W_);
  }
}

// Claude Code wants permission: tool + what, hold = allow (bar fills), tap = deny.
void askScreen(const char *tool, const char *what, uint32_t since, uint32_t press) {
  display.clearDisplay();
  display.fillRoundRect(0, 0, SCREEN_W, 12, 3, W_);
  display.setTextSize(1);
  display.setTextColor(B_);
  display.setCursor(4, 2); display.print("Claude asks");
  display.setCursor(SCREEN_W - 6 * strlen(tool) - 4, 2); display.print(tool);
  display.setTextColor(W_);
  wrapText(what, 0, 15, 3);
  if (press > 0) {
    int w = (SCREEN_W - 8) * min((int)press, 100) / 100;
    display.drawRoundRect(3, 55, SCREEN_W - 6, 8, 3, W_);
    display.fillRoundRect(4, 56, w, 6, 2, W_);
  } else if ((since / 1200) % 2 == 0) textCentered("hold = ALLOW", 56, 1, W_);
  else textCentered("tap = deny", 56, 1, W_);
  display.display();
}
