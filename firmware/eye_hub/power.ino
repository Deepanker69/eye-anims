// ---------- power modes: Full / Balanced / Saver ----------
// On USB the robot always runs Full. On battery it uses the chosen mode (default Balanced):
//   Full      160 MHz, Wi-Fi light power save, fast Bluetooth advertising, USB brightness
//   Balanced  80 MHz while idle (160 in games), Wi-Fi power save, slow advertising (~1 s), battery brightness
//   Saver     Balanced + deeper Wi-Fi power save, dimmer, and naps after half the `rest` time
// On battery (any mode), after `rest` min asleep the robot naps: dim closed eyes + a slow "z" (1 frame / 2 s), deepest Wi-Fi
// power save. Still reachable: Claude, approvals, notifications and a touch wake it.
// Nothing visible changes: the eyes need far less than 80 MHz, and commands arrive ~0.1-0.3 s later at most.
// Wi-Fi and Bluetooth can also be switched off (SET wifi / ble), but never both from a phone (no lock-out):
// the robot's own Power screen can always switch them back on.
// USB detection needs the battery feature (battery.ino): TP4056 CHRG -> GPIO1, STDBY -> GPIO0 (either low = USB).
// (Arduino appends this tab after eye_hub.ino: eye_hub.ino only calls the functions here.)

#include <esp_wifi.h>

#define USB_STDBY_PIN 0
#define NAP_LISTEN 10                // nap: wake for every 10th beacon (~1 s) instead of every 3rd (~0.3 s)
bool napWifi = false;                // deep nap: Wi-Fi off while napping (SET napwifi)
int pmode = 1;                      // chosen mode on battery: 0 Full, 1 Balanced, 2 Saver
int brightBat = 180;                 // brightness on battery (Balanced; Saver uses 2/3 of it)
int restMin = 5;                     // on battery: nap after this many minutes asleep (0 = never)
int deepMin = 20;                    // SET deep <min>: nap this long, then deep sleep (0 = never)
int powerSim = 0;                    // serial test hook POWERSIM: 0 real, 1 USB, 2 battery
int appliedMode = -1;


void powerInit() {
  pmode = constrain(prefs.getInt("pmode", 1), 0, 2);
  brightBat = constrain(prefs.getInt("brightbat", 180), 0, 255);
  restMin = constrain(prefs.getInt("rest", 5), 0, 240);
  napWifi = prefs.getBool("napwifi", false);
  deepMin = constrain(prefs.getInt("deep", 20), 0, 600);
  wifiEnabled = prefs.getBool("wifion", true);
  bleEnabled = prefs.getBool("bleon", true);
  if (!wifiEnabled && !bleEnabled) bleEnabled = true;          // never boot unreachable
  pinMode(USB_STDBY_PIN, INPUT_PULLUP);
}

bool onUsb() {
  if (powerSim) return powerSim == 1;
  if (!batOn) return true;                                     // no battery: it runs from USB
  return digitalRead(BAT_CHG_PIN) == LOW || digitalRead(USB_STDBY_PIN) == LOW;
}

int powerMode() { return onUsb() ? 0 : pmode; }                // the mode in effect right now

int powerBrightness() {
  if (resting) return 1;                                       // nap: lowest contrast, still visible
  int m = powerMode();
  if (m == 0) return brightness;
  int b = min(brightness, brightBat);
  return m == 2 ? b * 2 / 3 : b;
}

uint32_t powerFrameMs() { return powerMode() ? 40 : 0; }       // eyes at most 25 fps on battery

static void powerAdvInterval(int m) {
  NimBLEAdvertising *a = NimBLEDevice::getAdvertising();
  if (!a) return;
  a->setMinInterval(m ? 800 : 160);                            // x 0.625 ms: ~0.5-1 s on battery, ~0.1-0.2 s on USB
  a->setMaxInterval(m ? 1600 : 320);
  if (bleEnabled && a->isAdvertising()) { a->stop(); a->start(); }
}

// Applies the mode in effect (call after settings change, a USB/battery change and after games).
void powerApply() {
  int m = powerMode();
  batLoadChanged();                                            // battery.ino: no charger guessing from this load step
  if (!inGame) setCpuFrequencyMhz(m == 0 ? 160 : 80);
  if (wifiEnabled && WiFi.getMode() != WIFI_OFF) WiFi.setSleep((m == 2 || resting) ? WIFI_PS_MAX_MODEM : WIFI_PS_MIN_MODEM);
  if (m != appliedMode) powerAdvInterval(m);
  applySettings();
  if (m != appliedMode) say("EVT power=" + String(onUsb() ? "usb" : "battery") + " mode=" + String(m) + " mhz=" + String(getCpuFrequencyMhz()));
  appliedMode = m;
}

