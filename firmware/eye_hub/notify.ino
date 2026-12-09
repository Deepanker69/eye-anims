// ---------- phone notifications (WhatsApp, Instagram, calls ...) ----------
// iPhone: Apple Notification Center Service (ANCS). Once the iPhone is paired with the robot (encrypted link, see
// secFinish in eye_hub.ino), the robot reads the phone's notifications directly: no app needed on the phone.
// Any other source (an Android companion app, tests, the internet link) uses the commands
//   NOTIFY <app>|<title>|<message>      CALL <name>      CALL END
// Shown: calls always, messaging/social apps by default (SET notifyall 1 = every app); at night only calls.
// (Arduino appends this tab after eye_hub.ino: eye_hub.ino only calls the functions here.)

#define NQ 4                                    // notifications waiting to be shown
struct Notif {
  char app[18], title[34], msg[100];
  bool call, ancs;
  uint32_t uid;
  uint8_t flags;
};
Notif nq[NQ];
int nqHead = 0, nqCount = 0;
uint32_t callUid = 0;
bool callEnded = false;

// ---- ANCS (iPhone) ----
#define ANCS_SVC "7905F431-B5CE-4E99-A40F-4B1E122D00D0"
#define ANCS_NS  "9FBF120D-6301-42D9-8C58-25E699A21DBD"   // notification source (notify)
#define ANCS_CP  "69D1D8F3-45E1-49A8-9821-9BBDFDAAD9D9"   // control point (write)
#define ANCS_DS  "22EAC6E9-24D6-4BB5-BE44-B36ACE7C7BFB"   // data source (notify)
struct AncsMsg { uint8_t kind, len; uint8_t d[244]; };    // kind 1 = notification source, 2 = data source chunk
QueueHandle_t ancsQ = nullptr;
NimBLERemoteCharacteristic *ancsCp = nullptr;
struct AncsPend { uint32_t uid; uint8_t cat, flags; };
AncsPend ancsPend[6];
int ancsPendN = 0;
bool ancsFetching = false;
uint32_t ancsFetchUid = 0, ancsFetchAt = 0;
uint8_t ancsBuf[400];
int ancsBufN = 0;

void notifyInit() {
  notifyOn = prefs.getBool("notify", true);
  notifyAll = prefs.getBool("notifyall", false);
  if (!ancsQ) ancsQ = xQueueCreate(12, sizeof(AncsMsg));
}

// UTF-8 -> what the OLED font can show: plain ASCII; other characters (emoji, accents, Hindi) are left out.
static void notifClean(const char *in, int n, char *out, int cap) {
  int o = 0;
  bool space = false;
  for (int i = 0; i < n && in[i] && o < cap - 1; i++) {
    unsigned char ch = in[i];
    if (ch >= 0x80) continue;
    if (ch < 32) ch = ' ';
    if (ch == ' ' && (space || o == 0)) continue;
    space = ch == ' ';
    out[o++] = ch;
  }
  while (o > 0 && out[o - 1] == ' ') o--;
  out[o] = 0;
}

void notifPush(const char *app, const char *title, const char *msg, bool call, bool ancs, uint32_t uid, uint8_t flags) {
  if (!notifyOn) return;
  if (nightNow && !call && strcmp(app, "Claude") && strcmp(app, "Battery")) return;   // night: only calls + robot alerts
  if (nqCount == NQ) { nqHead = (nqHead + 1) % NQ; nqCount--; }   // drop the oldest
  Notif &n = nq[(nqHead + nqCount) % NQ];
  notifClean(app, strlen(app), n.app, sizeof n.app);
  notifClean(title, strlen(title), n.title, sizeof n.title);
  notifClean(msg, strlen(msg), n.msg, sizeof n.msg);
  if (!n.title[0] && !n.msg[0]) strcpy(n.msg, "(new message)");
  n.call = call; n.ancs = ancs; n.uid = uid; n.flags = flags;
  nqCount++;
  markActivity();
  say(String("EVT notify=") + (call ? "call" : "msg") + " app=" + n.app + " title=" + n.title);
}

bool notifPending() { return nqCount > 0; }

