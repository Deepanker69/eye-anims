// ---------- fun: reactions, petting gestures, pet mode, focus timer ----------
// Reactions are short scenes (1-5 s) drawn here in C, so they work with every face (eyes / cute / visor):
//   surprised (a notification), eating (charger plugged in), yawn (tired: low battery / low energy),
//   grumpy + welcome back (ignored for hours), giggle / dizzy / purr (2 / 3 / 4+ quick taps),
//   hungry / bored (pet needs), happy (all needs met), break dance (focus round done).
// Pet: food, fun and energy (0-100) slowly drop and are kept in flash; feed and play from the Pet screen
// (menu), the app (PET FEED) or by playing games / petting. Focus: a Pomodoro timer (menu -> Focus).
// (Arduino appends this tab after eye_hub.ino: eye_hub.ino only calls the functions here.)

#define RX_SURPRISED 1
#define RX_EAT 2
#define RX_YAWN 3
#define RX_GRUMPY 4
#define RX_WELCOME 5
#define RX_GIGGLE 6
#define RX_DIZZY 7
#define RX_PURR 8
#define RX_HUNGRY 9
#define RX_BORED 10
#define RX_HAPPY 11
#define RX_BREAK 12
#define RX_FULL 13
static const char *const RX_NAMES[] = {"", "surprised", "eat", "yawn", "grumpy", "welcome", "giggle", "dizzy", "purr",
                                       "hungry", "bored", "happy", "break", "full"};
static const uint16_t RX_MS[] = {0, 900, 3200, 2600, 2400, 2600, 1800, 2600, 3000, 2800, 2800, 2200, 5000, 1800};

int rxReq = 0, rxReq2 = 0;                  // queued reaction (+ one to follow it: grumpy -> welcome)
uint32_t rxNeedAt = 0;                      // last pet-need / tired reaction (at most one every few minutes)
uint32_t petTouchAt = 0;                    // last real touch (for "ignored" / "welcome back")

// ---- pet state ----
int petFood = 80, petFun = 80, petEnergy = 80;
uint32_t petSavedAt = 0, petMinAt = 0, petChanged = 0;
uint16_t petFoodAcc = 0, petFunAcc = 0, petEnAcc = 0, petPetFun = 0;   // minute counters
bool petCatchUp = false;                    // offline decay applied (needs the clock)

// ---- focus ----
int focusPhase = 0;                         // 0 off, 1 working, 2 break, 3 "another round?"
uint32_t focusEndAt = 0, focusLenMs = 25UL * 60000UL;
int focusRounds = 0;

// =============================================================================================== drawing
static void fxEye(int cx, int cy, int w, int h) {
  if (w < 2 || h < 2) { display.drawFastHLine(cx - w / 2, cy, max(w, 2), W_); return; }
  int r = min(min(w, h) / 2, 10);
  display.fillRoundRect(cx - w / 2, cy - h / 2, w, h, r, W_);
}
static void fxHappy(int cx, int cy, int w, int h) {      // "^" eye: a black circle pushed up from below
  fxEye(cx, cy, w, h);
  int hr = w * 3 / 4;
  display.fillCircle(cx, cy + h / 2 + hr - h * 60 / 100, hr, B_);
}
static void fxArc(int cx, int cy, int half, int depth, bool up) {   // closed eye: "u" (up=false) or "n" (up=true)
  for (int dx = -half; dx <= half; dx++) {
    float t = (float)dx / half;
    int d = (int)roundf(depth * (1.0f - t * t));
    int y = up ? cy - d : cy + d;
    display.fillRect(cx + dx, y, 1, 3, W_);
  }
}
static void fxAngry(int cx, int cy, int w, int h, int side) {     // lids slanting down toward the nose
  fxEye(cx, cy, w, h);
  int x = cx - w / 2, y = cy - h / 2, d = h * 55 / 100;
  if (side < 0) display.fillTriangle(x - 1, y - 1, x + w + 1, y - 1, x + w + 1, y + d, B_);
  else display.fillTriangle(x - 1, y - 1, x + w + 1, y - 1, x - 1, y + d, B_);
}
static void fxHeart(int cx, int cy, int s) {
  display.fillCircle(cx - s / 2, cy - s / 4, s / 2 + 1, W_);
  display.fillCircle(cx + s / 2, cy - s / 4, s / 2 + 1, W_);
  display.fillTriangle(cx - s - 1, cy - s / 8, cx + s + 1, cy - s / 8, cx, cy + s, W_);
}
static void fxSpiral(int cx, int cy, float rot) {
  int px = cx, py = cy;
  for (int i = 1; i < 34; i++) {
    float a = i * 0.42f + rot, r = i * 0.45f;
    int x = cx + (int)(r * cosf(a)), y = cy + (int)(r * sinf(a));
    display.drawLine(px, py, x, y, W_);
    display.drawLine(px + 1, py, x + 1, y, W_);
    px = x; py = y;
  }
}
static void fxText(const char *s, int x, int y) {
  display.setTextSize(1); display.setTextColor(W_); display.setTextWrap(false);
  display.setCursor(x, y); display.print(s);
}
static void fxNote(int x, int y) {                       // a music note
  display.fillCircle(x, y, 2, W_);
  display.drawFastVLine(x + 2, y - 8, 8, W_);
  display.drawLine(x + 2, y - 8, x + 5, y - 6, W_);
}
static void fxSparkle(int x, int y, int s) {
  display.drawFastHLine(x - s, y, 2 * s + 1, W_);
  display.drawFastVLine(x, y - s, 2 * s + 1, W_);
}