// ---- nap (runSleepScreen in eye_hub.ino) ----
// Wi-Fi in the nap either stays connected but listens less often (the access point keeps messages for us meanwhile:
// commands arrive up to ~1 s later), or with "deep nap" is switched off completely until the robot wakes. Changing
// the listen interval needs a quick re-association (~1-3 s, the internet link resumes by itself: its session and
// QoS 1 messages are kept by the broker).
static void napListenLonger() {
  wifi_config_t c;
  if (WiFi.status() != WL_CONNECTED || esp_wifi_get_config(WIFI_IF_STA, &c) != ESP_OK) return;
  if (c.sta.listen_interval == NAP_LISTEN) return;
  c.sta.listen_interval = NAP_LISTEN;
  if (esp_wifi_set_config(WIFI_IF_STA, &c) != ESP_OK) return;
  wifiGraceUntil = millis() + 15000;                            // keep-alive: let this reconnect finish
  esp_wifi_disconnect();
  esp_wifi_connect();
}

void napEnter() {
  resting = true;
  if (wifiEnabled && napWifi) {                                 // deep nap: Bluetooth stays, a touch brings Wi-Fi back
    cloudHalt();
    WiFi.disconnect(true);
    WiFi.mode(WIFI_OFF);
    wifiUp = false; wifiScanning = false;
    napRadioOff = true;
  } else if (wifiEnabled) napListenLonger();
  powerApply();                                                 // lowest contrast, deepest Wi-Fi power save
  say(String("EVT rest=1 wifi=") + (napRadioOff ? "off" : "listen"));
}

void napLeave() {
  resting = false;
  if (napRadioOff) {                                            // reconnect in the background (no connecting screen)
    napRadioOff = false;
    WiFi.mode(WIFI_STA);
    wifiTried = true; wifiUp = false; wifiScanning = false;
    lastWifiTry = millis() - 30000;
  }
  powerApply();
  say("EVT rest=0");
}

// ---- deep sleep (0.20.0) ----
// After `deep` minutes of nap on battery the chip switches itself almost completely off (~0.01 mA instead of ~50 mA).
// The OLED keeps showing the last picture on its own (closed eyes + "z" at the lowest contrast), so you can still see
// it is on. A touch wakes it (the TTP223 output on GPIO4 is a deep-sleep wake pin): it restarts in ~1 s straight to the
// eyes, Wi-Fi rejoins in the background. Every DEEP_CHECK_MIN it wakes for ~0.2 s without radios to update the battery
// on the screen and to notice the charger (voltage jump: then it starts up and eats).
// Not while a Claude session on a linked PC is active (approvals may come) and never on USB.
// While in deep sleep: no internet link, no notifications, no Claude approvals.
#include <esp_sleep.h>
#define DEEP_CHECK_MIN 20
#define DEEP_EMPTY_PCT 3              // below this (not charging): screen off too, wake only by touch / charger + touch
RTC_DATA_ATTR int deepLastMv = 0;
RTC_DATA_ATTR uint32_t deepChecks = 0;

bool deepDue(uint32_t napMs) {
  return !onUsb() && deepMin > 0 && napMs > (uint32_t)deepMin * 60000UL && !claudeBusy() && !focusActive();
}

static void deepPicture(bool empty) {
  display.ssd1306_command(SSD1306_SETCONTRAST);
  display.ssd1306_command(1);
  if (empty) {                                   // a few seconds of "charge me", then the screen goes dark
    display.clearDisplay();
    batteryIcon(54, 20, 0, false);
    textCentered("charge me", 40, 1, W_);
    display.display();
    delay(4000);
    display.ssd1306_command(SSD1306_DISPLAYOFF);
  } else napFrame(1);                            // closed eyes + one "z" + the battery
}

static void deepGo(bool empty) {
  while (digitalRead(PIN_TOUCH) == HIGH) delay(20);   // a finger is still on it: would wake at once
  esp_deep_sleep_enable_gpio_wakeup(1ULL << PIN_TOUCH, ESP_GPIO_WAKEUP_GPIO_HIGH);
  if (!empty) esp_sleep_enable_timer_wakeup((uint64_t)DEEP_CHECK_MIN * 60ULL * 1000000ULL);
  esp_deep_sleep_start();
}

