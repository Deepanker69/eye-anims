// EyeBot hub - ESP32-C3 Super Mini + 128x64 SSD1306 OLED + TTP223 touch sensor.
//
//  * Bluetooth LE: the phone app sets up Wi-Fi and sends commands (see handleCommand). A new phone is allowed
//    by touching the robot once ("touch to pair"); allowed phones are remembered.
//  * Wi-Fi: cloud animations and games from GitHub Pages (BASE_URL), weather, signed firmware updates.
//  * Touch (TTP223): the built-in eyes react to taps, hold = menu, in games tap = jump/flap, long hold = quit.
//  * Flappy and Dino are built in and work with no Wi-Fi at all.
//
// Wiring: OLED SDA->GPIO5 SCL->GPIO6 VCC->3V3 GND->GND ; TTP223 I/O->GPIO4 VCC->3V3 GND->GND
// Serial (115200) accepts the same text commands as Bluetooth. Type HELP.
#include <Wire.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <Preferences.h>
#include <ArduinoJson.h>
#include <time.h>
#include <Update.h>
#include <mbedtls/sha256.h>
#include <mbedtls/pk.h>
#include <esp_ota_ops.h>
#include <mbedtls/gcm.h>
#include <mqtt_client.h>       // internet control (cloud.ino): ESP-IDF MQTT client, part of the core
#include <qrcode.h>            // ESP-IDF QR encoder (link code on the Info screen)
#include "ota_key.h"
#include <NimBLEDevice.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include "config.h"
#include "escript.h"
#include "face_eyes.h"   // the default eyes (EyeScript, built from faces/eyes.es by tools/build_games.py)
#include "qr_app.h"
#include "face_cute.h"      // more built-in faces (faces/*.es), each ~1 KB of bytecode, all work offline
#include "face_visor.h"      // QR code that opens the web app (tools/make_qr.py)
#include "ui.h"

#define SCREEN_W 128
#define SCREEN_H 64
#define OLED_ADDR 0x3C
#define FRAME_BYTES 1024
#define MAX_ANIMS 200
#define MAX_FILE_BYTES (150 * 1024)
#define CMD_LEN 160

Adafruit_SSD1306 display(SCREEN_W, SCREEN_H, &Wire, -1);
Preferences prefs;

// ---------- state ----------
String names[MAX_ANIMS];       // cloud animations (from index.txt; cached in NVS so the list survives a restart)
int nameCount = 0;
bool listsFresh = false;       // lists downloaded since boot / since Wi-Fi changed (else: from the cache)
String holdName = "";          // non-empty: play this animation a few times, then back to the eyes
String modeStr = "boot";       // shown in STATUS
uint8_t prevFrame[FRAME_BYTES];
uint8_t curFrame[FRAME_BYTES];
#define PLAY_MIN_LOOPS 3       // an animation played from the app runs at least this many times
#define PLAY_MIN_MS 8000       // ... and at least this long, then the eyes come back

// requests set by commands / touch, consumed by the main loop
int reqGame = 0;               // 1 flappy, 2 dino
String reqAnim = "";
bool reqWifi = false, reqReload = false, reqExit = false;
bool reqMenu = false, reqEyes = false;
String playingName = "";
int brightness = 255;          // 0-255 (setting)
bool flipScreen = false;       // rotate 180 degrees (setting)
int lastGame = 2;

// night mode: dim screen and quicker sleep between nightFrom:00 and nightTo:00 (local time)
#define NIGHT_CONTRAST 1
bool nightOn = true, nightNow = false;
int nightFrom = 23, nightTo = 7;

// widgets (clock / weather)
int widgetMode = 0;            // 0 = none, 1 = clock, 2 = weather
int reqWidget = 0;
struct Weather {
  bool valid = false, day = true;
  float temp = 0, feels = 0, wind = 0, hi = 0, lo = 0;
  int code = 0, hum = 0;
  uint32_t last = 0, lastTry = 0;
} wx;
float locLat = 28.6139f, locLon = 77.2090f;   // default: New Delhi (change it in the app)
String locCity = "New Delhi";
String locSrc = "default";                     // where the location came from: default | ip | gps | manual
uint32_t lastIpLoc = 0;                        // last automatic (IP) lookup
bool reqLoc = false;                           // run the IP lookup from the main loop
int tzOffset = 19800;                          // seconds from UTC, refreshed from the weather reply

bool fetchWeather();

// ---- cloud games (EyeScript, see escript.h) ----
// The list lives in BASE_URL games/index.json. A game is downloaded into RAM when picked, checked (size, SHA-256,
// full bytecode validation), played, and freed again when the player quits: nothing is written to flash.
#define MAX_CLOUD_GAMES 24
#define GAME_CLOUD_BASE 100            // reqGame values >= this are cloud games (index = reqGame - base)
struct CloudGame { String id, title, file, sha; uint32_t size = 0; };
CloudGame cloudGames[MAX_CLOUD_GAMES];
int cloudGameCount = 0;
struct GameHost { bool tap = false, down = false; uint32_t t0 = 0, best = 0; } gHost;
uint8_t *scriptBuf = nullptr;          // serial-only test upload: SCRIPT BEGIN / DATA / RUN
size_t scriptSize = 0, scriptGot = 0;
bool reqScriptTest = false;
int scriptTestFrames = 0, scriptTestTap = 0;

// ---- built-in face ("eyes"): the default, runs on the board with the same VM, needs no Wi-Fi ----
EsVm faceVm;
bool faceReady = false, faceStarted = false;
String loadingWhat = "";           // optional line on the loading screen (a game title, never a file name)
bool dlAnimate = false;            // download() keeps the loading screen animated while waiting
bool wifiTried = false, wifiUp = false;
uint32_t lastWifiTry = 0, lastIndexTry = 0;
bool wifiScanning = false;

// ---- over-the-air updates (signed) ----
String reqOta = "";                 // manifest path to check / apply, set by commands or the auto-updater
bool reqOtaApply = false;
bool autoUpdate = true;             // check for updates by itself (setting)
bool otaValidated = false;          // new firmware marked "good" only after it ran fine for a while
uint32_t lastOtaCheck = 0;
bool otaRun(const String &path, bool apply);
String otaState();
void otaTick();

// ---- sleep screen: after a while with no interaction the face falls asleep (see runSleepScreen) ----
int sleepAfterSec = 30;              // 0 = never (setting)
bool sleeping = false, reqSleep = false;
volatile bool wakeReq = false;
volatile uint32_t lastActivity = 0;
uint32_t wakeAt = 0;
void markActivity();

// Built-in faces, picked in the menu (Eyes) or with FACE <id>; saved in NVS "face".
struct FaceDef { const char *id, *label; const uint8_t *code; size_t len; };
static const FaceDef FACES[] = {
  {"eyes", "Classic", FACE_EYES, sizeof FACE_EYES},
  {"cute", "Cute", FACE_CUTE, sizeof FACE_CUTE},
  {"visor", "Visor", FACE_VISOR, sizeof FACE_VISOR},
};
#define FACE_COUNT (int)(sizeof FACES / sizeof FACES[0])
int faceIdx = 0;

struct ByteSrc {                       // a downloaded animation in RAM
  const uint8_t *mem = nullptr;
  size_t len = 0, pos = 0;
  int next() { return pos < len ? mem[pos++] : -1; }
  void rewind() { pos = 8; }
};

bool validAnimName(const String &n) {   // ids of animations and games: 1-20 letters, digits, - or _
  if (n.length() < 1 || n.length() > 20) return false;
  for (size_t i = 0; i < n.length(); i++) {
    char ch = n[i];
    if (!(isAlphaNumeric(ch) || ch == '-' || ch == '_')) return false;
  }
  return true;
}
void startTime();
bool timeOk();
String weatherLine();

// touch events (all used from the main task only)
bool tDown = false, holdFired = false, longFired = false, evPress = false, evTap = false, evHold = false, evLong = false;
uint32_t tDownAt = 0, tLastChange = 0;

// BLE + "touch to pair": after connecting, the app sends HELLO <token> (a random id it keeps). A known token unlocks
// the link at once; a new one shows "New phone! tap me" and the owner allows it by touching the robot.
// Only hashes of allowed tokens are stored (NVS "phones", comma separated).
#define MAX_PHONES 8
#define PAIR_WAIT_MS 30000
NimBLECharacteristic *pTx = nullptr;
volatile bool bleConnected = false;
volatile bool bleAuthed = false;   // this Bluetooth link belongs to an allowed phone
volatile uint32_t bleConnSeq = 0;  // changes on every connect / disconnect: a pairing belongs to one exact link
uint32_t pairConn = 0;
// Encrypted pairing (0.10.0): on connect the robot asks the phone to pair (LE Secure Connections, numeric comparison):
// the phone and the robot show the same 6-digit number and a tap on the robot confirms. Bonded phones reconnect
// encrypted without asking. A phone that cannot pair this way falls back to HELLO + touch (above).
volatile bool secAsk = false;        // set by the BLE task: a number to confirm (secPin on link secHandle)
volatile uint32_t secPin = 0, secAskSeq = 0;
volatile uint16_t secHandle = 0;
volatile int8_t secDone = 0;         // set by the BLE task: 1 = link encrypted + authenticated, -1 = pairing failed
volatile bool secPending = false;    // pairing / encryption running on this link
volatile bool bleSecure = false;     // this link is encrypted + authenticated
volatile uint16_t secDoneHandle = 0;    // link whose encryption just finished (iPhone notifications start there)
bool inGame = false;                     // messages wait until the game ends; calls interrupt it
// shared with notify.ino / battery.ino (Arduino tabs after this one cannot be seen from here)
bool notifyOn = true, notifyAll = false, ancsReady = false;
volatile bool callActive = false, ancsWant = false;   // a call is ringing; iPhone notifications should be set up
volatile uint16_t ancsHandle = 0;
bool askPending = false;                             // Claude Code is waiting for allow / deny (notify.ino)
bool batOn = false, batChg = false;
bool batShow = true;                                 // battery icon on the eyes always (false: only when low / charging)
bool wifiEnabled = true, bleEnabled = true;          // power.ino switches
bool cmdFromCloud = false;                           // the command being handled came over the internet
bool resting = false;                                // napping on battery (power.ino: napEnter / napLeave)
bool napRadioOff = false;                            // deep nap: Wi-Fi switched off for the nap (wifiKeepAlive waits)
bool deepWoke = false;                               // this start came out of deep sleep (power.ino)
uint32_t wifiGraceUntil = 0;                       // a planned Wi-Fi reconnect is running: keep-alive leaves it alone
int batMv = 0, batPct = -1;                          // -1 = no battery / battery reading off
volatile uint32_t secStart = 0;
bool secSim = false, secFresh = false;
String helloLater = "";              // a HELLO that arrived while the pairing was running
NimBLEServer *bleSrv = nullptr;
#define SEC_NO_ANSWER_MS 12000       // phone ignored the pairing request: fall back to HELLO + touch
#define SEC_CONFIRM_MS 28000         // the phone's pairing times out after 30 s
String pairToken = "";             // token waiting for a touch
bool reqPair = false, pairSim = false;
uint32_t pairLockUntil = 0;        // after a refusal, new requests wait a bit
QueueHandle_t cmdQueue;
String bleName;

static bool take(bool &f) { bool r = f; f = false; return r; }

// ---------- output helpers ----------
void say(const String &s) {
  Serial.println(s);
  cloudSay(s);
  bool allow = bleAuthed || s.startsWith("ERR") || s == "OK auth" || s == "PONG" || s.startsWith("EVT pair=");
  if (bleConnected && pTx && allow) {
    String m = s + "\n";
    for (size_t i = 0; i < m.length(); i += 20) {
      size_t n = min((size_t)20, m.length() - i);
      pTx->setValue((const uint8_t *)m.c_str() + i, n);
      pTx->notify();
      delay(6);
    }
  }
}

void showLines(const char *a, const char *b = "", const char *c = "", const char *d = "") {
  display.clearDisplay();
  display.setTextSize(1);
  display.setTextColor(SSD1306_WHITE);
  const char *l[4] = {a, b, c, d};
  for (int i = 0; i < 4; i++) { display.setCursor(0, i * 14 + 2); display.print(l[i]); }
  display.display();
}

void centerText(const char *t, int y, int size) {
  int16_t x1, y1; uint16_t w, h;
  display.setTextSize(size);
  display.getTextBounds(t, 0, 0, &x1, &y1, &w, &h);
  display.setCursor((SCREEN_W - w) / 2, y);
  display.print(t);
}

// ---------- commands ----------
void pushCmd(const String &s, char src) {
  char b[CMD_LEN];
  b[0] = src;
  strncpy(b + 1, s.c_str(), CMD_LEN - 2);
  b[CMD_LEN - 1] = 0;
  xQueueSend(cmdQueue, b, 0);
}

String serBuf = "";
void pollSerial() {
  while (Serial.available()) {
    char c = Serial.read();
    if (c == '\n' || c == '\r') {
      if (serBuf.length()) { pushCmd(serBuf, 'S'); serBuf = ""; }
    } else if (serBuf.length() < CMD_LEN - 2) serBuf += c;
  }
}

// ---------- saved Wi-Fi networks (up to 3, most recently added first; NVS s0/p0 .. s2/p2) ----------
// The robot joins the strongest saved network in range, so home Wi-Fi and a phone hotspot both work without re-entering.
#define MAX_NETS 3
String preferNet = "";          // a network just added: tried first on the next connect (so its password gets checked)

String netKey(char k, int i) { char b[4] = {k, (char)('0' + i), 0, 0}; return String(b); }
int netCount() { int n = 0; while (n < MAX_NETS && prefs.getString(netKey('s', n).c_str(), "").length()) n++; return n; }
String netSsid(int i) { return prefs.getString(netKey('s', i).c_str(), ""); }
String netPass(int i) { return prefs.getString(netKey('p', i).c_str(), ""); }

void netsWrite(String *ss, String *ps, int n) {
  for (int i = 0; i < MAX_NETS; i++) {
    if (i < n) { prefs.putString(netKey('s', i).c_str(), ss[i]); prefs.putString(netKey('p', i).c_str(), ps[i]); }
    else { prefs.remove(netKey('s', i).c_str()); prefs.remove(netKey('p', i).c_str()); }
  }
}

void netAdd(const String &ssid, const String &pass) {   // to the front; same name = new password; oldest dropped
  String ss[MAX_NETS], ps[MAX_NETS];
  int n = 0;
  ss[n] = ssid; ps[n++] = pass;
  for (int i = 0; i < netCount() && n < MAX_NETS; i++) if (netSsid(i) != ssid) { ss[n] = netSsid(i); ps[n++] = netPass(i); }
  netsWrite(ss, ps, n);
}

bool netForget(const String &ssid) {
  String ss[MAX_NETS], ps[MAX_NETS];
  int n = 0, c = netCount();
  for (int i = 0; i < c; i++) if (netSsid(i) != ssid) { ss[n] = netSsid(i); ps[n++] = netPass(i); }
  if (n == c) return false;
  netsWrite(ss, ps, n);
  return true;
}

void netsMigrate() {   // before 0.12.0 there was one network in "ssid"/"pass"
  if (!prefs.isKey("ssid")) return;
  String ss = prefs.getString("ssid", ""), ps = prefs.getString("pass", "");
  if (ss.length() && netCount() == 0) netAdd(ss, ps);
  prefs.remove("ssid"); prefs.remove("pass");
}

String netsLine() {   // NETS count=2 list=Home|Hotspot   (names cannot contain '|': the WIFI command splits on it)
  String s = "NETS count=" + String(netCount()) + " list=";
  for (int i = 0; i < netCount(); i++) { if (i) s += "|"; s += netSsid(i); }
  return s;
}

bool haveCreds() { return netCount() > 0; }

bool wifiConnecting = false;   // connectWiFi() is running (it does its own scanning)