static void rxDraw(int k, uint32_t t, uint32_t d) {
  const int L = 38, R = 90, CY = 32;
  float p = (float)t / d;
  display.clearDisplay();
  switch (k) {
    case RX_SURPRISED: {
      int g = min((int)(t / 12), 12);
      fxEye(L, CY, 36 + g / 2, 34 + g); fxEye(R, CY, 36 + g / 2, 34 + g);
      display.fillCircle(L, CY, 4, B_); display.fillCircle(R, CY, 4, B_);
      if ((t / 150) % 2 == 0) { display.fillRect(62, 0, 4, 9, W_); display.fillRect(62, 11, 4, 3, W_); }
      break;
    }
    case RX_EAT: {
      int bob = (t / 180) % 2 ? 2 : 0;
      fxHappy(L, 24 + bob, 34, 30); fxHappy(R, 24 + bob, 34, 30);
      int bites = min((int)(t / 700), 4);
      if (bites < 4) {
        display.fillCircle(64, 52, 8, W_);
        display.drawPixel(61, 49, B_); display.drawPixel(66, 51, B_); display.drawPixel(62, 55, B_);
        static const int8_t bx[] = {8, 5, -2, -8}, by[] = {-3, 6, 8, 2};
        for (int i = 0; i < bites; i++) display.fillCircle(64 + bx[i], 52 + by[i], 4, B_);
      }
      if ((t / 350) % 2) fxText("nom", 80, 50); else fxText("nom", 26, 50);
      for (int i = 0; i < bites * 2; i++) display.drawPixel(52 + (i * 37) % 26, 60 + (i % 3), W_);
      break;
    }
    case RX_YAWN: {
      float o = p < 0.6f ? p / 0.6f : (1.0f - p) / 0.4f;          // 0 -> 1 -> 0
      int h = 34 - (int)(28 * o);
      fxEye(L, 26, 34, h); fxEye(R, 26, 34, h);
      int ry = 2 + (int)(9 * o);
      display.fillCircle(64, 52, ry, W_);
      if (ry > 4) display.fillCircle(64, 52, ry - 2, B_);
      if (o > 0.6f) fxText("*yawn*", 46, 0);
      break;
    }
    case RX_GRUMPY: {
      int look = t < 400 ? (int)t / 50 : 8;
      fxAngry(L + look, CY + 2, 34, 26, -1); fxAngry(R + look, CY + 2, 34, 26, 1);
      if (t > 500) fxText("hmph!", 4, 2);
      break;
    }
    case RX_WELCOME: {
      int by = -(int)(fabsf(sinf(t * 0.012f)) * 6);
      fxHappy(L, 28 + by, 34, 32); fxHappy(R, 28 + by, 34, 32);
      int hy = 30 - (int)((t / 25) % 30);
      fxHeart(64, hy, 4);
      fxText("missed you!", 31, 55);
      break;
    }
    case RX_GIGGLE: {
      int j = (t / 60) % 2 ? -2 : 2;
      fxHappy(L, CY + j, 34, 32); fxHappy(R, CY - j, 34, 32);
      if ((t / 300) % 2) fxText("hehe", 4, 2); else fxText("hehe", 98, 54);
      break;
    }
    case RX_DIZZY: {
      int sway = (int)(sinf(t * 0.008f) * 4);
      fxSpiral(L + sway, CY, t * 0.012f); fxSpiral(R + sway, CY, t * 0.012f);
      for (int i = 0; i < 3; i++) {
        float a = t * 0.006f + i * 2.094f;
        fxSparkle(64 + (int)(14 * cosf(a)), 6 + (int)(3 * sinf(a)), 1);
      }
      break;
    }
    case RX_PURR: {
      int sway = (int)(sinf(t * 0.004f) * 3);
      fxArc(L + sway, CY + 2, 15, 7, true); fxArc(R + sway, CY + 2, 15, 7, true);
      int fy = 58 - (int)((t / 40) % 14);
      fxText("purr~", 92, fy);
      if ((t / 500) % 2) fxHeart(64, 14, 3);
      break;
    }
    case RX_HUNGRY: {
      bool blink = (t % 1400) < 120;
      if (blink) { fxEye(L + 6, 38, 30, 2); fxEye(R + 6, 38, 30, 2); }
      else { fxEye(L + 6, 30, 30, 28); fxEye(R + 6, 30, 30, 28); }
      display.fillRoundRect(48, 54, 32, 10, 4, W_);                 // empty bowl
      display.fillRect(50, 54, 28, 3, B_);
      fxText("hungry...", 4, 2);
      break;
    }
    case RX_BORED: {
      fxEye(L - 4, 30, 34, 28); fxEye(R - 4, 30, 34, 28);
      display.fillRect(0, 0, 128, 30, B_);                          // half-closed lids
      int n = (t / 500) % 4;
      for (int i = 0; i < n; i++) display.fillRect(100 + i * 6, 52, 2, 2, W_);
      if (t > 1200) fxText("sigh", 4, 52);
      break;
    }
    case RX_HAPPY: {
      int by = -(int)(fabsf(sinf(t * 0.01f)) * 5);
      fxHappy(L, CY + by, 36, 34); fxHappy(R, CY + by, 36, 34);
      static const uint8_t sx[] = {8, 118, 64, 20, 108}, sy[] = {8, 10, 4, 56, 54};
      for (int i = 0; i < 5; i++) if (((t / 200) + i) % 3) fxSparkle(sx[i], sy[i], 2);
      break;
    }
    case RX_BREAK: {
      int dx = (int)(sinf(t * 0.009f) * 12), by = -(int)(fabsf(sinf(t * 0.018f)) * 5);
      fxHappy(L + dx, 26 + by, 32, 30); fxHappy(R + dx, 26 + by, 32, 30);
      fxNote(10, 20 + (int)((t / 60) % 8)); fxNote(116, 24 - (int)((t / 70) % 8));
      textCentered("Break time!", 54, 1, W_);
      break;
    }
    case RX_FULL: {
      fxHappy(L, 28, 34, 32); fxHappy(R, 28, 34, 32);
      textCentered("I'm full!", 54, 1, W_);
      break;
    }
  }
}