void deepSleepNow() {
  bool empty = batOn && batPct >= 0 && batPct < DEEP_EMPTY_PCT && !batChg;
  say("EVT deepsleep=1 bat=" + String(batPct) + (empty ? " empty=1" : ""));
  delay(300);                                    // let the line go out
  petSaveNow();
  deepLastMv = batMv;
  deepChecks = 0;
  cloudHalt();
  WiFi.disconnect(true);
  WiFi.mode(WIFI_OFF);
  deepPicture(empty);
  deepGo(empty);
}

// From setup() right after the display starts. A timer wake only refreshes the picture and goes back to sleep,
// unless the charger was plugged in meanwhile. Returns normally when the robot should start up.
void deepWakeCheck() {
  esp_sleep_wakeup_cause_t c = esp_sleep_get_wakeup_cause();
  deepWoke = c == ESP_SLEEP_WAKEUP_GPIO || c == ESP_SLEEP_WAKEUP_TIMER;
  if (c != ESP_SLEEP_WAKEUP_TIMER) return;
  batInit();
  if (!batOn) return;
  uint32_t sum = 0;
  for (int i = 0; i < 16; i++) sum += analogReadMilliVolts(BAT_PIN);
  int mv = (int)(sum / 16 * BAT_DIVIDER * batCal / 1000);
  if (mv < 2500 || (deepLastMv > 2500 && mv > deepLastMv + 80)) return;   // charger plugged in (or no reading): start up
  batMv = mv;
  batPct = batPercent(mv);
  if (mv < deepLastMv || deepLastMv < 2500) deepLastMv = mv;   // follow the slow fall, keep the reference for a jump
  deepChecks++;
  flipScreen = prefs.getBool("flip", false);
  display.setRotation(flipScreen ? 2 : 0);
  bool empty = batPct < DEEP_EMPTY_PCT;
  deepPicture(empty);
  deepGo(empty);
}

// End of setup() after a deep-sleep wake: no boot animation, Wi-Fi rejoins in the background, a little yawn.
void deepWokeUp() {
  if (!deepWoke) return;
  if (wifiEnabled && haveCreds()) {
    WiFi.mode(WIFI_STA);
    wifiTried = true; wifiUp = false; wifiScanning = false;
    lastWifiTry = millis() - 30000;
  }
  funRequest(RX_YAWN);
  say("EVT deepsleep=0 checks=" + String(deepChecks));
}

void powerGameStart() { setCpuFrequencyMhz(160); batLoadChanged(); }              // games always get full speed
void powerGameEnd() { appliedMode = -2; powerApply(); }

void powerTick() {                                              // from service(): USB plugged in / pulled out?
  static uint32_t last = 0;
  if (last && millis() - last < 2000) return;
  last = millis() ? millis() : 1;
  if (powerMode() != appliedMode && !inGame) powerApply();
  // battery empty for a whole minute (not charging): "charge me", then off, before the cell's own cut-off at ~2.5 V
  static uint32_t emptySince = 0;
  bool empty = batOn && batPct >= 0 && batPct < DEEP_EMPTY_PCT && !batChg && !onUsb();
  if (!empty) emptySince = 0;
  else if (!emptySince) emptySince = millis() ? millis() : 1;
  else if (millis() - emptySince > 60000) deepSleepNow();
}

void wifiSet(bool on) {
  wifiEnabled = on;
  prefs.putBool("wifion", on);
  if (!on) {
    cloudHalt();
    WiFi.disconnect(true);
    WiFi.mode(WIFI_OFF);
    wifiUp = false; wifiScanning = false;
  } else {
    wifiTried = false; listsFresh = false; lastIndexTry = 0;   // the main loop connects again
  }
  reqWifi = true;                                              // wakes the main loop (the eyes run until a request)
  say(String("EVT wifi=") + (on ? "enabled" : "disabled"));
}

void bleSet(bool on) {
  bleEnabled = on;
  prefs.putBool("bleon", on);
  NimBLEAdvertising *a = NimBLEDevice::getAdvertising();
  if (!on) {
    if (a) a->stop();
    if (bleSrv) for (uint16_t h : bleSrv->getPeerDevices()) bleSrv->disconnect(h);
  } else if (a) {
    powerAdvInterval(powerMode());
    a->start();
  }
  say(String("EVT ble=") + (on ? "enabled" : "disabled"));
}