// From service(), in every mode (eyes, sleep, clock, games): when the Wi-Fi is lost, scan every 30 s and join the best
// saved network in range (e.g. back to the home Wi-Fi when the phone hotspot goes away). The ESP32's own
// auto-reconnect only retries the network it lost, so it is switched off.
void wifiKeepAlive() {
  if (!wifiEnabled || napRadioOff || !wifiTried || wifiConnecting || !haveCreds()) return;
  if (wifiGraceUntil && (int32_t)(millis() - wifiGraceUntil) < 0 && WiFi.status() != WL_CONNECTED) return;
  wifiGraceUntil = 0;
  if (WiFi.status() == WL_CONNECTED) {
    if (wifiScanning) { wifiScanning = false; WiFi.scanDelete(); }
    if (!wifiUp) {                               // (re)connected in the background
      wifiUp = true;
      say("EVT wifi=ok ip=" + WiFi.localIP().toString() + " ssid=" + WiFi.SSID());
      startTime();
    }
    return;
  }
  if (wifiUp) {                                  // just lost it
    wifiUp = false;
    say("EVT wifi=lost");
    lastWifiTry = millis() - 27000;              // first look in ~3 s
  }
  if (!wifiScanning && millis() - lastWifiTry > 30000) {
    lastWifiTry = millis();
    WiFi.disconnect();
    WiFi.scanNetworks(true);
    wifiScanning = true;
  } else if (wifiScanning && WiFi.scanComplete() == WIFI_SCAN_FAILED) {   // radio busy: try again soon
    wifiScanning = false;
    WiFi.scanDelete();
    lastWifiTry = millis() - 25000;
  } else if (wifiScanning && WiFi.scanComplete() != WIFI_SCAN_RUNNING) {  // scan done: join the best saved one
    wifiScanning = false;
    int found = WiFi.scanComplete(), order[MAX_NETS];
    int k = netOrder(found < 0 ? 0 : found, order);
    WiFi.scanDelete();
    int i = k ? order[0] : 0;
    String ss = netSsid(i), ps = netPass(i);
    say("EVT wifi=scan seen=" + String(found < 0 ? 0 : found) + " saved_in_range=" + String(k) + " try=" + ss);
    WiFi.begin(ss.c_str(), ps.c_str());
  }
}

// After a scan (n results): saved networks in range, strongest first; a just-added one goes first. Returns how many.
int netOrder(int n, int *order) {
  int k = 0, rssi[MAX_NETS];
  for (int i = 0; i < netCount(); i++) {
    String ss = netSsid(i);
    int best = -1000;
    for (int j = 0; j < n; j++) if (WiFi.SSID(j) == ss && WiFi.RSSI(j) > best) best = WiFi.RSSI(j);
    if (best == -1000) continue;
    if (ss == preferNet) best = 1000;
    int p = k++;
    while (p > 0 && rssi[p - 1] < best) { order[p] = order[p - 1]; rssi[p] = rssi[p - 1]; p--; }
    order[p] = i; rssi[p] = best;
  }
  return k;
}

void applySettings() {
  display.setRotation(flipScreen ? 2 : 0);
  display.ssd1306_command(SSD1306_SETCONTRAST);
  int b = powerBrightness();                         // power mode: USB / battery brightness
  display.ssd1306_command((uint8_t)(nightNow ? min(b, NIGHT_CONTRAST) : b));
}

void loadSettings() {
  brightness = prefs.getInt("bright", 255);
  flipScreen = prefs.getBool("flip", false);
  autoUpdate = prefs.getBool("autoupd", true);
  sleepAfterSec = prefs.getInt("sleep", 30);
  nightOn = prefs.getBool("night", true);
  nightFrom = prefs.getInt("nfrom", 23);
  nightTo = prefs.getInt("nto", 7);
}

bool isEyes(const String &n) { return n.equalsIgnoreCase("eyes"); }

// ---------- night mode ----------
bool hourInNight(int h) {
  if (nightFrom == nightTo) return false;
  return nightFrom < nightTo ? (h >= nightFrom && h < nightTo) : (h >= nightFrom || h < nightTo);
}

void nightTick(bool force) {   // from service(): re-checks the clock every few seconds
  static uint32_t last = 0;
  if (!force && last && millis() - last < 3000) return;
  last = millis() ? millis() : 1;
  bool n = false;
  struct tm tmv;
  if (nightOn && timeOk() && getLocalTime(&tmv, 0)) n = hourInNight(tmv.tm_hour);
  if (n != nightNow) {
    nightNow = n;
    applySettings();
    say(String("EVT night=") + (n ? 1 : 0));
  }
}

// ---------- allowed phones ----------
String tokenHash(const String &tok) {   // first 8 bytes of SHA-256, as hex
  uint8_t h[32];
  mbedtls_sha256_context c;
  mbedtls_sha256_init(&c);
  mbedtls_sha256_starts(&c, 0);
  mbedtls_sha256_update(&c, (const uint8_t *)tok.c_str(), tok.length());
  mbedtls_sha256_finish(&c, h);
  mbedtls_sha256_free(&c);
  char b[17];
  for (int i = 0; i < 8; i++) snprintf(b + 2 * i, 3, "%02x", h[i]);
  return String(b);
}

bool validToken(const String &t) {
  if (t.length() < 16 || t.length() > 64) return false;
  for (size_t i = 0; i < t.length(); i++) if (!isAlphaNumeric(t[i])) return false;
  return true;
}

int phoneCount() {
  String s = prefs.getString("phones", "");
  if (!s.length()) return 0;
  int n = 1;
  for (size_t i = 0; i < s.length(); i++) if (s[i] == ',') n++;
  return n;
}

bool phoneKnown(const String &tok) {
  String s = "," + prefs.getString("phones", "") + ",";
  return s.indexOf("," + tokenHash(tok) + ",") >= 0;
}

void removePhone(const String &tok) {
  String h = tokenHash(tok), old = prefs.getString("phones", ""), s;
  int start = 0;
  while (old.length() && start <= (int)old.length()) {
    int end = old.indexOf(',', start);
    if (end < 0) end = old.length();
    String one = old.substring(start, end);
    if (one.length() && one != h) { if (s.length()) s += ","; s += one; }
    start = end + 1;
  }
  if (s != old) { if (s.length()) prefs.putString("phones", s); else prefs.remove("phones"); }
}

int pairedCount() { return NimBLEDevice::getNumBonds() + phoneCount(); }   // encrypted bonds + touch-paired tokens

void addPhone(const String &tok) {   // newest first; the oldest is dropped when the list is full
  if (phoneKnown(tok)) return;
  String s = tokenHash(tok), old = prefs.getString("phones", "");
  int kept = 1, start = 0;
  while (old.length() && start <= (int)old.length() && kept < MAX_PHONES) {
    int end = old.indexOf(',', start);
    if (end < 0) end = old.length();
    s += "," + old.substring(start, end);
    kept++;
    start = end + 1;
  }
  prefs.putString("phones", s);
}

void sendStatus() {
  String s = "STATUS v=" FW_VERSION;
  s += " wifi=" + String(WiFi.status() == WL_CONNECTED ? 1 : 0);
  s += " ssid=" + (WiFi.status() == WL_CONNECTED ? WiFi.SSID() : (netCount() ? netSsid(0) : String("-")));
  s += " nets=" + String(netCount());
  s += " ip=" + (WiFi.status() == WL_CONNECTED ? WiFi.localIP().toString() : String("-"));
  s += " rssi=" + String(WiFi.status() == WL_CONNECTED ? WiFi.RSSI() : 0);
  s += " mode=" + modeStr;
  s += " anims=" + String(nameCount);
  s += " city=" + locCity;
  s += " locsrc=" + locSrc;
  s += " autoupdate=" + String(autoUpdate ? 1 : 0);
  s += " part=" + String(esp_ota_get_running_partition()->label);
  s += " ota=" + otaState();
  s += " sleep=" + String(sleepAfterSec);
  s += " asleep=" + String(sleeping ? 1 : 0);
  s += " bright=" + String(brightness);
  s += " flip=" + String(flipScreen ? 1 : 0);
  s += " night=" + String(nightOn ? 1 : 0);
  s += " nightfrom=" + String(nightFrom);
  s += " nightto=" + String(nightTo);
  s += " nightnow=" + String(nightNow ? 1 : 0);
  s += " phones=" + String(pairedCount());
  s += " bonds=" + String(NimBLEDevice::getNumBonds());
  s += " secure=" + String(bleSecure ? 1 : 0);
  s += " cloud=" + String(cloudState());
  s += " notify=" + String(notifyOn ? 1 : 0) + " notifyall=" + String(notifyAll ? 1 : 0) + " ancs=" + String(ancsReady ? 1 : 0);
  s += " battery=" + String(batOn ? 1 : 0) + " bat=" + batStatus() + " batmv=" + String(batMv) + " chg=" + String(batChg ? 1 : 0) + " batshow=" + String(batShow ? 1 : 0) + " batcal=" + String(batCalValue());
  s += " claude=" + claudeStatus();
  s += powerStatus();
  s += funStatus();
  s += String(" face=") + FACES[faceIdx].id;
  s += " touch=" + String(digitalRead(PIN_TOUCH) == HIGH ? 1 : 0);
  s += " best_flappy=" + String(prefs.getUInt("bestF", 0));
  s += " best_dino=" + String(prefs.getUInt("bestD", 0));
  s += " games=" + String(cloudGameCount);
  s += " heap=" + String(ESP.getFreeHeap());
  s += " maxblk=" + String((unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));
  s += " up=" + String(millis() / 1000);
  say(s);
}

void handleCommand(String line, bool fromBle) {
  line.trim();
  if (!line.length()) return;
  int sp = line.indexOf(' ');
  String cmd = (sp < 0) ? line : line.substring(0, sp);
  String arg = (sp < 0) ? "" : line.substring(sp + 1);
  cmd.toUpperCase();
  arg.trim();

  // Bluetooth is locked until the phone is recognised (HELLO) or allowed with a touch. The serial cable is trusted.
  if (fromBle && !bleAuthed && cmd != "HELLO" && cmd != "PING") {
    say(cmd == "AUTH" ? "ERR this app is too old: reload it" : "ERR locked: send HELLO <token>");
    return;
  }

  bool passive = cmd == "NETS" || cmd == "CLOUD" || cmd == "PING" || cmd == "STATUS" || cmd == "LIST" || cmd == "WEATHER" || cmd == "TIME" || cmd == "HELP" || cmd == "GAMES" || cmd == "SHOT" ||
                 cmd == "CLAUDE";   // usage updates from the PC every few seconds: background data, must not wake the robot
  if (!passive) markActivity();

  if (cmd == "PING") say("PONG");
  else if (cmd == "HELLO") {
    if (!fromBle) say("OK auth");
    else if (bleAuthed) { if (bleSecure && validToken(arg)) removePhone(arg); say("OK auth"); }
    else if (!validToken(arg)) say("ERR bad token");
    else if (secPending) helloLater = arg;   // answered when the Bluetooth pairing finishes (secFinish)
    else helloFallback(arg);
  } else if (cmd == "UNPAIR") {
    prefs.remove("phones");
    NimBLEDevice::deleteAllBonds();
    say("OK unpaired");   // this link stays open; other phones must pair again
  } else if (cmd == "BLESIM") {   // serial-only test hook: handle a line as if it came over Bluetooth
    if (fromBle) say("ERR unknown command (HELP)");
    else if (arg.equalsIgnoreCase("BYE")) { bleAuthed = false; bleSecure = false; secPending = false; helloLater = ""; say("OK bye"); }   // simulated disconnect
    else if (arg.equalsIgnoreCase("CONNECT")) {   // simulated connect: the pairing request is now running
      bleAuthed = false; bleSecure = false; helloLater = ""; secSim = true; secStart = millis(); secPending = true; say("OK connect");
    } else if (arg.startsWith("SEC ") || arg.startsWith("sec ")) {   // simulated phone pairing: number to confirm
      secSim = true; secPin = arg.substring(4).toInt(); secHandle = 0xFFFF; secAskSeq = bleConnSeq; secAsk = true; say("OK sec");
    } else if (arg.startsWith("SECDONE ") || arg.startsWith("secdone ")) {   // simulated end of pairing: 1 ok, 0 failed
      secSim = true; secDone = arg.substring(8).toInt() ? 1 : -1; say("OK secdone");
    }
    else if (reqPair || pairToken.length()) handleCommand(arg, true);   // a pairing is running: leave its source alone
    else { pairSim = true; handleCommand(arg, true); if (!reqPair) pairSim = false; }
  } else if (cmd == "CLOUD") {
    cloudCommand(arg);
  } else if (cmd == "NOTIFY" || cmd == "CALL") {
    notifyCommand(cmd, arg);
  } else if (cmd == "ASK") {
    askCommand(arg);
  } else if (cmd == "CLAUDE") {
    claudeCommand(arg);
  } else if (cmd == "FACE") {
    int k = -1;
    for (int i = 0; i < FACE_COUNT; i++) if (arg.equalsIgnoreCase(FACES[i].id)) k = i;
    if (k < 0) { String l = "ERR faces:"; for (int i = 0; i < FACE_COUNT; i++) l += String(" ") + FACES[i].id; say(l); }
    else { faceSet(k); say(String("OK face ") + FACES[k].id); }
  } else if (cmd == "POWERSIM") {
    if (fromBle) say("ERR unknown command (HELP)"); else powerCommand(arg);
  } else if (cmd == "BATSIM") {
    if (fromBle) say("ERR unknown command (HELP)"); else batCommand(cmd, arg);
  } else if (cmd == "UPDATE") {
    String path = "firmware/manifest.json";
    bool apply = true;
    if (arg.equalsIgnoreCase("CHECK")) apply = false;
    else if (arg.length()) {
      bool okPath = arg.length() < 60 && arg.indexOf("..") < 0 && arg[0] != '/';
      for (size_t i = 0; i < arg.length() && okPath; i++) { char ch = arg[i]; if (!(isAlphaNumeric(ch) || ch == '_' || ch == '-' || ch == '.' || ch == '/')) okPath = false; }
      if (!okPath) { say("ERR bad manifest path"); return; }
      path = arg;
    }
    if (WiFi.status() != WL_CONNECTED) say("ERR no Wi-Fi");
    else { reqOta = path; reqOtaApply = apply; say(apply ? "OK updating" : "OK checking"); }
  } else if (cmd == "SHOW") {
    arg.toLowerCase();
    if (arg == "clock") { reqWidget = 1; say("OK show clock"); }
    else if (arg == "weather") { reqWidget = 2; say("OK show weather"); }
    else say("ERR use: SHOW clock|weather");
  } else if (cmd == "WEATHER") {
    if (!(wx.valid && millis() - wx.last < 60000)) fetchWeather();
    if (wx.valid) say(weatherLine());
    else say("ERR weather fetch failed (is Wi-Fi up?)");
  } else if (cmd == "TIME") {
    struct tm tmv;
    if (!timeOk() || !getLocalTime(&tmv, 0)) say("ERR time not synced");
    else {
      char b[24];
      strftime(b, sizeof b, "%Y-%m-%d %H:%M:%S", &tmv);
      say("TIME " + String(b) + " tz=" + String(tzOffset));
    }
  } else if (cmd == "LOC") {
    // LOC <lat>,<lon>,<name>[,gps|manual]   or   LOC AUTO (find the city from the internet address)
    if (arg.equalsIgnoreCase("AUTO")) {
      locSrc = "ip"; prefs.putString("locsrc", locSrc);
      lastIpLoc = 0;
      if (WiFi.status() == WL_CONNECTED) reqLoc = true;
      say("OK loc auto");
      return;
    }
    int c1 = arg.indexOf(','), c2 = (c1 < 0) ? -1 : arg.indexOf(',', c1 + 1);
    String a = (c1 < 0) ? "" : arg.substring(0, c1), o = (c2 < 0) ? "" : arg.substring(c1 + 1, c2);
    a.trim(); o.trim();
    char *e1 = nullptr, *e2 = nullptr;
    float la = strtof(a.c_str(), &e1), lo = strtof(o.c_str(), &e2);
    bool numOk = c2 > 0 && a.length() && o.length() && e1 && e2 && *e1 == 0 && *e2 == 0;
    if (!numOk || la < -90 || la > 90 || lo < -180 || lo > 180) say("ERR use: LOC <lat>,<lon>,<name>[,gps] or LOC AUTO");
    else {
      String nm = arg.substring(c2 + 1), src = "manual";
      int c3 = nm.lastIndexOf(',');
      if (c3 >= 0) {
        String tag = nm.substring(c3 + 1); tag.trim(); tag.toLowerCase();
        if (tag == "gps" || tag == "manual") { src = tag; nm = nm.substring(0, c3); }
      }
      setLocation(la, lo, nm, src);
      say("OK loc " + locCity + " src=" + locSrc);
    }
  }
  else if (cmd == "HELP") say("CMDS: PING STATUS LIST HELLO <token> UNPAIR PLAY <name> EYES UPDATE [CHECK] SHOW <clock|weather> WEATHER TIME LOC <lat>,<lon>,<name>[,gps]|AUTO SET <brightness 0-255|flip 0-1|autoupdate 0-1|sleep 0-3600|night 0-1|nightfrom 0-23|nightto 0-23|notify 0-1|notifyall 0-1|battery 0-1|pmode full|balanced|saver|brightbat 0-255|rest 0-240|wifi 0-1|ble 0-1> <n> MENU GAMES GAME <id> TAP HOLD EXIT SHOT WIFI <ssid>|<pass> FORGET RELOAD NETS FORGET [ssid] FACE <eyes|cute|visor> NOTIFY <app>|<title>|<msg> CALL <name>|END CLAUDE <s%> <reset> <w%> <reset> ASK <id>|<tool>|<what> CLOUD [ON|OFF|NEWKEY] (serial: SCRIPT BEGIN|DATA|RUN, BLESIM <cmd>|BYE|CONNECT|SEC <pin>|SECDONE 0-1, BATSIM <mV>, POWERSIM usb|bat|real)");
  else if (cmd == "STATUS") sendStatus();
  else if (cmd == "LIST") {
    String s = "LIST eyes";   // the built-in face first, then the cloud animations
    for (int i = 0; i < nameCount; i++) if (!isEyes(names[i])) { s += ","; s += names[i]; }
    say(s);
  } else if (cmd == "PLAY") {
    bool found = false;
    if (isEyes(arg)) { reqEyes = true; say("OK play eyes"); return; }
    if (WiFi.status() != WL_CONNECTED) { say("ERR animations need Wi-Fi"); return; }
    for (int i = 0; i < nameCount && !found; i++)
      if (names[i].equalsIgnoreCase(arg)) { reqAnim = names[i]; found = true; break; }
    say(found ? "OK play " + reqAnim : "ERR no such animation (is Wi-Fi up?)");
  } else if (cmd == "SET") {
    int sp2 = arg.indexOf(' ');
    String key = (sp2 < 0) ? arg : arg.substring(0, sp2);
    String val = (sp2 < 0) ? "" : arg.substring(sp2 + 1);
    key.toLowerCase();
    val.trim();
    if (!val.length()) { say("ERR use: SET <key> <value>"); }
    else if (key == "brightness") {
      brightness = constrain(val.toInt(), 0, 255);
      prefs.putInt("bright", brightness); applySettings();
      say("OK brightness " + String(brightness));
    } else if (key == "flip") {
      flipScreen = val.toInt() != 0;
      prefs.putBool("flip", flipScreen); applySettings();
      say("OK flip " + String(flipScreen ? 1 : 0));
    } else if (key == "autoupdate") {
      autoUpdate = val.toInt() != 0;
      prefs.putBool("autoupd", autoUpdate);
      say("OK autoupdate " + String(autoUpdate ? 1 : 0));
    } else if (key == "sleep") {
      sleepAfterSec = constrain(val.toInt(), 0, 3600);
      prefs.putInt("sleep", sleepAfterSec);
      lastActivity = millis();
      say("OK sleep " + String(sleepAfterSec));
    } else if (key == "batcal") {   // battery reading correction in 1/1000 (1020 = +2%): battery.ino
      batSetCal(val.toInt());
    } else if (key == "notify" || key == "notifyall" || key == "battery" || key == "batshow") {
      bool v = val.toInt() != 0;
      if (key == "notify") { notifyOn = v; prefs.putBool("notify", v); }
      else if (key == "notifyall") { notifyAll = v; prefs.putBool("notifyall", v); }
      else if (key == "batshow") { batShow = v; prefs.putBool("batshow", v); }
      else { prefs.putBool("battery", v); batInit(); if (!v) batPct = -1; }
      say("OK " + key + " " + String(v ? 1 : 0));
    } else if (key == "night" || key == "nightfrom" || key == "nightto") {
      int v = val.toInt();
      if (key == "night") { nightOn = v != 0; prefs.putBool("night", nightOn); v = nightOn ? 1 : 0; }
      else if (key == "nightfrom") { nightFrom = constrain(v, 0, 23); prefs.putInt("nfrom", nightFrom); v = nightFrom; }
      else { nightTo = constrain(v, 0, 23); prefs.putInt("nto", nightTo); v = nightTo; }
      say("OK " + key + " " + String(v));
      nightTick(true);   // takes effect right away
    } else if (!powerSetting(key, val, fromBle, cmdFromCloud)) say("ERR unknown setting");
  } else if (cmd == "EYES") { reqEyes = true; say("OK eyes"); }
  else if (cmd == "MENU") { reqMenu = true; say("OK menu"); }
  else if (cmd == "HOLD") { evHold = true; say("OK hold"); }
  else if (cmd == "GAME") {
    arg.toLowerCase();
    int ci = findCloudGame(arg);
    if (arg == "flappy") { reqGame = 1; say("OK game flappy"); }
    else if (arg == "dino") { reqGame = 2; say("OK game dino"); }
    else if (ci >= 0) {
      if (WiFi.status() != WL_CONNECTED) say("ERR game " + arg + " needs Wi-Fi");
      else { reqGame = GAME_CLOUD_BASE + ci; say("OK game " + arg); }
    } else say("ERR unknown game (GAMES lists them)");
  } else if (cmd == "GAMES") say(gamesLine());
  else if (cmd == "SHOT") sendShot("SHOT ");
  else if (cmd == "PET") petCommand(arg);
  else if (cmd == "FOCUS") focusCommand(arg);
  else if (cmd == "SCRIPT") scriptCommand(arg, fromBle);
  else if (cmd == "TAP") { evPress = true; evTap = true; say("OK tap"); }
  else if (cmd == "EXIT") { reqExit = true; say("OK exit"); }
  else if (cmd == "WIFI") {
    int bar = arg.indexOf('|');
    if (bar < 1 || bar > 32) { say("ERR use: WIFI <ssid>|<password>"); return; }
    netAdd(arg.substring(0, bar), arg.substring(bar + 1));
    preferNet = arg.substring(0, bar);
    reqWifi = true;
    say("OK wifi saved, connecting");
    say(netsLine());
  } else if (cmd == "NETS") say(netsLine());
  else if (cmd == "FORGET") {   // FORGET = every network, FORGET <ssid> = just that one
    if (!arg.length()) { netsWrite(nullptr, nullptr, 0); reqWifi = true; say("OK wifi forgotten"); }
    else if (!netForget(arg)) { say("ERR no saved network " + arg); return; }
    else {
      if (WiFi.status() == WL_CONNECTED && WiFi.SSID() == arg) reqWifi = true;   // forgot the one in use: switch
      say("OK wifi forgotten " + arg);
    }
    say(netsLine());
  } else if (cmd == "RELOAD") { reqReload = true; say("OK reload"); }
  else if (cmd == "FACTORY") {   // Bluetooth / USB only (refused over the internet)
    if (arg != "YES") { say("ERR use: FACTORY YES (erases Wi-Fi, phones, link code, pet and settings)"); return; }
    say("OK factory reset");
    factoryReset();
  }
  else say("ERR unknown command (HELP)");
}