// Plays reaction k now (blocking, ~25 fps). Ends early when a command / touch request comes in.
static void rxPlay(int k) {
  if (k <= 0 || k > RX_FULL) return;
  String prev = modeStr;
  modeStr = "react";
  say(String("EVT react=") + RX_NAMES[k]);
  evPress = evTap = evHold = evLong = false;
  uint32_t t0 = millis(), d = RX_MS[k];
  while (millis() - t0 < d) {
    uint32_t f0 = millis();
    service();
    touchUpdate();
    navTouch();
    if (pendingRequest()) break;
    rxDraw(k, millis() - t0, d);
    batOverlay(107, 0);
    display.display();
    long w = 40 - (long)(millis() - f0);
    if (w > 0) delay(w);
  }
  modeStr = prev;
}

// =============================================================================================== reactions API
bool funPending() { return rxReq != 0; }

void funRequest(int k) { if (!rxReq) rxReq = k; else if (!rxReq2 && rxReq != k) rxReq2 = k; }

void runReaction() {                                    // from handleRequests()
  int k = rxReq; rxReq = rxReq2; rxReq2 = 0;
  rxPlay(k);
}

// A notification arrived: a quick surprised look first (from runNotify, not for calls).
void funSurprise() { if (!inGame && focusPhase != 1) rxPlay(RX_SURPRISED); }