// SET pmode/brightbat/rest/wifi/ble. remote = the command came over Bluetooth or the internet.
bool powerSetting(const String &key, const String &val, bool fromBle, bool fromCloud) {
  int v = val.toInt();
  if (key == "pmode") {
    String w = val; w.toLowerCase();
    pmode = w == "full" ? 0 : (w == "balanced" ? 1 : (w == "saver" ? 2 : constrain(v, 0, 2)));
    prefs.putInt("pmode", pmode);
    say("OK pmode " + String(pmode));
  } else if (key == "brightbat") {
    brightBat = constrain(v, 0, 255); prefs.putInt("brightbat", brightBat);
    say("OK brightbat " + String(brightBat));
  } else if (key == "rest") {
    restMin = constrain(v, 0, 240); prefs.putInt("rest", restMin);
    say("OK rest " + String(restMin));
  } else if (key == "napwifi") {
    napWifi = v != 0; prefs.putBool("napwifi", napWifi);
    say("OK napwifi " + String(napWifi ? 1 : 0));
  } else if (key == "deep") {
    deepMin = constrain(v, 0, 600); prefs.putInt("deep", deepMin);
    say("OK deep " + String(deepMin));
  } else if (key == "wifi") {
    bool on = v != 0;
    if (!on && fromCloud) { say("ERR Wi-Fi cannot be switched off over the internet (that link needs it)"); return true; }
    if (!on && !bleEnabled && (fromBle || fromCloud)) { say("ERR Bluetooth is off: switching Wi-Fi off too would lock you out (use the robot's Power screen)"); return true; }
    if (on != wifiEnabled) wifiSet(on);
    say("OK wifi " + String(on ? 1 : 0));
  } else if (key == "ble") {
    bool on = v != 0;
    if (!on && !wifiEnabled && (fromBle || fromCloud)) { say("ERR Wi-Fi is off: switching Bluetooth off too would lock you out (use the robot's Power screen)"); return true; }
    say("OK ble " + String(on ? 1 : 0));                         // reply first: switching off drops this link
    if (on != bleEnabled) bleSet(on);
    return true;
  } else return false;
  powerApply();
  return true;
}

void powerCommand(const String &arg) {   // POWERSIM usb|bat|real (serial-only test hook)
  String a = arg; a.toLowerCase();
  powerSim = a == "usb" ? 1 : (a == "bat" ? 2 : 0);
  powerApply();
  say("OK powersim " + a);
}

String powerStatus() {
  return " pmode=" + String(pmode) + " power=" + (onUsb() ? "usb" : "battery") + " emode=" + String(powerMode()) +
         " mhz=" + String(getCpuFrequencyMhz()) + " wifion=" + String(wifiEnabled ? 1 : 0) + " bleon=" + String(bleEnabled ? 1 : 0) +
         " brightbat=" + String(brightBat) + " rest=" + String(restMin) + " resting=" + String(resting ? 1 : 0) + " napwifi=" + String(napWifi ? 1 : 0) + " deep=" + String(deepMin);
}

// On battery (any mode: nobody is using it, so even Full may nap): asleep long enough? (Saver: half the time.)
bool restDue(uint32_t asleepMs) {
  if (onUsb() || restMin <= 0) return false;
  int m = powerMode();
  uint32_t after = (uint32_t)restMin * 60000UL;
  return asleepMs > (m == 2 ? after / 2 : after);
}

// The robot's own Power screen (menu): modes + Wi-Fi / Bluetooth switches. Works even with both radios off.
void runPowerMenu() {
  const char *labels[6];
  int icons[6] = {IC_POWER, IC_POWER, IC_POWER, IC_WIFI, IC_BT, IC_BACK};
  // opens on the current mode (marked *), so a hold without tapping keeps it (it used to open on Full)
  static const char *const modes[3] = {"Full", "Balanced", "Saver"}, *const cur[3] = {"Full *", "Balanced *", "Saver *"};
  for (int i = 0; i < 3; i++) labels[i] = i == pmode ? cur[i] : modes[i];
  carouselStart = pmode;
  labels[3] = wifiEnabled ? "WiFi: ON" : "WiFi: OFF";
  labels[4] = bleEnabled ? "Bluetooth: ON" : "Bluetooth: OFF";
  labels[5] = "Back";
  modeStr = "menu:power";
  say("EVT mode=menu:power");
  char title[24] = "POWER";                                    // with the battery: "POWER 87%" / "POWER 87% +" (charging)
  if (batOn && batPct >= 0) snprintf(title, sizeof title, "POWER %d%%%s", batPct, batChg ? " +" : "");
  int pick = runCarousel(title, labels, icons, nullptr, 6);
  modeStr = "anim";
  if (pick >= 0 && pick <= 2) { pmode = pick; prefs.putInt("pmode", pmode); powerApply(); say("EVT pmode=" + String(pmode)); }
  else if (pick == 3) wifiSet(!wifiEnabled);
  else if (pick == 4) { if (bleEnabled && !wifiEnabled) wifiSet(true); bleSet(!bleEnabled); }   // keep one radio on
}