void idleTick();

void secTick();

void service() {
  wifiKeepAlive();
  ancsTick();
  batTick();
  powerTick();
  cloudTick();
  secTick();
  idleTick();
  locTick();
  nightTick(false);
  funTick();   // pet.ino: pet needs, saving, mood reactions
  otaTick();  // runs from every loop that services commands, not just loop(): the player never returns to loop()
  pollSerial();
  char b[CMD_LEN];
  while (xQueueReceive(cmdQueue, b, 0) == pdTRUE) {
    String line(b + 1);
    if (b[0] == 'C') {   // from the internet: everything except changing the Wi-Fi and the cable-only test tools
      String w = line;
      w.trim();
      int sp = w.indexOf(' ');
      if (sp > 0) w = w.substring(0, sp);
      w.toUpperCase();
      if (w == "WIFI" || w == "FORGET" || w == "SCRIPT" || w == "BLESIM" || w == "HELLO" || w == "BATSIM" || w == "POWERSIM" || w == "FACTORY") { say("ERR not allowed over the internet"); continue; }
    }
    cmdFromCloud = b[0] == 'C';
    handleCommand(line, b[0] == 'B');
    cmdFromCloud = false;
  }
}

bool pendingRequest() { return reqGame || reqAnim.length() || reqWifi || reqReload || reqMenu || reqEyes || reqWidget || reqOta.length() || reqSleep || wakeReq || reqScriptTest || reqLoc || reqPair || secAsk || secDone || askPending || (notifPending() && ((!inGame && !focusWork()) || callActive)); }

// ---------- touch ----------
void touchUpdate() {
  bool now = digitalRead(PIN_TOUCH) == HIGH;
  uint32_t t = millis();
  if (now != tDown && t - tLastChange > 30) {
    tLastChange = t;
    tDown = now;
    if (now) { tDownAt = t; holdFired = false; longFired = false; evPress = true; markActivity(); funTouched(); }
    else if (!holdFired && t - tDownAt < HOLD_MS) evTap = true;
  }
  if (tDown && !holdFired && t - tDownAt >= HOLD_MS) { holdFired = true; evHold = true; }
  if (tDown && !longFired && t - tDownAt >= LONG_MS) { longFired = true; evLong = true; }
}

// tap = clock <-> weather / stop an animation (back to the eyes), hold = open the menu
void navTouch() {
  if (millis() - wakeAt < 1200) { evPress = evTap = evHold = evLong = false; return; }   // the touch that woke it does nothing else
  evPress = false;
  evLong = false;
  if (take(evTap)) {
    if (widgetMode) widgetMode = (widgetMode == 1) ? 2 : 1;   // clock <-> weather
    else if (holdName.length()) reqEyes = true;
    say("EVT touch=tap");
  }
  if (take(evHold)) { reqMenu = true; say("EVT touch=hold"); }
}

// service commands and touch; true if the current activity should stop
bool interrupted() {
  service();
  touchUpdate();
  navTouch();
  return pendingRequest();
}

void waitService(uint32_t ms) {
  uint32_t t0 = millis();
  while (millis() - t0 < ms && !pendingRequest()) { interrupted(); delay(20); }
}

// ---------- Wi-Fi / network ----------
// Looks for the saved networks and joins the strongest one in range (a just-added one is tried first).
bool connectWiFi() {
  wifiConnecting = true;
  struct Done { ~Done() { wifiConnecting = false; } } done;
  modeStr = "wifi";
  connectingFrame("looking for WiFi...");
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(false);         // wifiKeepAlive() decides which saved network to rejoin
  WiFi.setTxPower(WIFI_POWER_8_5dBm);  // many C3 Super Minis fail to join at full power
  WiFi.disconnect();
  uint32_t t0 = millis();
  int found = WIFI_SCAN_FAILED;
  for (int attempt = 0; attempt < 3 && found < 0; attempt++) {   // a scan right after a disconnect can fail: retry
    WiFi.scanDelete();
    delay(300);
    WiFi.scanNetworks(true);
    t0 = millis();
    while (WiFi.scanComplete() == WIFI_SCAN_RUNNING && millis() - t0 < 8000) {
      if (interrupted()) return false;
      connectingFrame("looking for WiFi...");
      delay(60);
    }
    found = WiFi.scanComplete();
  }
  int order[MAX_NETS];
  int k = netOrder(found < 0 ? 0 : found, order);
  WiFi.scanDelete();
  if (k == 0) { order[0] = 0; k = 1; }   // none seen (hidden network?): try the most recent anyway
  say("EVT wifi=scan seen=" + String(found < 0 ? 0 : found) + " saved_in_range=" + String(k));
  preferNet = "";
  for (int a = 0; a < k; a++) {
    String ssid = netSsid(order[a]), pass = netPass(order[a]);
    WiFi.begin(ssid.c_str(), pass.c_str());
    t0 = millis();
    while (WiFi.status() != WL_CONNECTED && millis() - t0 < 15000) {
      if (interrupted()) return false;
      connectingFrame(ssid);
      delay(60);
    }
    if (WiFi.status() == WL_CONNECTED) break;
    say("EVT wifi=fail ssid=" + ssid);
    WiFi.disconnect();
  }
  if (WiFi.status() != WL_CONNECTED) {
    sadScreen("WiFi didn't work :(", "check it in the app");
    say("EVT wifi=fail");
    waitService(4000);
    return false;
  }
  wifiUp = true;
  say("EVT wifi=ok ip=" + WiFi.localIP().toString());
  startTime();
  return true;
}

uint8_t *download(const String &url, size_t &len) {
  len = 0;
  WiFiClientSecure client;
  client.setInsecure();  // public data only; certificate pinning comes with the backend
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
  int total = http.getSize();
  size_t cap = (total > 0) ? (size_t)total : 32 * 1024;
  if (cap > MAX_FILE_BYTES) { http.end(); return nullptr; }
  uint8_t *buf = (uint8_t *)malloc(cap + 1);
  if (!buf) { http.end(); return nullptr; }
  WiFiClient *stream = http.getStreamPtr();
  uint32_t lastData = millis();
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
    if (dlAnimate) loadingFrame();
  }
  http.end();
  buf[len] = 0;
  return buf;
}

// ---- list cache (NVS): the animation + game lists survive a restart, so the Games menu and the app's lists work
// before Wi-Fi is up. Written only when the downloaded list differs from the cached one (saves flash wear).
#define CACHE_MAX 3800                 // NVS strings are limited to ~4000 bytes
void cachePut(const char *key, const String &v) {
  if (v.length() > CACHE_MAX) { prefs.remove(key); return; }
  if (prefs.getString(key, "") != v) prefs.putString(key, v);
}

int parseAnimList(const String &text) {   // one name per line
  int count = 0, start = 0;
  while (start < (int)text.length() && count < MAX_ANIMS) {
    int end = text.indexOf('\n', start);
    if (end < 0) end = text.length();
    String line = text.substring(start, end);
    line.trim();
    if (validAnimName(line)) names[count++] = line;
    start = end + 1;
  }
  return count;
}

bool loadIndex() {
  size_t len;
  uint8_t *buf = download(String(BASE_URL) + "index.txt", len);
  if (!buf) return false;
  String text((char *)buf);
  free(buf);
  int count = parseAnimList(text);
  if (!count) return false;
  nameCount = count;
  String joined;
  for (int i = 0; i < nameCount; i++) { if (i) joined += '\n'; joined += names[i]; }
  cachePut("c_anims", joined);
  say("EVT anims=" + String(nameCount));
  return true;
}

// ---------- location ----------
// Priority: a city the owner chose (app search = "manual", phone GPS = "gps") is never overwritten.
// Otherwise ("default" / "ip") the robot looks itself up from its internet address after connecting and once a day.
void setLocation(float la, float lo, const String &name, const String &src) {
  String clean = "";
  for (size_t i = 0; i < name.length(); i++) { char ch = name[i]; if (ch >= 32 && ch < 127 && ch != ',') clean += ch; }
  clean.trim();
  if (clean.length() > 16) clean = clean.substring(0, 16);
  if (!clean.length()) clean = "My city";
  locLat = la; locLon = lo; locCity = clean; locSrc = src;
  prefs.putFloat("lat", la); prefs.putFloat("lon", lo); prefs.putString("city", clean); prefs.putString("locsrc", src);
  wx.valid = false; wx.lastTry = 0;          // fetch the weather for the new place
}

bool locIsAuto() { return locSrc == "default" || locSrc == "ip"; }

// City from the internet address: ipwho.is (HTTPS), falling back to ip-api.com. City-level accuracy only:
// some internet providers are registered in another city, which is why the app has "Use my location".
bool ipLocate() {
  if (WiFi.status() != WL_CONNECTED || !locIsAuto()) return false;
  float la = 0, lo = 0;
  String city = "";
  int off = -999999;
  {
    WiFiClientSecure client;
    client.setInsecure();   // public, non-secret data
    HTTPClient http;
    http.setTimeout(10000);
    if (http.begin(client, "https://ipwho.is/?fields=success,city,latitude,longitude,timezone")) {
      if (http.GET() == 200) {
        JsonDocument d;
        if (!deserializeJson(d, http.getString()) && (d["success"] | false)) {
          la = d["latitude"] | 0.0f; lo = d["longitude"] | 0.0f; city = String((const char *)(d["city"] | ""));
          off = d["timezone"]["offset"] | -999999;
        }
      }
      http.end();
    }
  }
  if (!city.length()) {
    WiFiClient plain;
    HTTPClient http;
    http.setTimeout(10000);
    if (http.begin(plain, "http://ip-api.com/json/?fields=status,city,lat,lon,offset")) {
      if (http.GET() == 200) {
        JsonDocument d;
        if (!deserializeJson(d, http.getString()) && String((const char *)(d["status"] | "")) == "success") {
          la = d["lat"] | 0.0f; lo = d["lon"] | 0.0f; city = String((const char *)(d["city"] | ""));
          off = d["offset"] | -999999;
        }
      }
      http.end();
    }
  }
  lastIpLoc = millis() ? millis() : 1;
  if (!city.length() || (la == 0 && lo == 0) || la < -90 || la > 90 || lo < -180 || lo > 180) {
    lastIpLoc = millis() - 23UL * 3600UL * 1000UL;   // failed: try again in about an hour
    say("EVT loc=fail");
    return false;
  }
  setLocation(la, lo, city, "ip");
  if (off > -50400 && off < 50400 && off != tzOffset) { tzOffset = off; prefs.putInt("tz", off); startTime(); }
  say("EVT loc=auto city=" + locCity);
  return true;
}