// The charger was plugged in (battery.ino): eat!
void funCharging() { if (modeStr == "anim:eyes" || sleeping) funRequest(RX_EAT); }

// Every real touch (touchUpdate): after a long time alone it is grumpy first, then happy to see you.
void funTouched() {
  uint32_t now = millis(), gap = petTouchAt ? now - petTouchAt : 0;
  petTouchAt = now ? now : 1;
  if (gap >= 4UL * 3600000UL) {
    if (nightNow) funRequest(RX_YAWN);                  // waking it at night: just a yawn
    else { funRequest(RX_GRUMPY); funRequest(RX_WELCOME); }
  } else if (gap >= 20UL * 60000UL && !nightNow) funRequest(RX_WELCOME);
}

// Eyes taps: 1 tap goes to the face (after a short wait to see if more follow), 2 = giggle, 3 = dizzy, 4+ = purr.
bool funTap(bool tapped) {
  static uint8_t n = 0;
  static uint32_t lastAt = 0;
  if (tapped) { n++; lastAt = millis(); return false; }
  if (!n || millis() - lastAt < 380) return false;
  uint8_t k = n; n = 0;
  if (k == 1) return true;
  funRequest(k == 2 ? RX_GIGGLE : (k == 3 ? RX_DIZZY : RX_PURR));
  if (petPetFun < 30) { int g = min(5, 30 - (int)petPetFun); petFun = min(100, petFun + g); petPetFun += g; petChanged = millis(); }
  say("EVT gesture=" + String(k == 2 ? "giggle" : (k == 3 ? "dizzy" : "purr")));
  return false;
}

bool petTired() { return petEnergy < 20 || (batOn && batPct >= 0 && batPct < 20 && !batChg); }

// Drawn over the face every frame (runEyes): heavy lids when tired.
void funOverlay() { if (petTired()) display.fillRect(0, 0, SCREEN_W, 23, B_); }

// =============================================================================================== pet
static void petSave() {
  prefs.putUChar("pf", petFood); prefs.putUChar("pu", petFun); prefs.putUChar("pe", petEnergy);
  if (timeOk()) prefs.putUInt("pt", (uint32_t)time(nullptr));
  petSavedAt = millis(); petChanged = 0;
}

void petSaveNow() { petSave(); }                         // before deep sleep (power.ino)

void petInit() {
  petFood = prefs.getUChar("pf", 80); petFun = prefs.getUChar("pu", 80); petEnergy = prefs.getUChar("pe", 80);
  petMinAt = millis();
}

static void petMinute(bool awake, bool charging) {     // one minute of pet life
  if (++petFoodAcc >= 15) { petFoodAcc = 0; if (petFood > 0) petFood--; }
  if (awake && ++petFunAcc >= 10) { petFunAcc = 0; if (petFun > 0) petFun--; }
  if (charging) { if (++petEnAcc >= 2) { petEnAcc = 0; petEnergy = min(100, petEnergy + 1); } }
  else if (!awake) { if (++petEnAcc >= 3) { petEnAcc = 0; petEnergy = min(100, petEnergy + 1); } }
  else if (++petEnAcc >= 12) { petEnAcc = 0; if (petEnergy > 0) petEnergy--; }
}

static const char *petMood() {
  if (petTired()) return "tired";
  if (petFood < 25) return "hungry";
  if (petFun < 25) return "bored";
  if (petFood >= 70 && petFun >= 70 && petEnergy >= 70) return "happy";
  return "ok";
}

