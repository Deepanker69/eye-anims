// ---------- Claude usage (5-hour session + weekly limits), up to 3 computers / accounts ----------
// Sent by the EyeBot script on each computer (docs/claude/eyebot.js: Claude Code status line -> internet link):
//   CLAUDE <session %> <session resets, unix s> <week %> <week resets, unix s> [computer name]   (-1 = unknown)
// The "Claude" menu screen shows one computer at a time (tap = next, hold = back); at 80 % and 95 % of a session
// a notification pops up. Older firmware/scripts without a name count as "PC".
// (Arduino appends this tab after eye_hub.ino: eye_hub.ino only calls the functions here.)

#define CLAUDE_SRC 3
struct ClaudeSrc {
  char name[13];
  int h5, d7;
  uint32_t h5r, d7r, at;            // at: millis() of the last update (0 = empty slot)
  int alerted;                      // highest alert already shown for this 5-hour window (80, 95)
};
ClaudeSrc csrc[CLAUDE_SRC];

static int claudeSlot(const char *name) {   // existing slot for this name, else empty, else the oldest
  int empty = -1, oldest = 0;
  for (int i = 0; i < CLAUDE_SRC; i++) {
    if (csrc[i].at && !strcmp(csrc[i].name, name)) return i;
    if (!csrc[i].at && empty < 0) empty = i;
    if (csrc[i].at && csrc[i].at < csrc[oldest].at) oldest = i;
  }
  if (empty >= 0) { memset(&csrc[empty], 0, sizeof(ClaudeSrc)); return empty; }
  memset(&csrc[oldest], 0, sizeof(ClaudeSrc));
  return oldest;
}

void claudeCommand(const String &arg) {
  long h5 = -1, h5r = 0, d7 = -1, d7r = 0;
  char nm[32] = "";
  int n = sscanf(arg.c_str(), "%ld %ld %ld %ld %31s", &h5, &h5r, &d7, &d7r, nm);
  if (n < 1 || h5 < -1 || h5 > 100 || d7 < -1 || d7 > 100) {
    say("ERR use: CLAUDE <session %> <resets> <week %> <resets> [name]");
    return;
  }
  char name[13];
  notifClean(nm[0] ? nm : "PC", strlen(nm[0] ? nm : "PC"), name, sizeof name);
  if (!name[0]) strcpy(name, "PC");
  ClaudeSrc &c = csrc[claudeSlot(name)];
  if ((uint32_t)h5r != c.h5r && h5 < 80) c.alerted = 0;      // a new 5-hour window started
  strcpy(c.name, name);
  c.h5 = h5; c.h5r = h5r; c.d7 = d7; c.d7r = d7r;
  c.at = millis() ? millis() : 1;
  say("OK claude " + String(h5) + " " + String(d7) + " " + name);
  int level = h5 >= 95 ? 95 : (h5 >= 80 ? 80 : 0);
  if (level > c.alerted) {
    c.alerted = level;
    String when = claudeResetText(c.h5r);
    notifPush("Claude", (String(name) + ": session " + h5 + "%").c_str(), when.length() ? ("resets " + when).c_str() : "", false, false, 0, 0);
  }
}

String claudeResetText(uint32_t epoch) {   // "6:30 pm" (today) or "Tue 9:00 am"
  if (!epoch || !timeOk()) return "";
  time_t t = epoch, now = time(nullptr);
  struct tm a, b;
  localtime_r(&t, &a);
  localtime_r(&now, &b);
  char buf[20];
  int h = a.tm_hour % 12 ? a.tm_hour % 12 : 12;
  if (a.tm_yday == b.tm_yday && a.tm_year == b.tm_year) snprintf(buf, sizeof buf, "%d:%02d %s", h, a.tm_min, a.tm_hour < 12 ? "am" : "pm");
  else {
    static const char *const D[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
    snprintf(buf, sizeof buf, "%s %d:%02d %s", D[a.tm_wday], h, a.tm_min, a.tm_hour < 12 ? "am" : "pm");
  }
  return String(buf);
}

static int claudeNewest() {
  int k = -1;
  for (int i = 0; i < CLAUDE_SRC; i++) if (csrc[i].at && (k < 0 || csrc[i].at > csrc[k].at)) k = i;
  return k;
}

// A Claude session on a linked PC sent usage in the last 10 minutes (someone is working: approvals may come).
bool claudeBusy() {
  for (int i = 0; i < CLAUDE_SRC; i++) if (csrc[i].at && millis() - csrc[i].at < 600000UL) return true;
  return false;
}

// STATUS: claude=<session>,<week>,<age s>,<name> of the newest source (or "-"), claudes=<how many>
String claudeStatus() {
  int k = claudeNewest(), n = 0;
  for (int i = 0; i < CLAUDE_SRC; i++) if (csrc[i].at) n++;
  if (k < 0) return "- claudes=0";
  const ClaudeSrc &c = csrc[k];
  return String(c.h5) + "," + String(c.d7) + "," + String((millis() - c.at) / 1000) + "," + c.name + " claudes=" + String(n);
}

// The "Claude" screen: newest computer first; tap = next computer (or back when there is only one), hold = back.
void runClaude() {
  modeStr = "claude";
  say("EVT mode=claude");
  evPress = evTap = evHold = evLong = false;
  int order[CLAUDE_SRC], n = 0;
  for (int i = 0; i < CLAUDE_SRC; i++) if (csrc[i].at) order[n++] = i;
  for (int a = 0; a < n; a++)                                  // newest first
    for (int b = a + 1; b < n; b++) if (csrc[order[b]].at > csrc[order[a]].at) { int t = order[a]; order[a] = order[b]; order[b] = t; }
  int page = 0;
  uint32_t t0 = millis();
  while (millis() - t0 < 15000) {
    service();
    touchUpdate();
    evPress = evLong = false;
    if (take(evHold) || pendingRequest()) break;
    if (take(evTap)) {
      if (page + 1 >= n) break;
      page++;
      t0 = millis();
      say("EVT claude_page=" + String(page));
    }
    if (n == 0) claudeScreen("", -1, "", -1, "", false, 0, 0, 0);
    else {
      const ClaudeSrc &c = csrc[order[page]];
      claudeScreen(c.name, c.h5, claudeResetText(c.h5r).c_str(), c.d7, claudeResetText(c.d7r).c_str(), true, (millis() - c.at) / 1000, page, n);
    }
    delay(100);
  }
  modeStr = "anim";
}