// From service(): ask for an IP lookup soon after Wi-Fi is up and then daily, only while the eyes/animations show.
void locTick() {
  if (reqLoc || !locIsAuto() || WiFi.status() != WL_CONNECTED || !modeStr.startsWith("anim")) return;
  if (lastIpLoc == 0 || millis() - lastIpLoc > 24UL * 3600UL * 1000UL) { lastIpLoc = millis() ? millis() : 1; reqLoc = true; }
}

// ---------- clock + weather widgets ----------
bool timeOk() { return time(nullptr) > 1700000000; }

void startTime() { configTime(tzOffset, 0, "pool.ntp.org", "time.google.com"); }

String weatherLine() {
  char b[160];
  snprintf(b, sizeof b, "WEATHER temp=%.1f feels=%.1f code=%d hum=%d wind=%.1f hi=%.1f lo=%.1f day=%d city=%s",
           wx.temp, wx.feels, wx.code, wx.hum, wx.wind, wx.hi, wx.lo, wx.day ? 1 : 0, locCity.c_str());
  return String(b);
}

// Open-Meteo: free, no API key. The reply also tells us the city's UTC offset.
bool fetchWeather() {
  wx.lastTry = millis();
  if (WiFi.status() != WL_CONNECTED) return false;
  String url = "https://api.open-meteo.com/v1/forecast?latitude=" + String(locLat, 4) + "&longitude=" + String(locLon, 4) +
               "&current=temperature_2m,apparent_temperature,relative_humidity_2m,weather_code,is_day,wind_speed_10m"
               "&daily=temperature_2m_max,temperature_2m_min&timezone=auto&forecast_days=1";
  // getString() understands chunked replies (Open-Meteo sends them), unlike our raw download().
  WiFiClientSecure client;
  client.setInsecure();   // public data only
  HTTPClient http;
  http.setTimeout(15000);
  if (!http.begin(client, url)) return false;
  int httpCode = http.GET();
  if (httpCode != 200) { Serial.printf("weather GET -> %d\n", httpCode); http.end(); return false; }
  String body = http.getString();
  http.end();
  JsonDocument doc;
  DeserializationError err = deserializeJson(doc, body);
  if (err) { Serial.printf("weather json error: %s (%u bytes)\n", err.c_str(), (unsigned)body.length()); return false; }
  JsonObject cur = doc["current"];
  if (cur.isNull()) return false;
  wx.temp = cur["temperature_2m"] | 0.0f;
  wx.feels = cur["apparent_temperature"] | wx.temp;
  wx.hum = cur["relative_humidity_2m"] | 0;
  wx.code = cur["weather_code"] | 0;
  wx.day = (cur["is_day"] | 1) != 0;
  wx.wind = cur["wind_speed_10m"] | 0.0f;
  wx.hi = doc["daily"]["temperature_2m_max"][0] | wx.temp;
  wx.lo = doc["daily"]["temperature_2m_min"][0] | wx.temp;
  int off = doc["utc_offset_seconds"] | tzOffset;
  if (off != tzOffset) { tzOffset = off; prefs.putInt("tz", off); }
  startTime();   // re-applies the (possibly new) offset
  wx.valid = true;
  wx.last = millis();
  say("EVT weather=ok temp=" + String(wx.temp, 1));
  return true;
}

void ensureWeather() {
  if (WiFi.status() != WL_CONNECTED) return;
  uint32_t now = millis();
  bool stale = wx.valid && now - wx.last > 15UL * 60UL * 1000UL;
  bool retry = !wx.valid && (wx.lastTry == 0 || now - wx.lastTry > 15000);
  if (stale || retry) {
    if (!wx.valid) showLines("Fetching weather...", locCity.c_str());
    fetchWeather();
  }
}

const char *wxText(int c) {
  if (c == 0) return "Clear";
  if (c <= 2) return "Partly cloudy";
  if (c == 3) return "Overcast";
  if (c == 45 || c == 48) return "Fog";
  if (c >= 51 && c <= 57) return "Drizzle";
  if (c >= 61 && c <= 67) return "Rain";
  if (c >= 71 && c <= 77) return "Snow";
  if (c >= 80 && c <= 82) return "Showers";
  if (c == 85 || c == 86) return "Snow showers";
  if (c >= 95) return "Thunderstorm";
  return "Weather";
}

void cloudShape(int x, int y, uint16_t col, int g) {
  display.fillCircle(x + 11, y + 22, 8 + g, col);
  display.fillCircle(x + 23, y + 17, 10 + g, col);
  display.fillCircle(x + 33, y + 23, 7 + g, col);
  display.fillRect(x + 11, y + 22 - g, 23, 9 + g * 2, col);
}
void drawCloud(int x, int y) { cloudShape(x, y, SSD1306_BLACK, 2); cloudShape(x, y, SSD1306_WHITE, 0); }
void drawSun(int cx, int cy, int r) {
  display.fillCircle(cx, cy, r, SSD1306_WHITE);
  for (int a = 0; a < 8; a++) {
    float ang = a * PI / 4;
    display.drawLine(cx + cos(ang) * (r + 2), cy + sin(ang) * (r + 2), cx + cos(ang) * (r + 5), cy + sin(ang) * (r + 5), SSD1306_WHITE);
  }
}
void drawMoon(int cx, int cy, int r) {
  display.fillCircle(cx, cy, r, SSD1306_WHITE);
  display.fillCircle(cx + r / 2 + 1, cy - r / 3, r - 1, SSD1306_BLACK);
}

// icon box is about 46 x 44 at (x, y)
void drawWxIcon(int code, bool day, int x, int y) {
  if (code == 0) {
    if (day) drawSun(x + 22, y + 22, 9); else drawMoon(x + 22, y + 22, 13);
  } else if (code <= 2) {
    if (day) drawSun(x + 14, y + 12, 6); else drawMoon(x + 14, y + 12, 8);
    drawCloud(x + 3, y + 8);
  } else if (code == 3) {
    drawCloud(x + 2, y + 6);
  } else if (code == 45 || code == 48) {
    for (int i = 0; i < 4; i++) display.drawFastHLine(x + 4 + (i % 2) * 6, y + 12 + i * 7, 32 - (i % 2) * 6, SSD1306_WHITE);
  } else if ((code >= 71 && code <= 77) || code == 85 || code == 86) {
    drawCloud(x + 2, y);
    for (int i = 0; i < 4; i++) {
      int px = x + 10 + i * 9, py = y + 36 + (i % 2) * 4;
      display.drawPixel(px, py, SSD1306_WHITE); display.drawPixel(px - 1, py, SSD1306_WHITE);
      display.drawPixel(px + 1, py, SSD1306_WHITE); display.drawPixel(px, py - 1, SSD1306_WHITE);
      display.drawPixel(px, py + 1, SSD1306_WHITE);
    }
  } else if (code >= 95) {
    drawCloud(x + 2, y);
    display.drawLine(x + 24, y + 31, x + 17, y + 38, SSD1306_WHITE);
    display.drawLine(x + 17, y + 38, x + 25, y + 38, SSD1306_WHITE);
    display.drawLine(x + 25, y + 38, x + 19, y + 44, SSD1306_WHITE);
  } else {   // drizzle, rain, showers
    drawCloud(x + 2, y);
    for (int i = 0; i < 4; i++) display.drawLine(x + 11 + i * 8, y + 34, x + 8 + i * 8, y + 41, SSD1306_WHITE);
  }
}

// Two little eyes that look at the time; they blink, squint when it is hot, shiver when it is cold.
void drawClockEyes() {
  uint32_t t = millis();
  bool hot = wx.valid && wx.temp >= 35, cold = wx.valid && wx.temp <= 10;
  bool blink = (t % 4200) < 130;
  int phase = (t / 2500) % 6;
  int gx = 0, gy = 3;                              // default gaze: down at the time
  if (phase == 2) { gx = -3; gy = 0; } else if (phase == 4) { gx = 3; gy = -1; }
  if (cold) gx += (int)((t / 70) % 3) - 1;
  for (int e = 0; e < 2; e++) {
    int cx = 14 + e * 22, cy = 9;
    if (blink) { display.drawFastHLine(cx - 7, cy, 15, SSD1306_WHITE); continue; }
    display.fillCircle(cx, cy, 8, SSD1306_WHITE);
    display.fillCircle(cx + gx, cy + gy, 3, SSD1306_BLACK);
    if (hot) {                                     // squint: eyelid covers the top half
      display.fillRect(cx - 9, cy - 9, 19, 8, SSD1306_BLACK);
      display.drawFastHLine(cx - 8, cy - 1, 17, SSD1306_WHITE);
    }
  }
  if (hot) {                                       // sweat drop
    display.fillCircle(50, 11, 2, SSD1306_WHITE);
    display.fillTriangle(50, 4, 48, 9, 52, 9, SSD1306_WHITE);
  }
}

void drawClock() {
  display.clearDisplay();
  display.setTextColor(SSD1306_WHITE);
  struct tm tmv;
  if (!timeOk() || !getLocalTime(&tmv, 0)) {
    drawClockEyes();
    display.setTextSize(1);
    centerText("Syncing time...", 34, 1);
    display.display();
    return;
  }
  drawClockEyes();
  char d[20];
  strftime(d, sizeof d, "%a %d %b", &tmv);
  int16_t x1, y1; uint16_t w, h;
  display.setTextSize(1);
  display.getTextBounds(d, 0, 0, &x1, &y1, &w, &h);
  display.setCursor(127 - w, 5);
  display.print(d);
  char tbuf[8];
  snprintf(tbuf, sizeof tbuf, "%02d%c%02d", tmv.tm_hour, (tmv.tm_sec % 2 == 0) ? ':' : ' ', tmv.tm_min);
  display.setTextSize(3);
  display.setCursor(19, 22);
  display.print(tbuf);
  display.drawFastHLine(0, 48, tmv.tm_sec * 128 / 60, SSD1306_WHITE);   // seconds bar
  display.setTextSize(1);
  if (wx.valid) {
    char left[24];
    String desc = String(wxText(wx.code));
    if (desc.length() > 9) desc = desc.substring(0, 9);
    snprintf(left, sizeof left, "%dC %s", (int)roundf(wx.temp), desc.c_str());
    display.setCursor(0, 54);
    display.print(left);
    String c = locCity.length() > 9 ? locCity.substring(0, 9) : locCity;
    display.getTextBounds(c.c_str(), 0, 0, &x1, &y1, &w, &h);
    display.setCursor(127 - w, 54);
    display.print(c);
  } else {
    display.setCursor(0, 54);
    display.print("no weather yet");
  }
  display.display();
}

void drawWeather() {
  display.clearDisplay();
  display.setTextColor(SSD1306_WHITE);
  display.setTextSize(1);
  display.setCursor(0, 0);
  display.print(locCity);
  struct tm tmv;
  if (timeOk() && getLocalTime(&tmv, 0)) {
    char b[8];
    snprintf(b, sizeof b, "%02d:%02d", tmv.tm_hour, tmv.tm_min);
    display.setCursor(127 - 30, 0);
    display.print(b);
  }
  if (!wx.valid) {
    centerText("No weather yet", 28, 1);
    display.display();
    return;
  }
  drawWxIcon(wx.code, wx.day, 0, 12);
  display.setTextSize(3);
  display.setCursor(50, 12);
  display.print((int)roundf(wx.temp));
  int cx = display.getCursorX();
  display.drawCircle(cx + 3, 14, 2, SSD1306_WHITE);
  display.setTextSize(2);
  display.setCursor(cx + 8, 12);
  display.print("C");
  display.setTextSize(1);
  display.setCursor(50, 38);
  display.print(wxText(wx.code));
  char b[32];
  snprintf(b, sizeof b, "H%d L%d", (int)roundf(wx.hi), (int)roundf(wx.lo));
  display.setCursor(50, 48);
  display.print(b);
  snprintf(b, sizeof b, "Feels %d  Hum %d%%", (int)roundf(wx.feels), wx.hum);
  display.setCursor(0, 56);
  display.print(b);
  display.display();
}

// Shows the clock or the weather until something else is requested.
void runWidget() {
  say(String("EVT mode=widget:") + (widgetMode == 1 ? "clock" : "weather"));
  uint32_t lastFrame = 0;
  while (widgetMode && !pendingRequest()) {
    service();
    touchUpdate();
    navTouch();
    if (pendingRequest() || !widgetMode) break;
    modeStr = (widgetMode == 1) ? "widget:clock" : "widget:weather";
    ensureWeather();
    if (millis() - lastFrame >= 100) {
      lastFrame = millis();
      if (widgetMode == 1) drawClock(); else drawWeather();
    }
    delay(10);
  }
}

// ---------- over-the-air updates ----------
// A release = firmware .bin + manifest.json {version, bin, size, sha256, sig}. The board downloads the .bin into the
// spare app slot, checks its SHA-256 and an ECDSA (P-256) signature made with the private key that only the owner holds,
// and only then switches slots. If the new firmware crashes before it confirms itself, the bootloader rolls back.

extern "C" bool verifyRollbackLater() { return true; }   // we confirm the new firmware ourselves (see otaTick)

String otaState() {
  esp_ota_img_states_t st;
  if (esp_ota_get_state_partition(esp_ota_get_running_partition(), &st) == ESP_OK) {
    if (st == ESP_OTA_IMG_PENDING_VERIFY) return "pending";
    if (st == ESP_OTA_IMG_VALID) return "valid";
    if (st == ESP_OTA_IMG_NEW) return "new";
  }
  return otaValidated ? "valid" : "unknown";
}

int cmpVersion(const String &a, const String &b) {   // "1.2.3" vs "1.10.0"
  int x[3] = {0, 0, 0}, y[3] = {0, 0, 0};
  sscanf(a.c_str(), "%d.%d.%d", &x[0], &x[1], &x[2]);
  sscanf(b.c_str(), "%d.%d.%d", &y[0], &y[1], &y[2]);
  for (int i = 0; i < 3; i++) if (x[i] != y[i]) return x[i] > y[i] ? 1 : -1;
  return 0;
}

static int hexVal(char ch) { if (ch >= '0' && ch <= '9') return ch - '0'; if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10; if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10; return -1; }
static size_t fromHex(const String &h, uint8_t *out, size_t max) {
  if (h.length() % 2) return 0;
  size_t n = h.length() / 2;
  if (n > max) return 0;
  for (size_t i = 0; i < n; i++) { int a = hexVal(h[2 * i]), b = hexVal(h[2 * i + 1]); if (a < 0 || b < 0) return 0; out[i] = (a << 4) | b; }
  return n;
}

void otaScreen(const char *l1, int pct) {
  display.clearDisplay();
  display.setTextColor(SSD1306_WHITE);
  display.setTextSize(1);
  display.setCursor(0, 8); display.print(l1);
  if (pct >= 0) {
    display.drawRect(0, 30, 128, 12, SSD1306_WHITE);
    display.fillRect(2, 32, (124 * pct) / 100, 8, SSD1306_WHITE);
    display.setCursor(0, 48); display.print(String(pct) + "%  keep power on");
  }
  display.display();
}

bool otaFail(const String &why) { say("ERR ota " + why); return false; }

