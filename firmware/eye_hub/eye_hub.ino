// EyeBot hub - ESP32-C3 Super Mini + 128x64 SSD1306 OLED + TTP223 touch sensor.
//
//  * Bluetooth LE: the phone app sets up Wi-Fi and sends commands (see handleCommand).
//  * Wi-Fi: downloads animations from GitHub Pages (BASE_URL) and plays them.
//  * Touch (TTP223): tap = next animation, hold = start a game, in games tap = jump/flap,
//    hold = exit.
//  * Games run on the device (Flappy, Dino) and also work with no Wi-Fi at all.
//
// Wiring: OLED SDA->GPIO5 SCL->GPIO6 VCC->3V3 GND->GND ; TTP223 I/O->GPIO4 VCC->3V3 GND->GND
// Serial (115200) accepts the same text commands as Bluetooth. Type HELP.
#include <Wire.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <Preferences.h>
#include <LittleFS.h>
#include <ArduinoJson.h>
#include <time.h>
#include <Update.h>
#include <mbedtls/sha256.h>
#include <mbedtls/pk.h>
#include <esp_ota_ops.h>
#include "ota_key.h"
#include <NimBLEDevice.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include "config.h"
#include "escript.h"
#include "face_eyes.h"   // the default eyes (EyeScript, built from faces/eyes.es by tools/build_games.py)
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
String names[MAX_ANIMS];
int nameCount = 0;
int currentIdx = -1;
String holdName = "";          // non-empty: keep looping this animation
String modeStr = "boot";       // shown in STATUS
uint8_t prevFrame[FRAME_BYTES];
uint8_t curFrame[FRAME_BYTES];

// requests set by commands / touch, consumed by the main loop
int reqGame = 0;               // 1 flappy, 2 dino
String reqAnim = "";
bool reqNext = false, reqAuto = false, reqWifi = false, reqReload = false, reqExit = false;
bool reqMenu = false, reqEyes = false;
bool cycleAll = false;         // false = loop the default eye animation, true = cycle all animations
String playingName = "";
int loopsPerAnim = 2;          // cycle mode: loops before moving on (setting)
int brightness = 255;          // 0-255 (setting)
bool flipScreen = false;       // rotate 180 degrees (setting)
int lastGame = 2;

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
bool gamesLoaded = false;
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

// ---- your own animations: phone -> BLE -> flash (LittleFS) ----
#define UP_RING 8192                       // bytes buffered between the BLE task and the main loop
#define UP_MAX_NAME 20
#define UP_MAX_BYTES 400000
uint8_t upRing[UP_RING];
volatile uint32_t upHead = 0, upTail = 0;  // head: written by the BLE task, tail: by the main loop
volatile bool upActive = false, upAbortReq = false, upOverflow = false;
String upName;
uint32_t upSize = 0, upGot = 0, upCrc = 0, upLastAck = 0, upLastData = 0, upExpectCrc = 0;
File upFile;
bool upDeferred = false;       // finish the upload once the player has let go of the file
String delPending = "";        // delete this file once the player has let go of it
String playingLocalName = "";  // name of the animation the player is reading from flash right now

struct ByteSrc {                       // bytes come from RAM (cloud download) or from a file in flash
  const uint8_t *mem = nullptr;
  size_t len = 0, pos = 0;
  File f;
  bool isFile = false;
  uint8_t buf[256];
  size_t bn = 0, bi = 0;
  int next() {
    if (!isFile) return pos < len ? mem[pos++] : -1;
    if (bi >= bn) { bn = f.read(buf, sizeof buf); bi = 0; if (bn == 0) return -1; }
    return buf[bi++];
  }
  void rewind() { if (isFile) { f.seek(8); bn = bi = 0; } else pos = 8; }
};