// Friendly names for common iPhone apps (bundle id -> name); otherwise the last part of the id.
static void appName(const char *id, char *out, int cap) {
  static const char *const map[][2] = {
    {"net.whatsapp.WhatsApp", "WhatsApp"}, {"net.whatsapp.WhatsAppSMB", "WA Business"}, {"com.burbn.instagram", "Instagram"},
    {"com.apple.mobilephone", "Phone"}, {"com.apple.MobileSMS", "Messages"}, {"com.apple.facetime", "FaceTime"},
    {"com.facebook.Messenger", "Messenger"}, {"com.facebook.Facebook", "Facebook"}, {"ph.telegra.Telegraph", "Telegram"},
    {"com.google.Gmail", "Gmail"}, {"com.apple.mobilemail", "Mail"}, {"com.atebits.Tweetie2", "X"},
    {"com.toyopagroup.picaboo", "Snapchat"}, {"com.google.ios.youtube", "YouTube"}, {"com.hammerandchisel.discord", "Discord"},
    {"com.tinyspeck.chatlyio", "Slack"}, {"com.microsoft.skype.teams", "Teams"}};
  for (auto &p : map) if (strcmp(id, p[0]) == 0) { strncpy(out, p[1], cap - 1); out[cap - 1] = 0; return; }
  const char *dot = strrchr(id, '.');
  strncpy(out, dot ? dot + 1 : id, cap - 1);
  out[cap - 1] = 0;
}

static bool ancsWanted(uint8_t cat, uint8_t flags) {
  if (flags & 0x04) return false;               // pre-existing (already on the phone before we connected)
  if (flags & 0x01) return false;               // silent
  if (cat == 1) return true;                    // incoming call
  return notifyAll || cat == 4 || cat == 2;     // social (WhatsApp, Instagram, Messages ...), missed call
}

static void ancsRequest(uint32_t uid) {         // GetNotificationAttributes: app id, title (32), message (96)
  if (!ancsCp) return;
  uint8_t c[] = {0, (uint8_t)uid, (uint8_t)(uid >> 8), (uint8_t)(uid >> 16), (uint8_t)(uid >> 24), 0, 1, 32, 0, 3, 96, 0};
  ancsBufN = 0;
  ancsFetching = true;
  ancsFetchUid = uid;
  ancsFetchAt = millis();
  ancsCp->writeValue(c, sizeof c, true);
}

void ancsAction(uint32_t uid, bool positive) {   // answer (positive) / decline (negative) a call
  if (!ancsCp) return;
  uint8_t c[] = {2, (uint8_t)uid, (uint8_t)(uid >> 8), (uint8_t)(uid >> 16), (uint8_t)(uid >> 24), (uint8_t)(positive ? 0 : 1)};
  ancsCp->writeValue(c, sizeof c, true);
}

// Parses the data-source reply once it is complete: cmd, uid, then (id, len16, bytes) x 3.
static bool ancsParse() {
  if (ancsBufN < 5) return false;
  int p = 5;
  char id[48] = "", title[40] = "", msg[110] = "";
  for (int a = 0; a < 3; a++) {
    if (p + 3 > ancsBufN) return false;
    uint8_t att = ancsBuf[p];
    int len = ancsBuf[p + 1] | (ancsBuf[p + 2] << 8);
    if (p + 3 + len > ancsBufN) return false;
    char *dst = att == 0 ? id : (att == 1 ? title : msg);
    int cap = att == 0 ? sizeof id : (att == 1 ? sizeof title : sizeof msg);
    int n = len < cap - 1 ? len : cap - 1;
    memcpy(dst, ancsBuf + p + 3, n);
    dst[n] = 0;
    p += 3 + len;
  }
  uint32_t uid = ancsBuf[1] | (ancsBuf[2] << 8) | (ancsBuf[3] << 16) | ((uint32_t)ancsBuf[4] << 24);
  uint8_t cat = 0, flags = 0;
  for (int i = 0; i < ancsPendN; i++) if (ancsPend[i].uid == uid) { cat = ancsPend[i].cat; flags = ancsPend[i].flags; }
  char app[20];
  appName(id, app, sizeof app);
  if (cat == 1) { callActive = true; callUid = uid; callEnded = false; notifPush(app, title, "is calling", true, true, uid, flags); }
  else if (cat == 2) notifPush(app, title, "missed call", false, true, uid, flags);
  else notifPush(app, title, msg, false, true, uid, flags);
  return true;
}