// apply=false: only report whether a newer version exists.
bool otaRun(const String &path, bool apply) {
  if (WiFi.status() != WL_CONNECTED) return otaFail("no Wi-Fi");
  WiFiClientSecure client;
  client.setInsecure();   // authenticity comes from the signature below, not from the TLS certificate
  HTTPClient http;
  http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
  http.setTimeout(15000);
  if (!http.begin(client, String(BASE_URL) + path)) return otaFail("manifest request failed");
  int code = http.GET();
  if (code != 200) { http.end(); return otaFail("manifest HTTP " + String(code)); }
  String body = http.getString();
  http.end();
  JsonDocument m;
  if (deserializeJson(m, body)) return otaFail("manifest is not valid JSON");
  String ver = m["version"] | "", bin = m["bin"] | "", shaHex = m["sha256"] | "", sigHex = m["sig"] | "";
  uint32_t size = m["size"] | 0;
  if (!ver.length() || !bin.length() || shaHex.length() != 64 || !sigHex.length() || size < 100000) return otaFail("manifest incomplete");
  bool newer = cmpVersion(ver, FW_VERSION) > 0;
  say("UPDATE current=" FW_VERSION " available=" + ver + " newer=" + String(newer ? 1 : 0));
  if (!apply) return true;
  if (!newer) { say("OK up to date"); return true; }
  const esp_partition_t *next = esp_ota_get_next_update_partition(nullptr);
  if (!next || size > next->size) return otaFail("firmware does not fit the update slot");
  if (bin.indexOf("..") >= 0 || bin[0] == '/') return otaFail("bad firmware path");

  say("EVT ota=start version=" + ver + " size=" + String(size));
  otaScreen(("Updating to " + ver).c_str(), 0);
  // Download into the spare slot. Wi-Fi hiccups happen, so a stalled or cut-off download is retried from scratch (up to 3 tries).
  uint8_t digest[32];
  bool downloaded = false;
  static uint8_t buf[1024];
  for (int attempt = 1; attempt <= 3 && !downloaded; attempt++) {
    if (attempt > 1) { say("EVT ota=retry attempt=" + String(attempt)); otaScreen("Retrying...", 0); delay(2500); }
    if (!http.begin(client, String(BASE_URL) + bin)) continue;
    code = http.GET();
    if (code != 200) { http.end(); if (code >= 400 && code < 500) return otaFail("download HTTP " + String(code)); continue; }
    if ((uint32_t)http.getSize() != size) { http.end(); return otaFail("size differs from manifest"); }
    if (!Update.begin(size)) { http.end(); return otaFail(String("cannot start: ") + Update.errorString()); }

    mbedtls_sha256_context sha;
    mbedtls_sha256_init(&sha);
    mbedtls_sha256_starts(&sha, 0);
    WiFiClient *stream = http.getStreamPtr();
    uint32_t got = 0, lastData = millis();
    int lastPct = -1;
    while (got < size) {
      size_t avail = stream->available();
      if (!avail) {
        if (!http.connected() || millis() - lastData > 20000) break;
        delay(2);
        continue;
      }
      size_t n = stream->readBytes(buf, min(avail, min((size_t)sizeof buf, (size_t)(size - got))));
      if (!n) continue;
      mbedtls_sha256_update(&sha, buf, n);
      if (Update.write(buf, n) != n) { Update.abort(); mbedtls_sha256_free(&sha); http.end(); return otaFail("flash write failed"); }
      got += n;
      lastData = millis();
      int pct = (int)((uint64_t)got * 100 / size);
      if (pct != lastPct && pct % 5 == 0) { lastPct = pct; otaScreen(("Updating to " + ver).c_str(), pct); say("EVT ota=progress pct=" + String(pct)); }
    }
    http.end();
    mbedtls_sha256_finish(&sha, digest);
    mbedtls_sha256_free(&sha);
    if (got == size) downloaded = true;
    else Update.abort();   // cut off: throw the partial image away and try again
  }
  if (!downloaded) return otaFail("download incomplete");

  uint8_t want[32];
  if (fromHex(shaHex, want, 32) != 32 || memcmp(want, digest, 32) != 0) { Update.abort(); return otaFail("hash mismatch"); }
  uint8_t sig[80];
  size_t sigLen = fromHex(sigHex, sig, sizeof sig);
  mbedtls_pk_context pk;
  mbedtls_pk_init(&pk);
  int rc = mbedtls_pk_parse_public_key(&pk, (const unsigned char *)OTA_PUBKEY_PEM, strlen(OTA_PUBKEY_PEM) + 1);
  if (rc == 0 && sigLen) rc = mbedtls_pk_verify(&pk, MBEDTLS_MD_SHA256, digest, 32, sig, sigLen);
  else rc = -1;
  mbedtls_pk_free(&pk);
  if (rc != 0) { Update.abort(); return otaFail("signature invalid"); }

  if (!Update.end(true)) return otaFail(String("finish failed: ") + Update.errorString());
  say("EVT ota=done version=" + ver);
  otaScreen("Update installed", 100);
  delay(1500);
  ESP.restart();
  return true;
}

// Called every loop: confirms a freshly installed firmware once it has run fine for 20 s, and runs the auto-updater.
void otaTick() {
#ifdef OTA_TEST_CRASH
  if (!otaValidated && millis() > 6000) abort();   // test build: simulates a firmware that crashes after an update
#endif
  if (!otaValidated && millis() > 20000) {
    esp_ota_mark_app_valid_cancel_rollback();
    otaValidated = true;
    say("EVT ota=validated");
  }
  if (autoUpdate && !reqOta.length() && WiFi.status() == WL_CONNECTED && modeStr.startsWith("anim")) {
    uint32_t now = millis();
    if ((lastOtaCheck == 0 && now > 90000) || (lastOtaCheck != 0 && now - lastOtaCheck > 6UL * 3600UL * 1000UL)) {
      lastOtaCheck = now ? now : 1;
      reqOta = "firmware/manifest.json";
      reqOtaApply = true;
    }
  }
}

// ---------- sleep screen ----------
void markActivity() { lastActivity = millis(); if (sleeping) wakeReq = true; }   // any touch / real command / connection

// Two closed sleepy eyes, a nose bubble that grows with each breath and finally pops, and floating z z Z.
// (Ported from sleeping_eyes_bubble.ino.) Shown after `sleepAfterSec` seconds without interaction, until a touch or command.
static const int SL_EYE_L_X = 34, SL_EYE_R_X = 94, SL_EYE_Y = 15, SL_EYE_HALF_W = 15, SL_EYE_DEPTH = 7;
static const int SL_NOSE_L_X = 59, SL_NOSE_R_X = 68, SL_NOSE_Y = 34;
static const uint16_t SL_FRAME_MS = 33, SL_BREATH_MS = 3000, SL_POP_MS = 400, SL_REST_MS = 1200, SL_ZZZ_PERIOD_MS = 5000;
static const uint8_t SL_BREATHS_BEFORE_POP = 4;
static const int SL_MIN_R = 2, SL_FIRST_PEAK_R = 6, SL_PEAK_STEP = 2;

static void slClosedEye(int cx, int cy) {
  for (int dx = -SL_EYE_HALF_W; dx <= SL_EYE_HALF_W; dx++) {
    float t = (float)dx / SL_EYE_HALF_W;
    int y = cy + (int)roundf(SL_EYE_DEPTH * (1.0f - t * t));
    display.drawPixel(cx + dx, y, SSD1306_WHITE);
    display.drawPixel(cx + dx, y + 1, SSD1306_WHITE);
  }
}
static void slNose(int lift) {
  int y = SL_NOSE_Y + lift;
  display.fillRect(SL_NOSE_L_X - 1, y, 3, 2, SSD1306_WHITE);
  display.fillRect(SL_NOSE_R_X - 1, y, 3, 2, SSD1306_WHITE);
}
static void slBubbleCenter(int r, int lift, int &cx, int &cy) {
  cx = SL_NOSE_R_X + r / 2;
  cy = SL_NOSE_Y + lift + (r * 7) / 8;
}
static void slBubble(int cx, int cy, int r) {
  if (r <= 2) { display.fillCircle(cx, cy, r, SSD1306_WHITE); return; }
  display.drawCircle(cx, cy, r, SSD1306_WHITE);
  if (r >= 5) {                                   // little shine, upper left inside the bubble
    for (int a = 200; a <= 250; a += 6) {
      float rad = a * PI / 180.0f;
      display.drawPixel(cx + (int)roundf((r - 3) * cosf(rad)), cy + (int)roundf((r - 3) * sinf(rad)), SSD1306_WHITE);
    }
  }
}
static void slPop(int cx, int cy, int r, float p) {   // burst of short lines + droplets, p: 0 -> 1
  int inner = r + (int)(p * 7), len = 5 - (int)(p * 4);
  for (int i = 0; i < 8; i++) {
    float a = i * (TWO_PI / 8.0f) + 0.2f, co = cosf(a), si = sinf(a);
    display.drawLine(cx + (int)(inner * co), cy + (int)(inner * si), cx + (int)((inner + len) * co), cy + (int)((inner + len) * si), SSD1306_WHITE);
    if (i % 2 == 0 && p > 0.3f) display.drawPixel(cx + (int)((inner + len + 3) * co), cy + (int)((inner + len + 3) * si), SSD1306_WHITE);
  }
}
static void slZ(int x, int y, int w) {
  display.drawFastHLine(x, y, w, SSD1306_WHITE);
  display.drawLine(x + w - 1, y, x, y + w - 1, SSD1306_WHITE);
  display.drawFastHLine(x, y + w - 1, w, SSD1306_WHITE);
  if (w >= 8) {
    display.drawFastHLine(x, y + 1, w, SSD1306_WHITE);
    display.drawLine(x + w - 2, y, x - 1, y + w - 1, SSD1306_WHITE);
    display.drawFastHLine(x, y + w - 2, w, SSD1306_WHITE);
  }
}
static void slZzz(uint32_t now) {                 // z, then Z, then Z: each appears in turn and drifts up
  uint32_t t = now % SL_ZZZ_PERIOD_MS;
  if (t > SL_ZZZ_PERIOD_MS - 700) return;
  const int xs[3] = {97, 105, 114}, ys[3] = {54, 40, 26}, ws[3] = {5, 8, 11};
  const uint32_t start[3] = {0, 900, 1800};
  for (int i = 0; i < 3; i++) {
    if (t < start[i]) continue;
    int drift = (t - start[i]) / 300;
    if (drift > 4) drift = 4;
    slZ(xs[i], ys[i] - drift, ws[i]);
  }
}

// Draws one frame of the sleep animation. `st` = state machine (0 bubble, 1 pop, 2 rest) kept by the caller.
static void slFrame(int &st, uint32_t &stateStart, int &popCX, int &popCY, int &popR) {
  uint32_t now = millis(), elapsed = now - stateStart;
  int lift = 0, bubbleR = 0;
  float popP = -1.0f;
  if (st == 0) {
    uint32_t breath = elapsed / SL_BREATH_MS;
    float phase = (elapsed % SL_BREATH_MS) / (float)SL_BREATH_MS;
    if (breath >= SL_BREATHS_BEFORE_POP - 1 && phase >= 0.5f) {      // peak of the last breath -> pop
      popR = SL_FIRST_PEAK_R + SL_PEAK_STEP * (SL_BREATHS_BEFORE_POP - 1);
      slBubbleCenter(popR, 1, popCX, popCY);
      st = 1; stateStart = now; popP = 0.0f;
    } else {
      float peak = SL_FIRST_PEAK_R + SL_PEAK_STEP * (float)breath;
      float k = (1.0f - cosf(TWO_PI * phase)) * 0.5f;
      bubbleR = (int)roundf(SL_MIN_R + (peak - SL_MIN_R) * k);
      lift = (phase > 0.25f && phase < 0.75f) ? 1 : 0;
    }
  } else if (st == 1) {
    if (elapsed >= SL_POP_MS) { st = 2; stateStart = now; }
    else { popP = elapsed / (float)SL_POP_MS; lift = 1; }
  } else if (elapsed >= SL_REST_MS) { st = 0; stateStart = now; }

  display.clearDisplay();
  slClosedEye(SL_EYE_L_X, SL_EYE_Y + lift);
  slClosedEye(SL_EYE_R_X, SL_EYE_Y + lift);
  slNose(lift);
  if (bubbleR > 0) { int cx, cy; slBubbleCenter(bubbleR, lift, cx, cy); slBubble(cx, cy, bubbleR); }
  if (popP >= 0.0f) slPop(popCX, popCY, popR, popP);
  slZzz(now);
  display.display();
}

// Nap (on battery, after `rest` minutes asleep): the cheapest picture that still shows the robot is on.
// Two thin closed eyes and one small "z" that climbs a step every 2 s, at the lowest contrast. One screen update
// per 2 s instead of 15-30 a second, so the CPU and the I2C bus are idle almost all the time.
#define NAP_STEP_MS 2000
static void napFrame(uint32_t n) {
  display.clearDisplay();
  for (int dx = -SL_EYE_HALF_W; dx <= SL_EYE_HALF_W; dx += 1) {   // 1-pixel lids (the normal ones are 2 px)
    float t = (float)dx / SL_EYE_HALF_W;
    int y = SL_EYE_Y + 6 + (int)roundf(SL_EYE_DEPTH * (1.0f - t * t));
    display.drawPixel(SL_EYE_L_X + dx, y, SSD1306_WHITE);
    display.drawPixel(SL_EYE_R_X + dx, y, SSD1306_WHITE);
  }
  int s = n % 4;                                     // z climbs 3 steps, then a blank step
  if (s < 3) slZ(104 + s * 5, 40 - s * 10, 5 + s);
  batOverlay(107, 0);
  display.display();
}

void runSleepScreen() {
  sleeping = true;
  wakeReq = false;
  batLoadChanged();   // battery.ino: less work now, the voltage springs back a little (not a charger)
  modeStr = "sleep";
  say("EVT mode=sleep");
  int st = 0, popCX = 0, popCY = 0, popR = 0;
  uint32_t stateStart = millis(), asleepAt = millis(), napAt = 0, napN = 0, napSince = 0;
  while (true) {
    uint32_t t0 = millis();
    service();
    touchUpdate();
    evPress = evTap = evHold = evLong = false;       // while asleep a touch only wakes the robot
    if (wakeReq || pendingRequest()) break;
    if (restDue(millis() - asleepAt)) {               // nap: dim, one frame per 2 s (a touch / message wakes it)
      if (!resting) { napEnter(); napAt = 0; napSince = millis(); }
      if (deepDue(millis() - napSince)) deepSleepNow();   // power.ino: long nap -> chip off (does not return)
      if (!napAt || millis() - napAt >= NAP_STEP_MS) { napAt = millis() ? millis() : 1; napFrame(napN++); }
      delay(100);
      continue;
    }
    slFrame(st, stateStart, popCX, popCY, popR);
    uint32_t frame = onUsb() ? SL_FRAME_MS : SL_FRAME_MS * 2;   // 15 fps on battery: looks the same, half the work
    long wait = (long)frame - (long)(millis() - t0);
    if (wait > 0) delay(wait);
  }
  if (resting) napLeave();
  batLoadChanged();
  sleeping = false;
  wakeReq = false;
  wakeAt = millis();
  evPress = evTap = evHold = evLong = false;
  modeStr = "anim";
  say("EVT mode=awake");
}

// Falls asleep after `sleepAfterSec` of no interaction, but only while showing the eyes / animations
// (not during games, the menu, clock/weather or updates). At night it gets sleepy sooner.
#define NIGHT_SLEEP_SEC 10
void idleTick() {
  if (sleepAfterSec <= 0 || sleeping || reqSleep) return;
  if (!modeStr.startsWith("anim")) return;
  if (pendingRequest()) return;
  uint32_t after = (nightNow && sleepAfterSec > NIGHT_SLEEP_SEC) ? NIGHT_SLEEP_SEC : sleepAfterSec;
  if (millis() - lastActivity > after * 1000UL) reqSleep = true;
}

// ---------- animation playback ----------
bool decodeFrame(ByteSrc &s) {
  int n = 0;
  while (n < FRAME_BYTES) {
    int b = s.next();
    if (b < 0) return false;
    if (b == 0) {
      int run = s.next();
      if (run < 0) return false;
      while (run-- && n < FRAME_BYTES) curFrame[n++] = 0;
    } else curFrame[n++] = (uint8_t)b;
  }
  for (int i = 0; i < FRAME_BYTES; i++) prevFrame[i] ^= curFrame[i];
  return true;
}

// Downloads a cloud animation into RAM and plays it at least minLoops times and at least minMs long, then frees it.
// Returns false only when interrupted (a touch / command took over); true when it finished or could not be played.
bool playAnim(const String &name, int minLoops, uint32_t minMs) {
  modeStr = "anim:" + name;
  playingName = name;
  size_t len;
  loadingWhat = "";                // the screen never shows file names
  loadingFrame();
  dlAnimate = true;
  uint8_t *data = download(String(BASE_URL) + "anims/" + name + ".anim", len);
  dlAnimate = false;
  if (!data) { sadScreen("Oops!", "couldn't load that"); waitService(1500); return true; }
  if (len < 8 || memcmp(data, "ANIM", 4) != 0) { free(data); sadScreen("Oops!", "that one is broken"); waitService(1500); return true; }
  ByteSrc src;
  src.mem = data; src.len = len;
  uint16_t frames = data[4] | (data[5] << 8);
  uint16_t delayMs = data[6] | (data[7] << 8);
  say("EVT playing=" + name + " frames=" + String(frames) + " src=cloud");

  uint32_t start = millis();
  int done = 0;
  while (done < minLoops || millis() - start < minMs) {
    memset(prevFrame, 0, FRAME_BYTES);
    src.rewind();
    uint16_t f = 0;
    for (; f < frames; f++) {
      uint32_t t0 = millis();
      if (!decodeFrame(src)) break;
      display.clearDisplay();
      display.drawBitmap(0, 0, prevFrame, SCREEN_W, SCREEN_H, SSD1306_WHITE);
      display.display();
      if (interrupted()) { free(data); return false; }
      long wait = (long)delayMs - (long)(millis() - t0);
      if (wait > 0) delay(wait);
    }
    if (f == 0) break;             // damaged file: nothing to show
    done++;
  }
  free(data);
  return true;
}