uint32_t crc32Update(uint32_t crc, const uint8_t *p, size_t n) {   // standard CRC-32 (same as zlib)
  crc = ~crc;
  while (n--) {
    crc ^= *p++;
    for (int k = 0; k < 8; k++) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
  }
  return ~crc;
}
bool validAnimName(const String &n) {
  if (n.length() < 1 || n.length() > UP_MAX_NAME) return false;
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

// BLE
NimBLECharacteristic *pTx = nullptr;
volatile bool bleConnected = false;
volatile bool bleAuthed = false;   // phone must send AUTH <pin> after every connection
String pinCode = "";
int badTries = 0;
uint32_t lockUntil = 0;
QueueHandle_t cmdQueue;
String bleName;

static bool take(bool &f) { bool r = f; f = false; return r; }

// ---------- output helpers ----------
void say(const String &s) {
  Serial.println(s);
  bool allow = bleAuthed || s.startsWith("ERR") || s == "OK auth" || s == "OK locked" || s == "PONG";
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

bool haveCreds() { return prefs.getString("ssid", "").length() > 0; }

void applySettings() {
  display.setRotation(flipScreen ? 2 : 0);
  display.ssd1306_command(SSD1306_SETCONTRAST);
  display.ssd1306_command((uint8_t)brightness);
}

void loadSettings() {
  brightness = prefs.getInt("bright", 255);
  flipScreen = prefs.getBool("flip", false);
  loopsPerAnim = prefs.getInt("loops", 2);
  autoUpdate = prefs.getBool("autoupd", true);
  sleepAfterSec = prefs.getInt("sleep", 30);
}

String defaultName() {
  // the built-in eyes, unless the owner picked an animation with DEFAULT <name>
  String d = prefs.getString("def", "");
  for (int i = 0; i < nameCount; i++) if (names[i] == d) return d;
  return String("eyes");
}

bool isEyes(const String &n) { return n.equalsIgnoreCase("eyes"); }

void sendStatus() {
  String s = "STATUS v=" FW_VERSION;
  s += " wifi=" + String(WiFi.status() == WL_CONNECTED ? 1 : 0);
  s += " ssid=" + prefs.getString("ssid", "-");
  s += " ip=" + (WiFi.status() == WL_CONNECTED ? WiFi.localIP().toString() : String("-"));
  s += " rssi=" + String(WiFi.status() == WL_CONNECTED ? WiFi.RSSI() : 0);
  s += " mode=" + modeStr;
  s += " anims=" + String(nameCount);
  s += " default=" + defaultName();
  s += " city=" + locCity;
  s += " locsrc=" + locSrc;
  s += " autoupdate=" + String(autoUpdate ? 1 : 0);
  s += " part=" + String(esp_ota_get_running_partition()->label);
  s += " ota=" + otaState();
  s += " sleep=" + String(sleepAfterSec);
  s += " asleep=" + String(sleeping ? 1 : 0);
  s += " bright=" + String(brightness);
  s += " flip=" + String(flipScreen ? 1 : 0);
  s += " loops=" + String(loopsPerAnim);
  s += " touch=" + String(digitalRead(PIN_TOUCH) == HIGH ? 1 : 0);
  s += " best_flappy=" + String(prefs.getUInt("bestF", 0));
  s += " best_dino=" + String(prefs.getUInt("bestD", 0));
  s += " games=" + String(cloudGameCount);
  s += " heap=" + String(ESP.getFreeHeap());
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

  // Bluetooth is locked until the phone proves it knows the PIN (the serial cable is trusted).
  if (fromBle && !bleAuthed && cmd != "AUTH" && cmd != "PING") { say("ERR locked: send AUTH <pin>"); return; }

  bool passive = cmd == "PING" || cmd == "STATUS" || cmd == "LIST" || cmd == "FILES" || cmd == "WEATHER" || cmd == "TIME" || cmd == "HELP" || cmd == "AUTH" || cmd == "LOCK" || cmd == "GAMES" || cmd == "SHOT";
  if (!passive) markActivity();

  if (cmd == "PING") say("PONG");
  else if (cmd == "AUTH") {
    if (!fromBle) say("OK auth");
    else if (millis() < lockUntil) say("ERR too many tries, wait 30s");
    else if (arg == pinCode) { bleAuthed = true; badTries = 0; say("OK auth"); }
    else {
      if (++badTries >= 5) { badTries = 0; lockUntil = millis() + 30000; }
      say("ERR bad pin");
    }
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
  } else if (cmd == "UP") {
    char nm[48]; unsigned long sz = 0, crc = 0;
    if (sscanf(arg.c_str(), "%47s %lu %lx", nm, &sz, &crc) != 3) { say("ERR use: UP <name> <size> <crc32hex>"); }
    else if (!validAnimName(String(nm))) { say("ERR name: 1-20 letters, digits, - or _"); }
    else if (sz < 8 || sz > UP_MAX_BYTES) { say("ERR size must be 8.." + String(UP_MAX_BYTES)); }
    else {
      upAbortNow();
      size_t freeB = LittleFS.totalBytes() - LittleFS.usedBytes();
      String path = "/" + String(nm) + ".anim";
      size_t credit = 0;
      if (LittleFS.exists(path)) { File old = LittleFS.open(path, "r"); credit = old.size(); old.close(); }
      if (sz + 8192 > freeB + credit) say("ERR no space (free " + String(freeB + credit) + " bytes)");
      else {
        upFile = LittleFS.open("/" + String(nm) + ".anim.part", "w");
        if (!upFile) say("ERR cannot create file");
        else {
          upName = nm; upSize = sz; upExpectCrc = crc; upGot = 0; upCrc = 0; upLastAck = 0; upLastData = millis();
          upHead = upTail = 0; upOverflow = false;
          upActive = true;
          say("OK up ready");
        }
      }
    }
  } else if (cmd == "UPABORT") {
    upAbortNow(); say("OK upload aborted");
  } else if (cmd == "FILES") {
    String list = "";
    File root = LittleFS.open("/");
    for (File f = root.openNextFile(); f; f = root.openNextFile()) {
      String n = f.name();
      if (n.endsWith(".anim")) { if (list.length()) list += ","; list += n.substring(0, n.length() - 5) + ":" + String((unsigned)f.size()); }
    }
    root.close();
    say("FILES total=" + String((unsigned)LittleFS.totalBytes()) + " used=" + String((unsigned)LittleFS.usedBytes()) + " list=" + list);
  } else if (cmd == "DELETE") {
    if (!validAnimName(arg)) say("ERR bad name");
    else if (!LittleFS.exists("/" + arg + ".anim")) say("ERR no such file");
    else if (playingLocalName == arg) { delPending = arg; reqReload = true; say("OK deleted " + arg); }
    else if (LittleFS.remove("/" + arg + ".anim")) { say("OK deleted " + arg); reqReload = true; }
    else say("ERR delete failed");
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
  } else if (cmd == "LOCK") {
    say("OK locked");
    bleAuthed = false;
  } else if (cmd == "PIN") {
    if (!fromBle && !arg.length()) say("PIN " + pinCode);   // read-out works over the cable only
    else {
      bool ok = arg.length() >= 4 && arg.length() <= 8;
      for (size_t i = 0; i < arg.length(); i++) if (!isDigit(arg[i])) ok = false;
      if (!ok) say("ERR pin must be 4-8 digits");
      else { pinCode = arg; prefs.putString("pin", pinCode); say("OK pin changed"); }
    }
  }
  else if (cmd == "HELP") say("CMDS: PING STATUS LIST AUTH <pin> LOCK PIN <new> PLAY <name> EYES AUTO NEXT UPDATE [CHECK] UP <name> <size> <crc> UPABORT FILES DELETE <name> SHOW <clock|weather> WEATHER TIME LOC <lat>,<lon>,<name> DEFAULT [name] SET <brightness 0-255|flip 0-1|loops 1-10|autoupdate 0-1|sleep 0-3600> <n> MENU GAMES GAME <id> TAP HOLD EXIT SHOT WIFI <ssid>|<pass> FORGET RELOAD (serial: SCRIPT BEGIN|DATA|RUN)");
  else if (cmd == "STATUS") sendStatus();
  else if (cmd == "LIST") {
    String s = "LIST eyes";   // the built-in face first, then cloud + board animations
    for (int i = 0; i < nameCount; i++) if (!isEyes(names[i])) { s += ","; s += names[i]; }
    say(s);
  } else if (cmd == "PLAY") {
    bool found = false;
    if (isEyes(arg)) { reqAnim = "eyes"; found = true; }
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
    } else if (key == "loops") {
      loopsPerAnim = constrain(val.toInt(), 1, 10);
      prefs.putInt("loops", loopsPerAnim);
      say("OK loops " + String(loopsPerAnim));
    } else say("ERR unknown setting");
  } else if (cmd == "EYES") { reqEyes = true; say("OK eyes"); }
  else if (cmd == "MENU") { reqMenu = true; say("OK menu"); }
  else if (cmd == "HOLD") { evHold = true; say("OK hold"); }
  else if (cmd == "DEFAULT") {
    String n = arg.length() ? arg : playingName;
    bool found = false;
    if (isEyes(n)) { prefs.putString("def", "eyes"); found = true; n = "eyes"; }
    for (int i = 0; i < nameCount && !found; i++)
      if (names[i].equalsIgnoreCase(n)) { prefs.putString("def", names[i]); found = true; n = names[i]; break; }
    say(found ? "OK default " + n : "ERR no such animation");
  } else if (cmd == "AUTO") { reqAuto = true; say("OK auto"); }
  else if (cmd == "NEXT") { reqNext = true; say("OK next"); }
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
  else if (cmd == "SCRIPT") scriptCommand(arg, fromBle);
  else if (cmd == "TAP") { evPress = true; evTap = true; say("OK tap"); }
  else if (cmd == "EXIT") { reqExit = true; say("OK exit"); }
  else if (cmd == "WIFI") {
    int bar = arg.indexOf('|');
    if (bar < 1) { say("ERR use: WIFI <ssid>|<password>"); return; }
    prefs.putString("ssid", arg.substring(0, bar));
    prefs.putString("pass", arg.substring(bar + 1));
    reqWifi = true;
    say("OK wifi saved, connecting");
  } else if (cmd == "FORGET") {
    prefs.remove("ssid"); prefs.remove("pass");
    reqWifi = true;
    say("OK wifi forgotten");
  } else if (cmd == "RELOAD") { reqReload = true; say("OK reload"); }
  else say("ERR unknown command (HELP)");
}

void upAbortNow() {
  upActive = false;
  if (upFile) { upFile.close(); }
  LittleFS.remove("/" + upName + ".anim.part");
  upHead = upTail = 0;
}

void mergeLocal();

void finalizeUpload() {
  String part = "/" + upName + ".anim.part", fin = "/" + upName + ".anim";
  LittleFS.remove(fin);
  if (!LittleFS.rename(part, fin)) { LittleFS.remove(part); say("ERR rename failed"); return; }
  if (nameCount > 0) mergeLocal();
  say("ACK " + String(upGot));
  say("EVT upload=ok name=" + upName + " bytes=" + String(upGot));
}

// Called from the main loop: moves buffered bytes to flash and finishes / aborts the upload.
void upService() {
  if (upAbortReq) { upAbortReq = false; if (upActive) { upAbortNow(); Serial.println("upload aborted (disconnected)"); } return; }
  if (!upActive) return;
  if (upOverflow) { upAbortNow(); say("ERR upload overflow"); return; }
  uint8_t tmp[256];
  while (upTail != upHead && upGot < upSize) {
    size_t n = 0;
    uint32_t t = upTail;
    while (t != upHead && n < sizeof tmp && upGot + n < upSize) { tmp[n++] = upRing[t]; t = (t + 1) % UP_RING; }
    upTail = t;
    if (upFile.write(tmp, n) != n) { upAbortNow(); say("ERR flash write failed (full?)"); return; }
    upCrc = crc32Update(upCrc, tmp, n);
    upGot += n;
    upLastData = millis();
    lastActivity = millis();   // an upload is interaction
    if (upGot - upLastAck >= 1024 && upGot < upSize) { upLastAck = upGot; say("ACK " + String(upGot)); }
  }
  if (upGot >= upSize) {
    upFile.close();
    upActive = false;
    String part = "/" + upName + ".anim.part", fin = "/" + upName + ".anim";
    if (upCrc != upExpectCrc) {
      LittleFS.remove(part);
      say("ERR upload crc mismatch");
      return;
    }
    (void)fin;
    if (playingLocalName == upName) { upDeferred = true; reqReload = true; }   // player has the file open: wait for it
    else finalizeUpload();
  } else if (millis() - upLastData > 10000) {
    upAbortNow();
    say("ERR upload timeout");
  }
}

void idleTick();

void service() {
  upService();
  idleTick();
  locTick();
  otaTick();   // runs from every loop that services commands, not just loop(): the player never returns to loop()
  pollSerial();
  char b[CMD_LEN];
  while (xQueueReceive(cmdQueue, b, 0) == pdTRUE) handleCommand(String(b + 1), b[0] == 'B');
}

bool pendingRequest() { return reqGame || reqAnim.length() || reqNext || reqAuto || reqWifi || reqReload || reqMenu || reqEyes || reqWidget || reqOta.length() || reqSleep || wakeReq || reqScriptTest || reqLoc; }

// ---------- touch ----------
void touchUpdate() {
  bool now = digitalRead(PIN_TOUCH) == HIGH;
  uint32_t t = millis();
  if (now != tDown && t - tLastChange > 30) {
    tLastChange = t;
    tDown = now;
    if (now) { tDownAt = t; holdFired = false; longFired = false; evPress = true; markActivity(); }
    else if (!holdFired && t - tDownAt < HOLD_MS) evTap = true;
  }
  if (tDown && !holdFired && t - tDownAt >= HOLD_MS) { holdFired = true; evHold = true; }
  if (tDown && !longFired && t - tDownAt >= LONG_MS) { longFired = true; evLong = true; }
}

// tap = next animation (when cycling), hold = open the menu
void navTouch() {
  if (millis() - wakeAt < 1200) { evPress = evTap = evHold = evLong = false; return; }   // the touch that woke it does nothing else
  evPress = false;
  evLong = false;
  if (take(evTap)) {
    if (widgetMode) widgetMode = (widgetMode == 1) ? 2 : 1;   // clock <-> weather
    else if (cycleAll || holdName.length()) reqNext = true;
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
bool connectWiFi() {
  String ssid = prefs.getString("ssid", ""), pass = prefs.getString("pass", "");
  modeStr = "wifi";
  connectingFrame(ssid);
  WiFi.mode(WIFI_STA);
  WiFi.setTxPower(WIFI_POWER_8_5dBm);  // many C3 Super Minis fail to join at full power
  WiFi.begin(ssid.c_str(), pass.c_str());
  uint32_t t0 = millis();
  while (WiFi.status() != WL_CONNECTED) {
    if (interrupted()) return false;
    if (millis() - t0 > 20000) {
      sadScreen("WiFi didn't work :(", "check it in the app");
      say("EVT wifi=fail");
      WiFi.disconnect();
      waitService(4000);
      return false;
    }
    connectingFrame(ssid);
    delay(60);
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

bool loadIndex() {
  size_t len;
  uint8_t *buf = download(String(BASE_URL) + "index.txt", len);
  if (!buf) return false;
  int count = 0;
  String text((char *)buf);
  free(buf);
  int start = 0;
  while (start < (int)text.length() && count < MAX_ANIMS) {
    int end = text.indexOf('\n', start);
    if (end < 0) end = text.length();
    String line = text.substring(start, end);
    line.trim();
    if (line.length()) names[count++] = line;
    start = end + 1;
  }
  nameCount = count;
  mergeLocal();
  say("EVT anims=" + String(nameCount));
  return nameCount > 0;
}

// Adds animations stored on the board to the list (cloud ones keep their place).
void mergeLocal() {
  File root = LittleFS.open("/");
  for (File f = root.openNextFile(); f; f = root.openNextFile()) {
    String n = f.name();
    if (!n.endsWith(".anim")) continue;
    n = n.substring(0, n.length() - 5);
    bool dup = false;
    for (int i = 0; i < nameCount; i++) if (names[i] == n) { dup = true; break; }
    if (!dup && nameCount < MAX_ANIMS) names[nameCount++] = n;
  }
  root.close();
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
  if (autoUpdate && !reqOta.length() && !upActive && WiFi.status() == WL_CONNECTED && modeStr.startsWith("anim")) {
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

void runSleepScreen() {
  sleeping = true;
  wakeReq = false;
  modeStr = "sleep";
  say("EVT mode=sleep");
  int st = 0, popCX = 0, popCY = 0, popR = 0;
  uint32_t stateStart = millis();
  while (true) {
    uint32_t t0 = millis();
    service();
    touchUpdate();
    evPress = evTap = evHold = evLong = false;       // while asleep a touch only wakes the robot
    if (wakeReq || pendingRequest()) break;
    slFrame(st, stateStart, popCX, popCY, popR);
    long wait = (long)SL_FRAME_MS - (long)(millis() - t0);
    if (wait > 0) delay(wait);
  }
  sleeping = false;
  wakeReq = false;
  wakeAt = millis();
  evPress = evTap = evHold = evLong = false;
  modeStr = "anim";
  say("EVT mode=awake");
}

// Falls asleep after `sleepAfterSec` of no interaction, but only while showing the eyes / animations
// (not during games, the menu, clock/weather, uploads or updates).
void idleTick() {
  if (sleepAfterSec <= 0 || sleeping || reqSleep || upActive) return;
  if (!modeStr.startsWith("anim")) return;
  if (pendingRequest()) return;
  if (millis() - lastActivity > (uint32_t)sleepAfterSec * 1000UL) reqSleep = true;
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

// loops<=0: loop until interrupted. Animations stored on the board win over cloud ones with the same name.
void playAnim(const String &name, int loops) {
  modeStr = "anim:" + name;
  playingName = name;
  ByteSrc src;
  uint8_t *data = nullptr;
  uint8_t hdr[8];
  String lpath = "/" + name + ".anim";
  bool local = LittleFS.exists(lpath);
  playingLocalName = "";
  if (local) {
    src.f = LittleFS.open(lpath, "r");
    src.isFile = true;
    if (!src.f || src.f.read(hdr, 8) != 8) { src.f.close(); sadScreen("Oops!", "that one is broken"); waitService(1500); return; }
  } else {
    size_t len;
    loadingWhat = "";                // the screen never shows file names
    loadingFrame();
    dlAnimate = true;
    data = download(String(BASE_URL) + "anims/" + name + ".anim", len);
    dlAnimate = false;
    if (!data) { sadScreen("Oops!", "couldn't load that"); waitService(1500); return; }
    if (len < 8) { free(data); sadScreen("Oops!", "that one is broken"); waitService(1500); return; }
    memcpy(hdr, data, 8);
    src.mem = data; src.len = len;
  }
  auto cleanup = [&]() { if (data) free(data); if (src.isFile) src.f.close(); playingLocalName = ""; };
  if (memcmp(hdr, "ANIM", 4) != 0) { cleanup(); sadScreen("Oops!", "that one is broken"); waitService(1500); return; }
  if (local) playingLocalName = name;
  uint16_t frames = hdr[4] | (hdr[5] << 8);
  uint16_t delayMs = hdr[6] | (hdr[7] << 8);
  say("EVT playing=" + name + " frames=" + String(frames) + (local ? " src=board" : " src=cloud"));

  int done = 0;
  while (loops <= 0 || done < loops) {
    memset(prevFrame, 0, FRAME_BYTES);
    src.rewind();
    for (uint16_t f = 0; f < frames; f++) {
      uint32_t t0 = millis();
      if (!decodeFrame(src)) break;
      display.clearDisplay();
      display.drawBitmap(0, 0, prevFrame, SCREEN_W, SCREEN_H, SSD1306_WHITE);
      display.display();
      if (interrupted()) { cleanup(); return; }
      long wait = (long)delayMs - (long)(millis() - t0);
      if (wait > 0) delay(wait);
    }
    done++;
  }
  cleanup();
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

// Reads the game list. Entries this firmware cannot run (newer format / needs newer firmware) or that look wrong are skipped.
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
    if (n >= MAX_CLOUD_GAMES) break;
    String id = g["id"] | "", title = g["title"] | "", file = g["file"] | "", sha = g["sha256"] | "", fw = g["fw"] | "0.0.0";
    uint32_t size = g["size"] | 0;
    int fmt = g["format"] | 0;
    String low = id; low.toLowerCase();
    if (fmt != ES_FORMAT_VERSION || cmpVersion(fw, FW_VERSION) > 0) continue;
    if (!validAnimName(id) || id != low || id.length() > 12 || id == "flappy" || id == "dino") continue;
    if (!title.length() || title.length() > ES_TITLE_LEN || title.indexOf(',') >= 0 || title.indexOf(':') >= 0) continue;
    if (sha.length() != 64 || size < ES_HEADER_SIZE + 4 || size > ES_MAX_FILE || !safeGameFile(file)) continue;
    cloudGames[n].id = id; cloudGames[n].title = title; cloudGames[n].file = file;
    cloudGames[n].sha = sha; cloudGames[n].size = size;
    n++;
  }
  cloudGameCount = n;
  gamesLoaded = true;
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
  if (g >= GAME_CLOUD_BASE) runCloudGame(g - GAME_CLOUD_BASE);
  else {
    modeStr = (g == 1) ? "game:flappy" : "game:dino";
    say("EVT mode=" + modeStr);
    if (g == 1) gameFlappy(); else gameDino();
  }
  evPress = evTap = evHold = evLong = false;
  reqExit = false;
  cycleAll = false;   // back to the default eyes
  holdName = "";
  widgetMode = 0;
  modeStr = "anim";
}

// ---------- menu ----------
// Hold the sensor to open. A carousel with one big icon at a time: tap = next (slides in), hold = choose
// (a bar fills up while you hold). Closes itself after 8 s without a touch.
// Returns the chosen index, or -1 if it timed out or a command took over. Emits EVT menu= / menu_pick=.
int runCarousel(const char *title, const char *const *labels, const int *icons, const bool *wifi, int n) {
  int sel = 0;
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

void showInfo() {
  String ip = WiFi.status() == WL_CONNECTED ? WiFi.localIP().toString() : String("no WiFi");
  infoScreen(FW_VERSION, bleName.c_str(), pinCode.c_str(), ip.c_str());
  waitService(6000);
}

void runMenu() {
  static const char *const labels[] = {"Eyes", "Animations", "Clock", "Weather", "Games", "Info"};
  static const int icons[] = {IC_EYES, IC_ANIMS, IC_CLOCK, IC_WEATHER, IC_GAMES, IC_INFO};
  modeStr = "menu";
  say("EVT mode=menu");
  int sel = runCarousel("MENU", labels, icons, nullptr, 6);
  modeStr = "anim";   // timed out / a command took over: keep whatever was playing
  switch (sel) {
    case 0: cycleAll = false; holdName = ""; widgetMode = 0; break;
    case 1: cycleAll = true; holdName = ""; widgetMode = 0; break;
    case 2: widgetMode = 1; break;
    case 3: widgetMode = 2; break;
    case 4: runGamesMenu(); break;
    case 5: showInfo(); break;
  }
}

// ---------- Bluetooth ----------
class ServerCb : public NimBLEServerCallbacks {
  void onConnect(NimBLEServer *s, NimBLEConnInfo &info) override {
    bleConnected = true;
    bleAuthed = false;
    markActivity();
    s->updateConnParams(info.getConnHandle(), 12, 24, 0, 400);   // 15-30 ms interval, 4 s supervision timeout
  }
  void onDisconnect(NimBLEServer *s, NimBLEConnInfo &info, int reason) override {
    bleConnected = false;
    bleAuthed = false;
    upAbortReq = true;
    NimBLEDevice::startAdvertising();
  }
};

class UpCb : public NimBLECharacteristicCallbacks {
  void onWrite(NimBLECharacteristic *c, NimBLEConnInfo &info) override {
    if (!bleAuthed || !upActive) return;
    NimBLEAttValue v = c->getValue();
    const uint8_t *d = v.data();
    for (size_t i = 0; i < v.length(); i++) {
      uint32_t nx = (upHead + 1) % UP_RING;
      if (nx == upTail) { upOverflow = true; return; }
      upRing[upHead] = d[i];
      upHead = nx;
    }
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
  NimBLEServer *srv = NimBLEDevice::createServer();
  srv->setCallbacks(new ServerCb());
  NimBLEService *svc = srv->createService(BLE_SVC_UUID);
  NimBLECharacteristic *rx = svc->createCharacteristic(BLE_RX_UUID, NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::WRITE_NR);
  rx->setCallbacks(new RxCb());
  pTx = svc->createCharacteristic(BLE_TX_UUID, NIMBLE_PROPERTY::NOTIFY);
  NimBLECharacteristic *up = svc->createCharacteristic(BLE_UP_UUID, NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::WRITE_NR);
  up->setCallbacks(new UpCb());
  svc->start();

  NimBLEAdvertising *adv = NimBLEDevice::getAdvertising();
  NimBLEAdvertisementData advData, scanData;
  advData.setFlags(BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP);
  advData.addServiceUUID(BLE_SVC_UUID);
  scanData.setName(bleName.c_str());
  adv->setAdvertisementData(advData);
  adv->setScanResponseData(scanData);
  adv->start();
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
  if (upDeferred) { upDeferred = false; finalizeUpload(); }
  if (delPending.length()) { LittleFS.remove("/" + delPending + ".anim"); delPending = ""; }
  if (reqMenu) {
    reqMenu = false;
    runMenu();
    setupDrawn = false;
    return true;
  }
  if (reqWidget) { widgetMode = reqWidget; reqWidget = 0; }
  if (reqEyes) { reqEyes = false; cycleAll = false; holdName = ""; widgetMode = 0; }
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
    nameCount = 0; currentIdx = -1; holdName = "";
    setupDrawn = false;
    return true;
  }
  if (reqReload) {
    reqReload = false;
    if (WiFi.status() == WL_CONNECTED) { loadIndex(); loadGames(); }
    return true;
  }
  if (reqAnim.length()) { holdName = reqAnim; reqAnim = ""; reqNext = reqAuto = false; widgetMode = 0; return true; }
  if (reqAuto) { holdName = ""; cycleAll = true; reqAuto = false; widgetMode = 0; }
  if (reqNext) { holdName = ""; cycleAll = true; reqNext = false; widgetMode = 0; }
  return false;
}

// The built-in face: runs faces/eyes.es on the VM. A tap goes to the face (it gets happy; 3 quick taps = love),
// unless all animations are cycling (then a tap = next). Hold = menu. maxMs > 0: come back after that long.
// The face keeps its state between calls, so coming back here does not make it jump.
void runEyes(uint32_t maxMs) {
  if (!faceReady) {
    uint8_t rc = esLoad(faceVm, FACE_EYES, sizeof FACE_EYES);
    if (rc != ES_OK) { say("ERR face " + String(esErrName(rc))); sadScreen("Face error", esErrName(rc)); waitService(3000); return; }
    faceReady = true;
    faceVm.rng = esp_random() | 1;
  }
  if (modeStr != "anim:eyes") say("EVT playing=eyes frames=0 src=board");
  modeStr = "anim:eyes";
  playingName = "eyes";
  playingLocalName = "";
  if (!faceStarted) {
    gHost.t0 = millis();
    if (esStart(faceVm) == ES_ERROR) { say("ERR face " + String(esErrName(faceVm.err))); waitService(3000); return; }
    faceStarted = true;
  }
  uint32_t start = millis(), frameMs = 1000 / faceVm.fps;
  while (true) {
    uint32_t t0 = millis();
    service();
    touchUpdate();
    if (millis() - wakeAt < 1200) evPress = evTap = evHold = evLong = false;   // the touch that woke it does nothing else
    bool tapped = !cycleAll && take(evTap);
    navTouch();
    if (pendingRequest()) break;
    gHost.tap = tapped;
    gHost.down = tDown && !holdFired;
    if (esUpdate(faceVm) == ES_ERROR) {
      say("EVT face_error=" + String(esErrName(faceVm.err)) + " pc=" + String(faceVm.errPc));
      faceStarted = false;
      waitService(1000);
      break;
    }
    display.display();
    if (maxMs && millis() - start >= maxMs) break;
    long wait = (long)frameMs - (long)(millis() - t0);
    if (wait > 0) delay(wait);
  }
}

void setup() {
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
  if (!LittleFS.begin(true)) Serial.println("LittleFS mount failed");
  {
    File root = LittleFS.open("/");
    for (File f = root.openNextFile(); f; f = root.openNextFile()) {
      String n = f.name();
      if (n.endsWith(".part")) { f.close(); LittleFS.remove("/" + n); }
    }
    root.close();
  }
  // 0.8.0: the built-in eyes replace "test96" as the default (test96 was only the old fallback)
  if (!prefs.getBool("mig08", false)) {
    if (prefs.getString("def", "") == "test96") prefs.remove("def");
    prefs.putBool("mig08", true);
  }
  loadSettings();
  applySettings();
  lastActivity = millis();
  locLat = prefs.getFloat("lat", locLat);
  locLon = prefs.getFloat("lon", locLon);
  locCity = prefs.getString("city", locCity);
  locSrc = prefs.getString("locsrc", prefs.isKey("city") ? "manual" : "default");
  tzOffset = prefs.getInt("tz", tzOffset);
  pinCode = prefs.getString("pin", "");
  if (!pinCode.length()) { pinCode = String(random(100000, 1000000)); prefs.putString("pin", pinCode); }
  startBLE();
  Serial.println("EyeBot " FW_VERSION " ready, BLE name " + bleName);
  bootAnimation(FW_VERSION, (String("PIN ") + pinCode).c_str());
}

void loop() {
  interrupted();
  if (handleRequests()) return;

  if (!haveCreds()) {
    modeStr = "setup";
    setupScreen(bleName.c_str(), pinCode.c_str(), bleAuthed);
    waitService(100);
    return;
  }

  if (widgetMode) {
    runWidget();
    return;
  }
  if (WiFi.status() != WL_CONNECTED) {
    wifiUp = false;
    if (!wifiTried) {                       // first try: show the connecting screen
      wifiTried = true;
      lastWifiTry = millis();
      if (connectWiFi()) return;
    } else if (millis() - lastWifiTry > 30000) {   // later: retry quietly in the background
      lastWifiTry = millis();
      String ssid = prefs.getString("ssid", ""), pass = prefs.getString("pass", "");
      WiFi.disconnect();
      WiFi.begin(ssid.c_str(), pass.c_str());
    }
    runEyes(5000);                          // offline the eyes still live; come back to check the Wi-Fi
    return;
  }
  if (!wifiUp) {                            // reconnected in the background
    wifiUp = true;
    say("EVT wifi=ok ip=" + WiFi.localIP().toString());
    startTime();
  }
  if (nameCount == 0 && (lastIndexTry == 0 || millis() - lastIndexTry > 30000)) {
    lastIndexTry = millis();
    loadingWhat = "";
    loadingFrame();
    dlAnimate = true;
    if (loadIndex() && !gamesLoaded) loadGames();   // a missing game list is not fatal: built-in games still work
    dlAnimate = false;
    return;
  }
  String target;
  if (holdName.length()) target = holdName;
  else if (cycleAll && nameCount > 0) { currentIdx = (currentIdx + 1) % nameCount; target = names[currentIdx]; }
  else target = defaultName();
  if (isEyes(target) || nameCount == 0) runEyes(nameCount == 0 ? 10000 : 0);
  else playAnim(target, (cycleAll && !holdName.length()) ? loopsPerAnim : 0);
}