// From service(): pet clock, saving, and now and then a reaction about how it feels (only while showing the eyes).
void funTick() {
  uint32_t now = millis();
  if (!petCatchUp && timeOk()) {                        // time passed while switched off (asleep: energy recovers)
    petCatchUp = true;
    uint32_t was = prefs.getUInt("pt", 0), t = (uint32_t)time(nullptr);
    if (was && t > was) for (uint32_t m = min((t - was) / 60, (uint32_t)1440); m > 0; m--) petMinute(false, false);
    petChanged = now;
  }
  if (now - petMinAt >= 60000) {
    petMinAt += 60000;
    petMinute(!sleeping, batChg);
    if (now % 3600000UL < 60000) petPetFun = 0;         // petting fun: at most +30 per hour
    petChanged = petChanged ? petChanged : now;
  }
  if (petChanged && now - petSavedAt > 600000UL) petSave();
  if (modeStr != "anim:eyes" || rxReq || focusPhase) return;
  if (rxNeedAt && now - rxNeedAt < 4UL * 60000UL) return;
  if (!rxNeedAt && now < 120000UL) return;              // not right after boot
  int k = 0;
  if (petTired()) k = RX_YAWN;
  else if (petFood < 25) k = RX_HUNGRY;
  else if (petFun < 25) k = RX_BORED;
  else if (petFood >= 70 && petFun >= 70 && petEnergy >= 70 && random(4) == 0) k = RX_HAPPY;
  rxNeedAt = now ? now : 1;
  if (k) funRequest(k);
}

static void petFeed() {
  if (petFood >= 90) { rxPlay(RX_FULL); return; }
  petFood = min(100, petFood + 35);
  petSave();
  rxPlay(RX_EAT);
}

// "Catch": a ball swings left and right, tap while it is inside the box. 5 tries, a bit faster each time.
static int petCatchGame() {
  modeStr = "pet:play";
  say("EVT mode=pet:play");
  int hits = 0;
  for (int round = 0; round < 5; round++) {
    float speed = 0.0035f + round * 0.0012f;
    uint32_t t0 = millis();
    int result = 0;                                     // 1 hit, -1 miss
    evPress = evTap = evHold = evLong = false;
    while (!result) {
      service();
      touchUpdate();
      if (pendingRequest()) return hits;
      if (take(evHold) || millis() - t0 > 12000) return hits;
      int x = 64 + (int)(52 * sinf((millis() - t0) * speed));
      if (take(evTap)) result = (x >= 54 && x <= 74) ? 1 : -1;
      evPress = evLong = false;
      display.clearDisplay();
      headerBar("CATCH", round, 5);
      display.drawRect(52, 24, 24, 24, W_);
      display.fillCircle(x, 36, 5, W_);
      char b[12]; snprintf(b, sizeof b, "%d hit", hits);
      fxText(b, 2, 56);
      display.display();
      delay(15);
    }
    if (result > 0) hits++;
    display.clearDisplay();
    if (result > 0) { fxHappy(38, 30, 30, 28); fxHappy(90, 30, 30, 28); textCentered("Got it!", 54, 1, W_); }
    else { fxAngry(38, 32, 30, 22, -1); fxAngry(90, 32, 30, 22, 1); textCentered("Missed!", 54, 1, W_); }
    display.display();
    uint32_t w = millis();
    while (millis() - w < 700) { service(); delay(20); }
  }
  display.clearDisplay();
  char b[20]; snprintf(b, sizeof b, "%d / 5", hits);
  textCentered(b, 20, 2, W_);
  textCentered(hits >= 3 ? "Yay! fun +" : "fun +", 46, 1, W_);
  display.display();
  uint32_t w = millis();
  while (millis() - w < 1500) { service(); delay(20); }
  return hits;
}

static void petBar(const char *name, int v, int y) {
  fxText(name, 60, y);
  display.drawRect(96, y, 30, 7, W_);
  display.fillRect(98, y + 2, 26 * constrain(v, 0, 100) / 100, 3, W_);
}