// ---------- games ----------
bool gameQuit() {
  service();
  touchUpdate();
  evHold = false;                 // a normal hold must not quit mid-game
  if (take(evLong)) return true;  // only a long hold (2 s) does
  return reqExit || pendingRequest();
}

// Game-over screen. Returns true to play again, false to leave the game.
bool gameOver(const char *title, uint32_t score, uint32_t best, bool isNewBest) {
  say("EVT game_over score=" + String(score) + " best=" + String(best));
  if (isNewBest && score > 0) {                     // celebrate: the screen flashes
    drawGameOver(title, score, best, true, 0);
    for (int i = 0; i < 3; i++) { display.invertDisplay(true); delay(90); display.invertDisplay(false); delay(90); }
  }
  service(); touchUpdate();                         // taps made during the flash must not count as "again"
  uint32_t t0 = millis();                           // the 0.6 s "ignore input" window starts once the screen is up
  evPress = evTap = evHold = evLong = false;
  uint32_t lastDraw = 0;
  while (true) {
    service(); touchUpdate();
    if (reqExit || pendingRequest()) return false;
    evLong = false;
    if (millis() - t0 > 600 && take(evHold)) return false;   // hold = back to eyes
    if (millis() - t0 > 600) { if (take(evTap)) { evPress = false; return true; } }
    else { evTap = false; evHold = false; }
    if (millis() - lastDraw > 60) { lastDraw = millis(); drawGameOver(title, score, best, isNewBest && score > 0, millis() - t0); }
    delay(20);
  }
}

void gameFlappy() {
  const int GAP = 26, PW = 12, SPACING = 54, BX = 24;
  uint32_t best = prefs.getUInt("bestF", 0);
  bool again = true;
  while (again) {
    float by = 28, vy = 0;
    int px[3], gy[3];
    bool passed[3];
    for (int i = 0; i < 3; i++) { px[i] = 140 + i * SPACING; gy[i] = random(8, SCREEN_H - GAP - 8); passed[i] = false; }
    uint32_t score = 0;
    if (!gameStartScreen("FLAPPY", IC_FLAPPY)) return;
    evTap = false;
    vy = -3.0;
    bool dead = false;
    while (!dead) {
      uint32_t t0 = millis();
      if (gameQuit()) return;
      if (take(evPress)) vy = -3.0;
      evTap = false;
      vy += 0.30; by += vy;
      if (by < 0 || by + 7 > SCREEN_H) dead = true;
      for (int i = 0; i < 3; i++) {
        px[i] -= 2;
        if (px[i] < -PW) { px[i] += 3 * SPACING; gy[i] = random(8, SCREEN_H - GAP - 8); passed[i] = false; }
        if (!passed[i] && px[i] + PW < BX) { passed[i] = true; score++; }
        if (BX + 7 > px[i] && BX < px[i] + PW && (by < gy[i] || by + 7 > gy[i] + GAP)) dead = true;
      }
      display.clearDisplay();
      for (int i = 0; i < 3; i++) {
        display.fillRect(px[i], 0, PW, gy[i], SSD1306_WHITE);
        display.fillRect(px[i] - 1, gy[i] - 3, PW + 2, 3, SSD1306_WHITE);
        display.fillRect(px[i], gy[i] + GAP, PW, SCREEN_H, SSD1306_WHITE);
        display.fillRect(px[i] - 1, gy[i] + GAP, PW + 2, 3, SSD1306_WHITE);
      }
      display.fillCircle(BX + 3, (int)by + 3, 4, SSD1306_WHITE);
      display.fillCircle(BX + 5, (int)by + 2, 1, SSD1306_BLACK);
      display.setTextSize(1);
      display.setTextColor(SSD1306_WHITE, SSD1306_BLACK);
      display.setCursor(56, 0);
      display.print(score);
      display.display();
      long wait = 33 - (long)(millis() - t0);
      if (wait > 0) delay(wait);
    }
    bool nb = score > best;
    if (nb) { best = score; prefs.putUInt("bestF", best); }
    again = gameOver("FLAPPY - GAME OVER", score, best, nb);
  }
}

void gameDino() {
  const int GND = 58, DX = 10, DW = 10, DH = 12;
  uint32_t best = prefs.getUInt("bestD", 0);
  bool again = true;
  while (again) {
    float h = 0, v = 0;
    struct Ob { float x; int w, hgt; } ob[2];
    ob[0] = {140, 6, 12};
    ob[1] = {140 + 80, 8, 10};
    float speed = 3.0;
    uint32_t frame = 0, score = 0;
    if (!gameStartScreen("DINO RUN", IC_DINO)) return;
    evTap = false;
    bool dead = false;
    while (!dead) {
      uint32_t t0 = millis();
      if (gameQuit()) return;
      if (take(evPress) && h <= 0.5) v = 7.8;
      evTap = false;
      if (h > 0 || v > 0) { h += v; v -= 0.8; if (h <= 0) { h = 0; v = 0; } }
      frame++;
      score = frame / 5;
      speed = 3.0 + score / 120.0;
      if (speed > 7) speed = 7;
      for (int i = 0; i < 2; i++) {
        ob[i].x -= speed;
        if (ob[i].x < -ob[i].w) {
          int other = 1 - i;
          ob[i].x = max(140.0f, ob[other].x + 70 + random(0, 60) + speed * 8);
          ob[i].w = random(4, 9);
          ob[i].hgt = random(8, 15);
        }
        // collision (slightly forgiving)
        if (DX + DW - 2 > ob[i].x + 1 && DX + 2 < ob[i].x + ob[i].w - 1 && h < ob[i].hgt - 2) dead = true;
      }
      display.clearDisplay();
      display.drawLine(0, GND, SCREEN_W - 1, GND, SSD1306_WHITE);
      for (int x = (frame * (int)speed) % 16; x < SCREEN_W; x += 16) display.drawPixel(SCREEN_W - 1 - x, GND + 3, SSD1306_WHITE);
      int top = GND - DH - (int)h;
      display.fillRect(DX, top + 3, DW, DH - 3, SSD1306_WHITE);          // body
      display.fillRect(DX + 3, top, DW - 3, 6, SSD1306_WHITE);           // head
      display.drawPixel(DX + 7, top + 1, SSD1306_BLACK);                 // eye
      if (h == 0) {                                                      // legs animate
        if ((frame / 3) % 2) display.fillRect(DX + 1, GND - 2, 2, 2, SSD1306_BLACK);
        else display.fillRect(DX + 6, GND - 2, 2, 2, SSD1306_BLACK);
      }
      for (int i = 0; i < 2; i++) {
        int ox = (int)ob[i].x;
        display.fillRect(ox, GND - ob[i].hgt, ob[i].w, ob[i].hgt, SSD1306_WHITE);
        display.fillRect(ox - 2, GND - ob[i].hgt + 3, 2, 3, SSD1306_WHITE);
        display.fillRect(ox + ob[i].w, GND - ob[i].hgt + 5, 2, 3, SSD1306_WHITE);
      }
      display.setTextSize(1);
      display.setTextColor(SSD1306_WHITE, SSD1306_BLACK);
      display.setCursor(95, 0);
      display.print(score);
      display.display();
      long wait = 33 - (long)(millis() - t0);
      if (wait > 0) delay(wait);
    }
    bool nb = score > best;
    if (nb) { best = score; prefs.putUInt("bestD", best); }
    again = gameOver("DINO - GAME OVER", score, best, nb);
  }
}

// ---------- cloud games (EyeScript) ----------
int findCloudGame(const String &id) {
  for (int i = 0; i < cloudGameCount; i++) if (cloudGames[i].id == id) return i;
  return -1;
}

// "GAMES flappy:Flappy:board,dino:Dino run:board,stack:Stack:cloud"  (cloud = downloaded when played, needs Wi-Fi)
String gamesLine() {
  String s = "GAMES flappy:Flappy:board,dino:Dino run:board";
  for (int i = 0; i < cloudGameCount; i++) s += "," + cloudGames[i].id + ":" + cloudGames[i].title + ":cloud";
  return s;
}

bool safeGameFile(const String &f) {
  if (f.length() < 5 || f.length() > 40 || f.indexOf("..") >= 0 || !f.endsWith(".eyg")) return false;
  for (size_t i = 0; i < f.length(); i++) { char ch = f[i]; if (!(isAlphaNumeric(ch) || ch == '-' || ch == '_' || ch == '.')) return false; }
  return true;
}

// Checks one catalog entry and stores it as cloudGames[n]. Entries this firmware cannot run (newer format / needs
// newer firmware) or that look wrong are refused.
bool addCloudGame(int n, const String &id, const String &title, const String &file, const String &sha, uint32_t size) {
  String low = id; low.toLowerCase();
  if (n >= MAX_CLOUD_GAMES) return false;
  if (!validAnimName(id) || id != low || id.length() > 12 || id == "flappy" || id == "dino") return false;
  if (!title.length() || title.length() > ES_TITLE_LEN || title.indexOf(',') >= 0 || title.indexOf(':') >= 0 || title.indexOf('|') >= 0) return false;
  if (sha.length() != 64 || size < ES_HEADER_SIZE + 4 || size > ES_MAX_FILE || !safeGameFile(file)) return false;
  cloudGames[n].id = id; cloudGames[n].title = title; cloudGames[n].file = file;
  cloudGames[n].sha = sha; cloudGames[n].size = size;
  return true;
}

// cache line per game: id|title|file|size|sha256
String gamesCacheText() {
  String s;
  for (int i = 0; i < cloudGameCount; i++) {
    if (i) s += '\n';
    s += cloudGames[i].id + "|" + cloudGames[i].title + "|" + cloudGames[i].file + "|" + String(cloudGames[i].size) + "|" + cloudGames[i].sha;
  }
  return s;
}

void loadCachedLists() {
  nameCount = parseAnimList(prefs.getString("c_anims", ""));
  String g = prefs.getString("c_games", "");
  int n = 0, start = 0;
  while (start < (int)g.length()) {
    int end = g.indexOf('\n', start);
    if (end < 0) end = g.length();
    String f[5];
    int p = start;
    for (int k = 0; k < 5; k++) {
      int q = (k < 4) ? g.indexOf('|', p) : end;
      if (q < 0 || q > end) { q = end; }
      f[k] = g.substring(p, q);
      p = q + 1;
    }
    if (addCloudGame(n, f[0], f[1], f[2], f[4], (uint32_t)f[3].toInt())) n++;
    start = end + 1;
  }
  cloudGameCount = n;
  Serial.printf("cached lists: %d animations, %d cloud games\n", nameCount, cloudGameCount);
}

bool loadGames() {
  size_t len = 0;
  uint8_t *buf = download(String(BASE_URL) + "games/index.json", len);
  if (!buf) { say("EVT games=fail"); return false; }
  JsonDocument doc;
  DeserializationError err = deserializeJson(doc, (const char *)buf, len);
  free(buf);
  if (err) { say("EVT games=bad"); return false; }
  int n = 0;
  for (JsonObject g : doc["games"].as<JsonArray>()) {
    String fw = g["fw"] | "0.0.0";
    int fmt = g["format"] | 0;
    if (fmt != ES_FORMAT_VERSION || cmpVersion(fw, FW_VERSION) > 0) continue;
    if (addCloudGame(n, g["id"] | "", g["title"] | "", g["file"] | "", g["sha256"] | "", g["size"] | 0)) n++;
  }
  cloudGameCount = n;
  cachePut("c_games", gamesCacheText());
  say("EVT games=" + String(n));
  return true;
}

bool sha256Matches(const uint8_t *p, size_t n, const String &hex) {
  uint8_t got[32], want[32];
  mbedtls_sha256_context c;
  mbedtls_sha256_init(&c);
  mbedtls_sha256_starts(&c, 0);
  mbedtls_sha256_update(&c, p, n);
  mbedtls_sha256_finish(&c, got);
  mbedtls_sha256_free(&c);
  return fromHex(hex, want, 32) == 32 && memcmp(got, want, 32) == 0;
}

void sendShot(const char *prefix) {   // the 1024-byte screen buffer as hex (tests compare it with the PC renderer)
  static const char hx[] = "0123456789abcdef";
  const uint8_t *b = display.getBuffer();
  String s;
  s.reserve(2048 + 16);
  s = prefix;
  for (int i = 0; i < FRAME_BYTES; i++) { s += hx[b[i] >> 4]; s += hx[b[i] & 15]; }
  say(s);
}

// Drawing for games. Every value is clamped first so a game cannot overflow the 16-bit graphics code.
// Must match Screen / VM.native in tools/eyescript.py pixel for pixel.
static inline int16_t esCl(int32_t v, int32_t lo = -1000, int32_t hi = 1000) { return (int16_t)(v < lo ? lo : (v > hi ? hi : v)); }
static inline uint16_t esColor(int32_t c) { return c == 0 ? SSD1306_BLACK : (c == 2 ? SSD1306_INVERSE : SSD1306_WHITE); }
static void esText(int16_t x, int16_t y, const char *s, size_t n, uint8_t size) {
  for (size_t i = 0; i < n; i++, x += 6 * size) display.drawChar(x, y, (unsigned char)s[i], SSD1306_WHITE, SSD1306_WHITE, size);
}

int32_t esHostNative(EsVm &vm, uint8_t id, const int32_t *a) {
  switch (id) {
    case N_CLS: display.clearDisplay(); break;
    case N_PIXEL: display.drawPixel(esCl(a[0]), esCl(a[1]), esColor(a[2])); break;
    case N_LINE: display.drawLine(esCl(a[0]), esCl(a[1]), esCl(a[2]), esCl(a[3]), esColor(a[4])); break;
    case N_RECT: case N_FRECT: {
      int16_t w = esCl(a[2], 0), h = esCl(a[3], 0);
      if (w > 0 && h > 0) {
        if (id == N_RECT) display.drawRect(esCl(a[0]), esCl(a[1]), w, h, esColor(a[4]));
        else display.fillRect(esCl(a[0]), esCl(a[1]), w, h, esColor(a[4]));
      }
      break;
    }
    case N_CIRCLE: case N_FCIRCLE: {
      int16_t r = esCl(a[2], -1, 200);
      if (r >= 0) {
        if (id == N_CIRCLE) display.drawCircle(esCl(a[0]), esCl(a[1]), r, esColor(a[3]));
        else display.fillCircle(esCl(a[0]), esCl(a[1]), r, esColor(a[3]));
      }
      break;
    }
    case N_TRI: {
      int16_t p[6];
      for (int i = 0; i < 6; i++) p[i] = esCl(a[i]);
      uint16_t c = esColor(a[6]);
      display.drawLine(p[0], p[1], p[2], p[3], c);
      display.drawLine(p[2], p[3], p[4], p[5], c);
      display.drawLine(p[4], p[5], p[0], p[1], c);
      break;
    }
    case N_FTRI: display.fillTriangle(esCl(a[0]), esCl(a[1]), esCl(a[2]), esCl(a[3]), esCl(a[4]), esCl(a[5]), esColor(a[6])); break;
    case N_TEXT:
      if (a[2] >= 0 && a[2] < vm.nstrings) esText(esCl(a[0]), esCl(a[1]), (const char *)vm.strings[a[2]].p, vm.strings[a[2]].a, esCl(a[3], 1, 4));
      break;
    case N_NUM: {
      char b[16];
      int n = snprintf(b, sizeof b, "%ld", (long)a[2]);
      esText(esCl(a[0]), esCl(a[1]), b, n, esCl(a[3], 1, 4));
      break;
    }
    case N_CTEXT:
      if (a[1] >= 0 && a[1] < vm.nstrings) {
        int sz = esCl(a[2], 1, 4), n = vm.strings[a[1]].a;
        esText((int16_t)((SCREEN_W - n * 6 * sz) / 2), esCl(a[0]), (const char *)vm.strings[a[1]].p, n, sz);
      }
      break;
    case N_DRAW:
      if (a[2] >= 0 && a[2] < vm.nsprites) {
        const EsBlob &s = vm.sprites[a[2]];
        int16_t x = esCl(a[0]), y = esCl(a[1]);
        uint16_t c = esColor(a[3]);
        int bw = (s.a + 7) / 8;
        for (int j = 0; j < s.b; j++)
          for (int i = 0; i < s.a; i++)
            if (s.p[j * bw + i / 8] & (0x80 >> (i & 7))) display.drawPixel(x + i, y + j, c);
      }
      break;
    case N_GETPX: return (a[0] >= 0 && a[0] < SCREEN_W && a[1] >= 0 && a[1] < SCREEN_H && display.getPixel(a[0], a[1])) ? 1 : 0;
    case N_TAP: return gHost.tap ? 1 : 0;
    case N_DOWN: return gHost.down ? 1 : 0;
    case N_MS: return (int32_t)(millis() - gHost.t0);
    case N_BEST: return (int32_t)gHost.best;
    case N_PRINT: {   // snprintf: the core's String(long) prints INT32_MIN wrongly
      char b[24];
      snprintf(b, sizeof b, "EVT print=%ld", (long)a[0]);
      say(b);
      break;
    }
  }
  return 0;
}