// From the main loop (service): finish the ANCS setup, then handle events from the phone.
void ancsTick() {
  if (ancsWant) {
    ancsWant = false;
    ancsReady = false;
    ancsCp = nullptr;
    NimBLEClient *c = bleSrv ? bleSrv->getClient(ancsHandle) : nullptr;
    NimBLERemoteService *s = c ? c->getService(ANCS_SVC) : nullptr;
    if (!s) { say("EVT ancs=none"); return; }      // not an iPhone (or notifications not shared)
    NimBLERemoteCharacteristic *ns = s->getCharacteristic(ANCS_NS), *ds = s->getCharacteristic(ANCS_DS);
    ancsCp = s->getCharacteristic(ANCS_CP);
    if (!ns || !ds || !ancsCp) { say("EVT ancs=incomplete"); ancsCp = nullptr; return; }
    auto onDs = [](NimBLERemoteCharacteristic *, uint8_t *d, size_t n, bool) {
      AncsMsg m; m.kind = 2; m.len = n > sizeof m.d ? sizeof m.d : n; memcpy(m.d, d, m.len); xQueueSend(ancsQ, &m, 0);
    };
    auto onNs = [](NimBLERemoteCharacteristic *, uint8_t *d, size_t n, bool) {
      if (n < 8) return;
      AncsMsg m; m.kind = 1; m.len = 8; memcpy(m.d, d, 8); xQueueSend(ancsQ, &m, 0);
    };
    bool ok = ds->subscribe(true, onDs) && ns->subscribe(true, onNs);   // data source first (Apple's rule)
    ancsReady = ok;
    ancsPendN = 0; ancsFetching = false;
    say(ok ? "EVT ancs=ready" : "EVT ancs=subscribe-failed");
    return;
  }
  if (!ancsQ) return;
  AncsMsg m;
  while (xQueueReceive(ancsQ, &m, 0) == pdTRUE) {
    if (m.kind == 1) {
      uint8_t ev = m.d[0], flags = m.d[1], cat = m.d[2];
      uint32_t uid = m.d[4] | (m.d[5] << 8) | (m.d[6] << 16) | ((uint32_t)m.d[7] << 24);
      if (ev == 2) {                                         // removed
        if (callActive && uid == callUid) { callEnded = true; say("EVT call=ended"); }
        continue;
      }
      if (ev != 0 || !notifyOn || !ancsWanted(cat, flags)) continue;
      if (ancsPendN == 6) { memmove(ancsPend, ancsPend + 1, sizeof(AncsPend) * 5); ancsPendN--; }
      ancsPend[ancsPendN++] = {uid, cat, flags};
    } else if (m.kind == 2 && ancsFetching) {
      int n = m.len;
      if (ancsBufN + n > (int)sizeof ancsBuf) n = sizeof ancsBuf - ancsBufN;
      memcpy(ancsBuf + ancsBufN, m.d, n);
      ancsBufN += n;
      if (ancsParse()) {
        ancsFetching = false;
        for (int i = 0; i < ancsPendN; i++) if (ancsPend[i].uid == ancsFetchUid) { memmove(ancsPend + i, ancsPend + i + 1, sizeof(AncsPend) * (ancsPendN - i - 1)); ancsPendN--; break; }
      }
    }
  }
  if (ancsFetching && millis() - ancsFetchAt > 3000) {                      // no answer: give up on that one
    ancsFetching = false;
    for (int i = 0; i < ancsPendN; i++) if (ancsPend[i].uid == ancsFetchUid) { memmove(ancsPend + i, ancsPend + i + 1, sizeof(AncsPend) * (ancsPendN - i - 1)); ancsPendN--; break; }
  }
  if (ancsReady && !ancsFetching && ancsPendN) ancsRequest(ancsPend[0].uid);
}

void ancsLost() { ancsReady = false; ancsCp = nullptr; ancsPendN = 0; ancsFetching = false; if (callActive) callEnded = true; }

// NOTIFY <app>|<title>|<message>   CALL <name> | CALL END   SET notify / notifyall handled in eye_hub.ino
void notifyCommand(const String &cmd, const String &arg) {
  if (cmd == "NOTIFY") {
    int a = arg.indexOf('|'), b = a < 0 ? -1 : arg.indexOf('|', a + 1);
    if (a < 1 || b < 0) { say("ERR use: NOTIFY <app>|<title>|<message>"); return; }
    notifPush(arg.substring(0, a).c_str(), arg.substring(a + 1, b).c_str(), arg.substring(b + 1).c_str(), false, false, 0, 0);
    say("OK notify");
  } else {   // CALL
    if (arg.equalsIgnoreCase("END")) { if (callActive) callEnded = true; say("OK call end"); return; }
    if (!arg.length()) { say("ERR use: CALL <name> | CALL END"); return; }
    callActive = true; callUid = 0; callEnded = false;
    notifPush("Phone", arg.c_str(), "is calling", true, false, 0, 0x18);
    say("OK call");
  }
}