// Menu -> Pet: how it feels + Feed / Play. Tap = next action, hold = do it, 20 s untouched = back.
void runPet() {
  static const char *const acts[] = {"Feed", "Play", "Back"};
  int sel = 0;
  uint32_t last = millis();
  evPress = evTap = evHold = evLong = false;
  while (millis() - last < 20000) {
    modeStr = "pet";
    service();
    touchUpdate();
    evPress = false; evLong = false;
    if (pendingRequest()) break;
    if (take(evTap)) { sel = (sel + 1) % 3; last = millis(); say("EVT pet_sel=" + String(sel)); }
    if (take(evHold)) {
      say(String("EVT pet_pick=") + acts[sel]);
      if (sel == 2) break;
      if (sel == 0) petFeed();
      else {
        int hits = petCatchGame();
        petFun = min(100, petFun + 8 + hits * 6);
        petEnergy = max(0, petEnergy - 3);
        petSave();
        say("EVT pet_play=" + String(hits));
      }
      last = millis();
      evPress = evTap = evHold = evLong = false;
      continue;
    }
    uint32_t t = millis();
    display.clearDisplay();
    headerBar("PET", -1, 0);
    const char *m = petMood();
    bool blink = (t % 3000) < 120;
    if (blink) { fxEye(14, 34, 18, 2); fxEye(42, 34, 18, 2); }
    else if (!strcmp(m, "happy")) { fxHappy(14, 34, 18, 18); fxHappy(42, 34, 18, 18); }
    else { fxEye(14, 34, 18, 18); fxEye(42, 34, 18, 18); if (!strcmp(m, "tired") || !strcmp(m, "bored")) display.fillRect(0, 24, 58, 9, B_); }
    fxText(m, 28 - (int)strlen(m) * 3, 46);
    petBar("Food", petFood, 16);
    petBar("Fun", petFun, 27);
    petBar("Energy", petEnergy, 38);
    for (int i = 0; i < 3; i++) {
      int x = 4 + i * 42;
      if (i == sel) { display.fillRoundRect(x, 53, 38, 11, 3, W_); display.setTextColor(B_); }
      else { display.drawRoundRect(x, 53, 38, 11, 3, W_); display.setTextColor(W_); }
      display.setCursor(x + 19 - (int)strlen(acts[i]) * 3, 55);
      display.print(acts[i]);
    }
    display.setTextColor(W_);
    display.display();
    delay(30);
  }
  modeStr = "anim";
}

// A game ended (runGame): playing is fun but tiring.
void petPlayed() { petFun = min(100, petFun + 15); petEnergy = max(0, petEnergy - 4); petChanged = millis(); }

// PET | PET FEED | PET PLAY (app: fills fun a little; the real game is on the robot)
void petCommand(String arg) {
  arg.trim(); arg.toUpperCase();
  if (arg == "FEED") {
    if (petFood >= 90) { say("OK pet full"); if (modeStr == "anim:eyes" || sleeping) funRequest(RX_FULL); return; }
    petFood = min(100, petFood + 35); petSave();
    if (modeStr == "anim:eyes" || sleeping) funRequest(RX_EAT);
    say("OK pet fed");
  } else if (arg == "PLAY") {
    petFun = min(100, petFun + 10); petSave();
    if (modeStr == "anim:eyes" || sleeping) funRequest(RX_GIGGLE);
    say("OK pet played");
  } else if (arg.length()) { say("ERR use: PET [FEED|PLAY]"); return; }
  say("PET food=" + String(petFood) + " fun=" + String(petFun) + " energy=" + String(petEnergy) + " mood=" + petMood());
}

// =============================================================================================== focus
bool focusActive() { return focusPhase != 0; }
bool focusWork() { return focusPhase == 1; }

static void focusStart(uint32_t minutes) {
  focusLenMs = constrain(minutes, 1, 120) * 60000UL;
  focusPhase = 1;
  focusEndAt = millis() + focusLenMs;
  say("EVT focus=start min=" + String(focusLenMs / 60000));
}
static void focusStop(const char *why) {
  focusPhase = 0;
  say(String("EVT focus=") + why);
  markActivity();
}

static void focusScreen(uint32_t t, uint32_t leftMs, uint32_t totalMs, bool hint) {
  display.clearDisplay();
  bool blink = (t % 6000) < 150;
  if (focusPhase == 1) {                                // determined: narrowed eyes, low brows
    if (blink) { fxEye(38, 24, 32, 2); fxEye(90, 24, 32, 2); }
    else { fxAngry(38, 24, 32, 18, -1); fxAngry(90, 24, 32, 18, 1); }
  } else {                                              // break: relaxed happy eyes
    fxHappy(38, 24, 32, 26); fxHappy(90, 24, 32, 26);
  }
  char b[24];
  uint32_t s = (leftMs + 999) / 1000;
  snprintf(b, sizeof b, "%s %u:%02u", focusPhase == 1 ? "Focus" : "Break", (unsigned)(s / 60), (unsigned)(s % 60));
  textCentered(hint ? "hold 2s to stop" : b, 44, 1, W_);
  int w = totalMs ? (int)(124 - 124ULL * leftMs / totalMs) : 0;
  display.drawRect(1, 56, 126, 7, W_);
  display.fillRect(3, 58, constrain(w, 0, 122), 3, W_);
  if (focusRounds) { snprintf(b, sizeof b, "x%d", focusRounds); fxText(b, 0, 0); }
  display.display();
}