String gameBestKey(const String &id) {   // NVS keys are max 15 chars: use a hash of the game id
  char k[12];
  snprintf(k, sizeof k, "gb%08lx", (unsigned long)esCrc32((const uint8_t *)id.c_str(), id.length()));
  return String(k);
}

void gameErrorScreen(EsVm &vm, uint8_t err, const char *where) {
  say("EVT game_error=" + String(esErrName(err)) + " pc=" + String(vm.errPc) + " in=" + where);
  showLines("Game error", esErrName(err), (String("in ") + where + " at " + String(vm.errPc)).c_str(), "back to eyes...");
  waitService(2500);
}

// Plays a loaded game until the player quits (long hold) or a command takes over.
void playScript(EsVm &vm, const String &id) {
  String key = gameBestKey(id);
  uint32_t best = prefs.getUInt(key.c_str(), 0);
  gHost.best = best;
  vm.rng = esp_random() | 1;
  uint32_t frameMs = 1000 / vm.fps;
  String upper = String(vm.title);
  upper.toUpperCase();
  bool again = true;
  while (again) {
    if (!gameStartScreen(vm.title, IC_CLOUDGAME)) return;
    evTap = false;
    gHost.t0 = millis();
    gHost.tap = gHost.down = false;
    display.clearDisplay();
    EsStatus st = esStart(vm);
    if (st == ES_ERROR) { gameErrorScreen(vm, vm.err, "init"); return; }
    while (st == ES_DONE) {
      uint32_t t0 = millis();
      if (gameQuit()) return;
      gHost.tap = take(evPress);
      gHost.down = tDown;
      evTap = false;
      st = esUpdate(vm);
      display.display();
      if (st == ES_ERROR) { gameErrorScreen(vm, vm.err, "update"); return; }
      long wait = (long)frameMs - (long)(millis() - t0);
      if (wait > 0) delay(wait);
    }
    uint32_t score = vm.score < 0 ? 0 : (uint32_t)vm.score;
    bool nb = score > best;
    if (nb) { best = score; prefs.putUInt(key.c_str(), best); gHost.best = best; }
    String head = upper.length() <= 9 ? upper + " - GAME OVER" : String("GAME OVER");
    again = gameOver(head.c_str(), score, best, nb);
  }
}

// Downloads the game into RAM, checks it, plays it and frees it again ("play and forget").
void runCloudGame(int i) {
  if (i < 0 || i >= cloudGameCount) return;
  CloudGame g = cloudGames[i];   // copy: a RELOAD during play may rewrite the list
  modeStr = "game:" + g.id;
  say("EVT mode=" + modeStr);
  if (WiFi.status() != WL_CONNECTED) {
    sadScreen("No WiFi :(", "this game lives online");
    waitService(2500);
    return;
  }
  loadingWhat = g.title;
  loadingFrame();
  dlAnimate = true;
  size_t len = 0;
  uint8_t *buf = download(String(BASE_URL) + "games/" + g.file, len);
  dlAnimate = false;
  if (!buf) { say("ERR game download failed"); sadScreen("Oops!", "couldn't download it"); waitService(2000); return; }
  if (len != g.size || !sha256Matches(buf, len, g.sha)) {
    free(buf);
    say("ERR game file damaged (size/hash)");
    sadScreen("Oops!", "game file is damaged");
    waitService(2000);
    return;
  }
  EsVm vm;
  uint8_t rc = esLoad(vm, buf, len);
  if (rc != ES_OK) { gameErrorScreen(vm, rc, "load"); free(buf); return; }
  say("EVT game=loaded id=" + g.id + " bytes=" + String((unsigned)len) + " heap=" + String(ESP.getFreeHeap()));
  playScript(vm, g.id);
  esFree(vm);
  free(buf);
  say("EVT game=closed id=" + g.id);
}

// Serial-only developer/test commands: SCRIPT BEGIN <size> | SCRIPT DATA <hex> | SCRIPT RUN <frames> <tapEvery>
void scriptCommand(String arg, bool fromBle) {
  if (fromBle) { say("ERR SCRIPT works over the USB cable only"); return; }
  int sp = arg.indexOf(' ');
  String sub = sp < 0 ? arg : arg.substring(0, sp), rest = sp < 0 ? "" : arg.substring(sp + 1);
  sub.toUpperCase();
  rest.trim();
  if (sub == "BEGIN") {
    long n = rest.toInt();
    if (n < ES_HEADER_SIZE + 4 || n > ES_MAX_FILE) { say("ERR size"); return; }
    free(scriptBuf);
    scriptBuf = (uint8_t *)malloc(n);
    if (!scriptBuf) { scriptSize = 0; say("ERR no memory"); return; }
    scriptSize = n; scriptGot = 0;
    say("OK script begin " + String(n));
  } else if (sub == "DATA") {
    if (!scriptBuf) { say("ERR no SCRIPT BEGIN"); return; }
    size_t k = rest.length() / 2;
    if (rest.length() % 2 || scriptGot + k > scriptSize) { say("ERR data"); return; }
    if (fromHex(rest, scriptBuf + scriptGot, k) != k) { say("ERR hex"); return; }
    scriptGot += k;
    say("OK script " + String((unsigned)scriptGot));
  } else if (sub == "RUN") {
    if (!scriptBuf || scriptGot != scriptSize) { say("ERR script incomplete"); return; }
    int frames = 0, tap = 0;
    sscanf(rest.c_str(), "%d %d", &frames, &tap);
    scriptTestFrames = constrain(frames, 0, 100000);
    scriptTestTap = constrain(tap, 0, 100000);
    reqScriptTest = true;
    say("OK script run");
  } else say("ERR use: SCRIPT BEGIN <size> | DATA <hex> | RUN <frames> <tapEvery>");
}

// Runs the uploaded script headless with scripted taps, then reports the result and the final screen.
void runScriptTest() {
  EsVm vm;
  modeStr = "game:test";
  uint8_t rc = esLoad(vm, scriptBuf, scriptSize);
  if (rc != ES_OK) {
    say("EVT script=end status=load frames=0 score=0 err=" + String(rc) + " pc=" + String(vm.errPc));
    modeStr = "anim";
    return;
  }
  gHost.best = 0; gHost.t0 = millis(); gHost.tap = gHost.down = false;
  display.clearDisplay();
  EsStatus st = esStart(vm);
  int f = 0;
  while (st == ES_DONE && f < scriptTestFrames) {
    bool t = scriptTestTap > 0 && f % scriptTestTap == 0;
    gHost.tap = gHost.down = t;
    st = esUpdate(vm);
    f++;
    yield();
  }
  const char *sn = st == ES_DONE ? "done" : (st == ES_GAMEOVER ? "gameover" : "error");
  char b[96];
  snprintf(b, sizeof b, "EVT script=end status=%s frames=%d score=%ld err=%u pc=%u", sn, f, (long)vm.score, vm.err, vm.errPc);
  say(b);
  sendShot("SCRIPTSHOT ");
  display.display();
  esFree(vm);
  modeStr = "anim";
}

void runGame(int g) {
  lastGame = g;
  inGame = true;
  powerGameStart();
  if (g >= GAME_CLOUD_BASE) runCloudGame(g - GAME_CLOUD_BASE);
  else {
    modeStr = (g == 1) ? "game:flappy" : "game:dino";
    say("EVT mode=" + modeStr);
    if (g == 1) gameFlappy(); else gameDino();
  }
  inGame = false;
  powerGameEnd();
  petPlayed();
  evPress = evTap = evHold = evLong = false;
  reqExit = false;
  holdName = "";      // back to the eyes
  widgetMode = 0;
  modeStr = "anim";
}

// ---------- menu ----------
// Hold the sensor to open. A carousel with one big icon at a time: tap = next (slides in), hold = choose
// (a bar fills up while you hold). Closes itself after 8 s without a touch.
// Returns the chosen index, or -1 if it timed out or a command took over. Emits EVT menu= / menu_pick=.
int carouselStart = 0;   // the item shown first (set just before runCarousel, e.g. the current power mode)
int runCarousel(const char *title, const char *const *labels, const int *icons, const bool *wifi, int n) {
  int sel = constrain(carouselStart, 0, n - 1);
  carouselStart = 0;
  evPress = evTap = evHold = evLong = false;
  uint32_t opened = millis(), last = millis(), lastDraw = 0;
  while (millis() - last < 8000) {
    service();
    touchUpdate();
    evPress = false; evLong = false;
    if (pendingRequest()) return -1;
    if (take(evTap)) {
      sel = (sel + 1) % n;
      last = millis();
      say("EVT menu=" + String(sel));
      for (int off = 54; off > 0; off -= 18) drawCarousel(title, sel, n, labels, icons, wifi, off, 0);   // slide
    }
    if (take(evHold)) {
      say("EVT menu_pick=" + String(sel));
      display.invertDisplay(true); delay(90); display.invertDisplay(false);   // "click!"
      return sel;
    }
    if (tDown) last = millis();
    if (millis() - lastDraw >= 30) {
      lastDraw = millis();
      int press = 0;
      if (tDown && !holdFired) press = (int)((millis() - tDownAt) * 100 / HOLD_MS);
      else if (millis() - opened < 2500) press = -1;      // hint for the first moments
      drawCarousel(title, sel, n, labels, icons, wifi, 0, press);
    }
    delay(10);
  }
  return -1;
}

// Built-in games first (always work, no Wi-Fi), then the cloud games (downloaded when picked).
void runGamesMenu() {
  const char *labels[2 + MAX_CLOUD_GAMES + 1];
  int icons[2 + MAX_CLOUD_GAMES + 1];
  bool wifi[2 + MAX_CLOUD_GAMES + 1];
  int n = 0;
  labels[n] = "Flappy"; icons[n] = IC_FLAPPY; wifi[n++] = false;
  labels[n] = "Dino Run"; icons[n] = IC_DINO; wifi[n++] = false;
  for (int i = 0; i < cloudGameCount; i++) { labels[n] = cloudGames[i].title.c_str(); icons[n] = IC_CLOUDGAME; wifi[n++] = true; }
  labels[n] = "Back"; icons[n] = IC_BACK; wifi[n++] = false;
  modeStr = "menu:games";
  say("EVT mode=menu:games");
  int pick = runCarousel("GAMES", labels, icons, wifi, n);
  modeStr = "anim";
  if (pick == 0) reqGame = 1;
  else if (pick == 1) reqGame = 2;
  else if (pick >= 2 && pick < n - 1) reqGame = GAME_CLOUD_BASE + (pick - 2);
}

// Factory reset: forget everything (Wi-Fi, phones, Bluetooth bonds, link key, Claude PCs, pet, settings) and restart
// as a new robot: the setup screen with the app QR shows again. A new link key is made, so old phones lose access.
void factoryReset() {
  say("EVT reset=factory");
  display.clearDisplay();
  textCentered("Erasing...", 20, 1, W_);
  textCentered("see you soon!", 34, 1, W_);
  display.display();
  delay(400);                         // let the reply reach the phone
  cloudHalt();
  NimBLEDevice::deleteAllBonds();
  WiFi.disconnect(true, true);        // also the Wi-Fi driver's own saved network
  prefs.clear();
  prefs.end();
  delay(200);
  ESP.restart();
}

#define RESET_HOLD_MS 6000
// Info: 4 pages, a tap moves on: the QR code that opens the app, the link code for internet control, the details,
// factory reset (a real finger held 6 s; the remote HOLD command cannot do it). Closes after 10 s without a touch.
void showInfo() {
  String ip = WiFi.status() == WL_CONNECTED ? WiFi.localIP().toString() : String("no WiFi");
  int page = 0;
  uint32_t last = millis();
  evPress = evTap = evHold = evLong = false;
  modeStr = "info";
  while (millis() - last < 10000) {
    service();
    touchUpdate();
    evPress = evLong = false;
    bool hold = take(evHold);
    if (pendingRequest() || (hold && page != 3)) break;
    if (take(evTap)) {
      page = (page + 1) % 4;
      last = millis();
      static const char *const names[] = {"qr", "link", "details", "reset"};
      say(String("EVT info=") + names[page]);
      if (page == 1) makeLinkQr();
    }
    if (page == 3) {
      int pct = -1;
      if (tDown && holdFired) {       // past the normal hold: count towards the reset
        last = millis();
        pct = (int)((millis() - tDownAt) * 100 / RESET_HOLD_MS);
        if (pct >= 100) factoryReset();
      }
      resetScreen(pct);
    } else if (page == 2) infoScreen(FW_VERSION, bleName.c_str(), pairedCount(), ip.c_str());
    else if (page == 1) linkScreen(cloudState());
    else qrInfoScreen(FW_VERSION);
    delay(40);
  }
  modeStr = "anim";
}

void runMenu() {
  static const char *const labels[] = {"Eyes", "Clock & Weather", "Games", "Info", "Claude", "Power", "Pet", "Focus"};
  static const int icons[] = {IC_EYES, IC_CLOCK, IC_GAMES, IC_INFO, IC_CLAUDE, IC_POWER, IC_PET, IC_FOCUS};
  modeStr = "menu";
  say("EVT mode=menu");
  int sel = runCarousel("MENU", labels, icons, nullptr, 8);
  modeStr = "anim";   // timed out / a command took over: keep whatever was showing
  switch (sel) {
    case 0: holdName = ""; widgetMode = 0; runFaceMenu(); break;
    case 1: widgetMode = 1; break;          // a tap switches clock <-> weather
    case 2: runGamesMenu(); break;
    case 3: showInfo(); break;
    case 4: runClaude(); break;
    case 5: runPowerMenu(); break;
    case 6: runPet(); break;
    case 7: holdName = ""; widgetMode = 0; focusCommand("25"); break;   // holding "Focus" starts a 25 min round
  }
}

// "New phone! tap me": a touch allows the phone (remembered), a hold or 30 s without a touch refuses it.
void runPairScreen() {
  modeStr = "pair";
  say("EVT mode=pair");
  evPress = evTap = evHold = evLong = false;
  uint32_t t0 = millis();
  int result = 0;                    // 1 allowed, -1 refused, -2 phone went away
  while (!result) {
    service();
    touchUpdate();
    if (take(evTap)) result = 1;
    else if (take(evHold)) result = -1;
    else if (millis() - t0 > PAIR_WAIT_MS) result = -1;
    else if (!pairSim && (!bleConnected || pairConn != bleConnSeq)) result = -2;
    evPress = evLong = false;
    pairScreen(millis() - t0, PAIR_WAIT_MS, 0);
    delay(25);
  }
  if (result == 1 && !pairSim && pairConn != bleConnSeq) result = -2;   // the asking phone left just now
  if (result == 1) {
    addPhone(pairToken);
    bleAuthed = true;
    say("EVT pair=ok phones=" + String(phoneCount()));
    say("OK auth");
    display.invertDisplay(true); delay(90); display.invertDisplay(false);
  } else {
    say(result == -1 ? "EVT pair=refused" : "EVT pair=gone");
    if (result == -1) pairLockUntil = millis() + 10000;
  }
  pairToken = "";
  pairSim = false;
  wakeAt = millis();                 // the touch that answered does nothing else
  evPress = evTap = evHold = evLong = false;
  modeStr = "anim";
}