// Shows the waiting notifications one after another. A message: 6 s (tap = next / close). A call: rings until it
// ends; tap = decline, hold = answer (iPhone; for CALL from elsewhere both just close it and report EVT call=...).
void runNotify() {
  while (nqCount) {
    Notif n = nq[nqHead];
    nqHead = (nqHead + 1) % NQ;
    nqCount--;
    String prev = modeStr;
    modeStr = n.call ? "notify:call" : "notify";
    if (!n.call) funSurprise();                          // pet.ino: a quick surprised look first
    evPress = evTap = evHold = evLong = false;
    uint32_t t0 = millis();
    while (true) {
      service();
      touchUpdate();
      evPress = false; evLong = false;
      if (n.call) {
        if (callEnded || !callActive || millis() - t0 > 60000) { say("EVT call=gone"); break; }
        if (take(evTap)) { if (n.ancs) ancsAction(n.uid, false); say("EVT call=declined"); break; }
        if (take(evHold)) { if (n.ancs) ancsAction(n.uid, true); say("EVT call=answered"); break; }
        callScreen(n.app, n.title, millis() - t0);
      } else {
        if (take(evTap) || take(evHold) || millis() - t0 > 6000) break;
        notifScreen(n.app, n.title, n.msg, millis() - t0);
      }
      if (reqMenu || reqGame || reqWifi || reqOta.length() || askPending) break;   // a real command / Claude question takes over
      delay(30);
    }
    if (n.call) { callActive = false; callEnded = false; }
    wakeAt = millis();
    evPress = evTap = evHold = evLong = false;
    modeStr = prev.startsWith("notify") ? "anim" : prev;
  }
  modeStr = "anim";
}

// ---------- Claude Code asks for permission (tools/eyebot_claude.js, PermissionRequest hook) ----------
//   ASK <id>|<tool>|<what>   ->  "Claude asks"  hold = allow, tap = deny, 90 s = no answer
//   ASK CANCEL <id>          ->  closes it (answered on the PC)          reply: EVT ask=<id> allow|deny|timeout|cancel
// Allowing needs a hold on purpose: an accidental tap can only deny.
char askId[12] = "", askTool[24] = "", askWhat[120] = "";
bool askCancel = false;

void askCommand(const String &arg) {
  if (arg.startsWith("CANCEL ")) {
    if (arg.substring(7) == askId) askCancel = true;            // works while it is showing, too
    say("OK ask cancel");
    return;
  }
  int a = arg.indexOf('|'), b = a < 0 ? -1 : arg.indexOf('|', a + 1);
  if (a < 1 || a > 10 || b < 0) { say("ERR use: ASK <id>|<tool>|<what>"); return; }
  if (askPending) say(String("EVT ask=") + askId + " cancel");     // a newer question replaces the old one
  notifClean(arg.c_str(), a, askId, sizeof askId);
  notifClean(arg.c_str() + a + 1, b - a - 1, askTool, sizeof askTool);
  notifClean(arg.c_str() + b + 1, arg.length() - b - 1, askWhat, sizeof askWhat);
  askCancel = false;
  askPending = true;
  markActivity();
  say(String("OK ask ") + askId);
}

void runAsk() {
  askPending = false;
  String id = askId;
  modeStr = "ask";
  say("EVT mode=ask");
  evPress = evTap = evHold = evLong = false;
  uint32_t t0 = millis();
  const char *result = "timeout";
  while (millis() - t0 < 90000) {
    service();
    touchUpdate();
    evPress = evLong = false;
    if (askCancel || askPending) { result = "cancel"; break; }     // answered on the PC, or replaced by a new one
    if (take(evHold)) { result = "allow"; break; }
    if (take(evTap)) { result = "deny"; break; }
    uint32_t press = (tDown && !holdFired) ? (millis() - tDownAt) * 100 / HOLD_MS : 0;
    askScreen(askTool, askWhat, millis() - t0, press);
    delay(30);
  }
  say("EVT ask=" + id + " " + result);
  if (!strcmp(result, "allow")) { display.invertDisplay(true); delay(120); display.invertDisplay(false); }
  wakeAt = millis();
  evPress = evTap = evHold = evLong = false;
  modeStr = "anim";
}