// Menu -> Focus starts a round; the main loop keeps coming back here while a round / break runs.
// Working: notifications wait (calls and Claude questions still come through). Long hold (2 s) = stop.
void runFocus() {
  modeStr = focusPhase == 1 ? "focus" : (focusPhase == 2 ? "focus:break" : "focus:next");
  evPress = evTap = evHold = evLong = false;
  uint32_t hintUntil = 0, askedAt = millis();
  while (focusPhase) {
    uint32_t now = millis();
    service();
    touchUpdate();
    evPress = false;
    if (pendingRequest()) return;                       // handled by the main loop, then we come back
    if (take(evLong)) { evHold = evTap = false; focusStop("stop"); break; }
    if (take(evHold)) {
      if (focusPhase == 3) { focusStart(focusLenMs / 60000); modeStr = "focus"; continue; }
      hintUntil = now + 1500;
    }
    if (take(evTap) && focusPhase == 3) { focusStop("done"); break; }
    if (focusPhase == 3) {
      if (now - askedAt > 60000) { focusStop("done"); break; }
      display.clearDisplay();
      fxHappy(38, 22, 32, 26); fxHappy(90, 22, 32, 26);
      textCentered("Another round?", 40, 1, W_);
      textCentered("hold: yes  tap: no", 54, 1, W_);
      display.display();
      delay(60);
      continue;
    }
    if ((int32_t)(now - focusEndAt) >= 0) {
      if (focusPhase == 1) {                            // round done: dance, then a 5 min break
        focusRounds++;
        petFun = min(100, petFun + 5); petChanged = now;
        say("EVT focus=break rounds=" + String(focusRounds));
        rxPlay(RX_BREAK);
        focusPhase = 2; focusEndAt = millis() + 5UL * 60000UL;
        modeStr = "focus:break";
      } else {
        focusPhase = 3; askedAt = millis();
        modeStr = "focus:next";
        say("EVT focus=next");
      }
      continue;
    }
    uint32_t total = focusPhase == 1 ? focusLenMs : 5UL * 60000UL;
    focusScreen(now, focusEndAt - now, total, now < hintUntil);
    delay(focusPhase == 1 ? 180 : 120);                 // a few frames a second is plenty for a timer
  }
  modeStr = "anim";
}

// FOCUS | FOCUS <minutes> | FOCUS STOP
void focusCommand(String arg) {
  arg.trim(); arg.toUpperCase();
  if (arg == "STOP") { if (focusPhase) focusStop("stop"); }
  else if (arg.length()) {
    int m = arg.toInt();
    if (m < 1 || m > 120) { say("ERR use: FOCUS [<1-120 minutes>|STOP]"); return; }
    focusStart(m);
    reqEyes = true;                                     // leave whatever is showing; the main loop runs the timer
  }
  uint32_t left = focusPhase == 1 || focusPhase == 2 ? (uint32_t)max(0L, (long)(focusEndAt - millis())) / 1000 : 0;
  say("FOCUS phase=" + String(focusPhase == 1 ? "work" : (focusPhase == 2 ? "break" : (focusPhase == 3 ? "next" : "off"))) +
      " left=" + String(left) + " rounds=" + String(focusRounds));
}

String funStatus() {
  uint32_t left = (focusPhase == 1 || focusPhase == 2) ? (uint32_t)max(0L, (long)(focusEndAt - millis())) / 1000 : 0;
  return " pet=" + String(petFood) + "," + String(petFun) + "," + String(petEnergy) + " mood=" + petMood() +
         " focus=" + String(focusPhase) + "," + String(left);
}