// HELLO without (or after a failed) encrypted pairing: a known token unlocks, a new one asks for a touch.
void helloFallback(const String &tok) {
  if (phoneKnown(tok)) { bleAuthed = true; say("OK auth"); }
  else if (pairToken.length() || reqPair) say("ERR busy: another phone is pairing");
  else if (millis() < pairLockUntil) say("ERR wait a few seconds");
  else { pairToken = tok; pairConn = bleConnSeq; if (secSim) pairSim = true; reqPair = true; say("EVT pair=wait"); }
}

// The Bluetooth pairing finished (r = 1 encrypted + authenticated, -1 failed).
void secFinish(int r) {
  secPending = false;
  if (r == 1) {
    bleSecure = true;
    bleAuthed = true;
    say(String("EVT secure=1 bonds=") + NimBLEDevice::getNumBonds());
    if (!secSim) { ancsHandle = secDoneHandle; ancsWant = true; }
    if (secFresh) say("EVT pair=ok phones=" + String(pairedCount()));
    if (helloLater.length()) { removePhone(helloLater); helloLater = ""; say("OK auth"); }
  } else {
    bleSecure = false;
    say("EVT secure=0");
    if (helloLater.length()) { String t = helloLater; helloLater = ""; helloFallback(t); }
  }
  secFresh = false;
  secSim = false;
}

// From service(): a phone that never answers the pairing request falls back to HELLO + touch.
void secTick() {
  if (secPending && !secAsk && !modeStr.equals("pair") && millis() - secStart > SEC_NO_ANSWER_MS) {
    secPending = false;
    if (helloLater.length()) { String t = helloLater; helloLater = ""; say("EVT secure=none"); helloFallback(t); }
    secSim = false;
  }
}

// "Same number on your phone? TAP ME = yes": numeric comparison for the encrypted pairing.
void runSecPairScreen() {
  uint32_t pin = secPin, seq = secAskSeq;
  uint16_t handle = secHandle;
  bool sim = secSim;
  modeStr = "pair";
  char b[40];
  snprintf(b, sizeof b, "EVT pair=confirm pin=%06lu", (unsigned long)pin);
  say(b);
  evPress = evTap = evHold = evLong = false;
  uint32_t t0 = millis();
  int result = 0;                    // 1 same number, -1 refused / no answer, -2 phone went away
  while (!result) {
    service();
    touchUpdate();
    if (take(evTap)) result = 1;
    else if (take(evHold)) result = -1;
    else if (millis() - t0 > SEC_CONFIRM_MS) result = -1;
    else if (!sim && (!bleConnected || seq != bleConnSeq)) result = -2;
    evPress = evLong = false;
    pairScreen(millis() - t0, SEC_CONFIRM_MS, pin);
    delay(25);
  }
  if (result != -2 && !sim && bleSrv) {
    NimBLEConnInfo ci = bleSrv->getPeerInfoByHandle(handle);
    NimBLEDevice::injectConfirmPasskey(ci, result == 1);
  }
  say(result == 1 ? "EVT pair=confirmed" : (result == -1 ? "EVT pair=refused" : "EVT pair=gone"));
  if (result == 1) { secFresh = true; display.invertDisplay(true); delay(90); display.invertDisplay(false); }
  if (sim && result != -2) secDone = (result == 1) ? 1 : -1;   // simulated phone: the pairing ends right away
  wakeAt = millis();
  evPress = evTap = evHold = evLong = false;
  modeStr = "anim";
}

// ---------- Bluetooth ----------
class ServerCb : public NimBLEServerCallbacks {
  void onConnect(NimBLEServer *s, NimBLEConnInfo &info) override {
    bleConnected = true;
    bleAuthed = false;
    bleSecure = false;
    bleConnSeq++;
    markActivity();
    s->updateConnParams(info.getConnHandle(), 12, 24, 0, 400);   // 15-30 ms interval, 4 s supervision timeout
    secStart = millis();
    secPending = true;
    NimBLEDevice::startSecurity(info.getConnHandle());           // ask the phone to pair / resume encryption
  }
  void onDisconnect(NimBLEServer *s, NimBLEConnInfo &info, int reason) override {
    bleConnected = false;
    bleAuthed = false;
    bleSecure = false;
    secPending = false;
    bleConnSeq++;
    ancsLost();
    if (bleEnabled) NimBLEDevice::startAdvertising();
  }
  void onConfirmPassKey(NimBLEConnInfo &info, uint32_t pin) override {   // BLE task: the main loop shows the number
    secPin = pin;
    secHandle = info.getConnHandle();
    secAskSeq = bleConnSeq;
    secAsk = true;
    markActivity();
  }
  void onAuthenticationComplete(NimBLEConnInfo &info) override {
    secDoneHandle = info.getConnHandle();
    secDone = (info.isEncrypted() && info.isAuthenticated()) ? 1 : -1;
  }
};

class RxCb : public NimBLECharacteristicCallbacks {
  String buf;
  void onWrite(NimBLECharacteristic *c, NimBLEConnInfo &info) override {
    NimBLEAttValue v = c->getValue();
    for (size_t i = 0; i < v.length(); i++) {
      char ch = (char)v.data()[i];
      if (ch == '\n' || ch == '\r') {
        if (buf.length()) { pushCmd(buf, 'B'); buf = ""; }
      } else if (buf.length() < CMD_LEN - 2) buf += ch;
    }
  }
};

void startBLE() {
  char n[24];
  snprintf(n, sizeof n, "EyeBot-%04X", (uint16_t)(ESP.getEfuseMac() >> 32));
  bleName = n;
  NimBLEDevice::init(bleName.c_str());
  NimBLEDevice::setSecurityAuth(true, true, true);              // bonding, MITM protection, LE Secure Connections
  NimBLEDevice::setSecurityIOCap(BLE_HS_IO_DISPLAY_YESNO);       // screen + "yes" (the touch sensor): numeric comparison
  NimBLEServer *srv = NimBLEDevice::createServer();
  bleSrv = srv;
  srv->setCallbacks(new ServerCb());
  NimBLEService *svc = srv->createService(BLE_SVC_UUID);
  NimBLECharacteristic *rx = svc->createCharacteristic(BLE_RX_UUID, NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::WRITE_NR);
  rx->setCallbacks(new RxCb());
  pTx = svc->createCharacteristic(BLE_TX_UUID, NIMBLE_PROPERTY::NOTIFY);
  svc->start();

  NimBLEAdvertising *adv = NimBLEDevice::getAdvertising();
  NimBLEAdvertisementData advData, scanData;
  advData.setFlags(BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP);
  // Main packet: "service solicitation" for ANCS (Apple notifications), 128-bit little-endian. iPhones list a BLE
  // accessory in Settings > Bluetooth only when they see this in the main advertising packet (0.13.0 had it in the
  // scan response and the robot did not show up). Our own service UUID + name go into the scan response; the app
  // also finds the robot by name.
  static const uint8_t ancsSol[] = {17, 0x15, 0xD0, 0x00, 0x2D, 0x12, 0x1E, 0x4B, 0x0F, 0xA4, 0x99, 0x4E, 0xCE, 0xB5, 0x31, 0xF4, 0x05, 0x79};
  advData.addData(ancsSol, sizeof ancsSol);
  scanData.setName(bleName.c_str());
  scanData.addServiceUUID(BLE_SVC_UUID);
  adv->setAdvertisementData(advData);
  adv->setScanResponseData(scanData);
  if (bleEnabled) adv->start();
}

// ---------- main ----------
bool setupDrawn = false;

// returns true if a request was handled (loop should restart)
bool handleRequests() {
  if (reqExit) reqExit = false;
  if (wakeReq && !sleeping) wakeReq = false;
  if (reqSleep) { reqSleep = false; runSleepScreen(); return true; }
  if (reqOta.length()) { String p = reqOta; reqOta = ""; otaRun(p, reqOtaApply); return true; }
  if (reqScriptTest) { reqScriptTest = false; runScriptTest(); return true; }
  if (reqLoc) { reqLoc = false; ipLocate(); return true; }
  if (secAsk) { secAsk = false; runSecPairScreen(); setupDrawn = false; return true; }
  if (secDone) { int r = secDone; secDone = 0; secFinish(r); return true; }
  if (reqPair) { reqPair = false; runPairScreen(); setupDrawn = false; return true; }
  if (askPending) { runAsk(); setupDrawn = false; return true; }
  if (notifPending() && (!focusWork() || callActive)) { runNotify(); setupDrawn = false; return true; }
  if (reqMenu) {
    reqMenu = false;
    runMenu();
    setupDrawn = false;
    return true;
  }
  if (funPending()) { runReaction(); return true; }   // pet.ino: a reaction (surprised, giggle, hungry ...)
  if (reqWidget) { widgetMode = reqWidget; reqWidget = 0; }
  if (reqEyes) { reqEyes = false; holdName = ""; widgetMode = 0; }
  if (reqGame) {
    int g = reqGame; reqGame = 0;
    runGame(g);
    setupDrawn = false;
    return true;
  }
  if (reqWifi) {
    reqWifi = false;
    wifiTried = false; wifiUp = false; lastIndexTry = 0;
    WiFi.disconnect();
    listsFresh = false; holdName = "";   // the cached lists stay until the new network delivers fresh ones
    setupDrawn = false;
    return true;
  }
  if (reqReload) {
    reqReload = false;
    if (WiFi.status() == WL_CONNECTED) { loadIndex(); loadGames(); }
    return true;
  }
  if (reqAnim.length()) { holdName = reqAnim; reqAnim = ""; widgetMode = 0; return true; }
  return false;
}

// The built-in face: runs faces/eyes.es on the VM. A tap goes to the face (it gets happy; 3 quick taps = love).
// Hold = menu. maxMs > 0: come back after that long.
// The face keeps its state between calls, so coming back here does not make it jump.
void runEyes(uint32_t maxMs) {
  if (!faceReady) {
    uint8_t rc = esLoad(faceVm, FACES[faceIdx].code, FACES[faceIdx].len);
    if (rc != ES_OK) { say("ERR face " + String(esErrName(rc))); sadScreen("Face error", esErrName(rc)); waitService(3000); return; }
    faceReady = true;
    faceVm.rng = esp_random() | 1;
  }
  if (modeStr != "anim:eyes") say("EVT playing=eyes frames=0 src=board");
  modeStr = "anim:eyes";
  playingName = "eyes";
  if (!faceStarted) {
    gHost.t0 = millis();
    if (esStart(faceVm) == ES_ERROR) { say("ERR face " + String(esErrName(faceVm.err))); waitService(3000); return; }
    faceStarted = true;
  }
  uint32_t start = millis(), frameMs = max((uint32_t)(1000 / faceVm.fps), powerFrameMs());
  while (true) {
    uint32_t t0 = millis();
    service();
    touchUpdate();
    if (millis() - wakeAt < 1200) evPress = evTap = evHold = evLong = false;   // the touch that woke it does nothing else
    bool tapped = take(evTap);
    navTouch();
    if (pendingRequest() || funPending()) break;
    gHost.tap = funTap(tapped);                        // 1 tap -> the face; 2 / 3 / 4+ taps -> giggle / dizzy / purr
    if (funPending()) break;
    gHost.down = tDown && !holdFired;
    if (esUpdate(faceVm) == ES_ERROR) {
      say("EVT face_error=" + String(esErrName(faceVm.err)) + " pc=" + String(faceVm.errPc));
      faceStarted = false;
      waitService(1000);
      break;
    }
    funOverlay();                                      // pet.ino: heavy lids when tired
    batOverlay(107, 0);                                // battery icon (always, or only when low / charging)
    display.display();
    if (maxMs && millis() - start >= maxMs) break;
    long wait = (long)frameMs - (long)(millis() - t0);
    if (wait > 0) delay(wait);
  }
}

void faceSet(int k) {
  if (k == faceIdx && faceReady) return;
  if (faceReady) esFree(faceVm);
  faceReady = false;
  faceStarted = false;
  faceIdx = k;
  prefs.putString("face", FACES[k].id);
  reqEyes = true;
}

void runFaceMenu() {   // Eyes: pick a face style (or keep the current one when it times out)
  const char *labels[FACE_COUNT];
  int icons[FACE_COUNT];
  for (int i = 0; i < FACE_COUNT; i++) { labels[i] = FACES[i].label; icons[i] = IC_EYES; }
  modeStr = "menu:eyes";
  say("EVT mode=menu:eyes");
  int pick = runCarousel("EYES", labels, icons, nullptr, FACE_COUNT);
  modeStr = "anim";
  if (pick >= 0) { faceSet(pick); say(String("EVT face=") + FACES[pick].id); }
}

void setup() {
  // USB serial: the default 256-byte output buffer with a 100 ms timeout dropped a long reply now and then (~1 in 200
  // STATUS) when the PC was slow to collect it; a reply now always fits the buffer.
  Serial.setTxBufferSize(4096);
  Serial.setTxTimeoutMs(250);
  Serial.begin(115200);
  pinMode(PIN_TOUCH, INPUT_PULLDOWN);
  Wire.begin(PIN_SDA, PIN_SCL);
  Wire.setClock(400000);
  cmdQueue = xQueueCreate(8, CMD_LEN);
  prefs.begin("eyebot", false);
  randomSeed(esp_random());
  if (!display.begin(SSD1306_SWITCHCAPVCC, OLED_ADDR)) {
    Serial.println("SSD1306 not found");
    for (;;) delay(1000);
  }
  deepWakeCheck();   // power.ino: a timer wake from deep sleep only refreshes the screen and sleeps again
  // 0.9.0: no more PIN (touch to pair), default animation, cycle mode or plays-per-animation setting
  if (!prefs.getBool("mig09", false)) {
    prefs.remove("pin"); prefs.remove("def"); prefs.remove("loops"); prefs.remove("mig08");
    prefs.putBool("mig09", true);
  }
  loadSettings();
  applySettings();
  lastActivity = millis();
  locLat = prefs.getFloat("lat", locLat);
  locLon = prefs.getFloat("lon", locLon);
  locCity = prefs.getString("city", locCity);
  locSrc = prefs.getString("locsrc", prefs.isKey("city") ? "manual" : "default");
  tzOffset = prefs.getInt("tz", tzOffset);
  netsMigrate();
  notifyInit();
  batInit();
  powerInit();
  petInit();
  faceIdx = 0;
  for (int i = 0; i < FACE_COUNT; i++) if (prefs.getString("face", "eyes") == FACES[i].id) faceIdx = i;
  loadCachedLists();
  cloudInit();
  startBLE();
  powerApply();
  Serial.println("EyeBot " FW_VERSION " ready, BLE name " + bleName);
  if (deepWoke) deepWokeUp();   // touched awake from deep sleep: straight to the eyes, Wi-Fi in the background
  else bootAnimation(FW_VERSION);
}

void loop() {
  interrupted();
  if (handleRequests()) return;
  if (focusActive()) { runFocus(); return; }   // pet.ino: a focus round / break is running

  if (!haveCreds()) {
    modeStr = "setup";
    setupScreen(bleName.c_str(), bleAuthed);
    waitService(100);
    return;
  }

  if (widgetMode) {
    runWidget();
    return;
  }
  if (!wifiEnabled) {                       // Wi-Fi switched off (Power): offline, eyes + built-in games
    runEyes(5000);
    return;
  }
  if (WiFi.status() != WL_CONNECTED) {
    if (!wifiTried) {                       // first try: show the connecting screen
      wifiTried = true;
      lastWifiTry = millis();
      if (connectWiFi()) return;
    }
    runEyes(5000);                          // offline the eyes still live; come back to check the Wi-Fi
    return;
  }
  if (!wifiUp) {                            // reconnected in the background
    wifiUp = true;
    say("EVT wifi=ok ip=" + WiFi.localIP().toString());
    startTime();
  }
  // fresh lists once per connection; with nothing cached the loading screen shows, otherwise it refreshes quietly
  uint32_t retry = nameCount ? 300000UL : 30000UL;
  if (!listsFresh && (lastIndexTry == 0 || millis() - lastIndexTry > retry)) {
    lastIndexTry = millis();
    bool show = nameCount == 0;
    if (show) { loadingWhat = ""; loadingFrame(); dlAnimate = true; }
    if (loadIndex()) { listsFresh = true; loadGames(); }   // a missing game list is not fatal: built-in games still work
    dlAnimate = false;
    return;
  }
  if (holdName.length()) {
    String n = holdName;
    if (playAnim(n, PLAY_MIN_LOOPS, PLAY_MIN_MS) && holdName == n) holdName = "";   // played: back to the eyes
    return;
  }
  runEyes(listsFresh ? 0 : 30000);   // until the lists are fresh, come back now and then to retry
}
