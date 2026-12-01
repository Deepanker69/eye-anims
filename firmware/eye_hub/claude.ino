// ---------- Claude usage (5-hour session + weekly limits) ----------
// Sent by tools/claude_statusline.js on the owner's PC (Claude Code status line -> internet link):
//   CLAUDE <session %> <session resets, unix s> <week %> <week resets, unix s>     (-1 = unknown)
// Shown on the "Claude" menu screen; at 80 % and 95 % of the session a notification pops up.
// (Arduino appends this tab after eye_hub.ino: eye_hub.ino only calls the functions here.)

int claudeH5 = -1, claudeD7 = -1;
uint32_t claudeH5Reset = 0, claudeD7Reset = 0, claudeAt = 0;   // claudeAt: millis() of the last update (0 = never)
int claudeAlerted = 0;                                         // highest alert level already shown (80, 95)

void claudeCommand(const String &arg) {
  long h5 = -1, h5r = 0, d7 = -1, d7r = 0;
  if (sscanf(arg.c_str(), "%ld %ld %ld %ld", &h5, &h5r, &d7, &d7r) < 1 || h5 < -1 || h5 > 100 || d7 < -1 || d7 > 100) {
    say("ERR use: CLAUDE <session %> <resets> <week %> <resets>");
    return;
  }
  if (h5r != (long)claudeH5Reset && h5 < 80) claudeAlerted = 0;   // a new 5-hour window started
  claudeH5 = h5; claudeH5Reset = h5r; claudeD7 = d7; claudeD7Reset = d7r;
  claudeAt = millis() ? millis() : 1;
  say("OK claude " + String(h5) + " " + String(d7));
  int level = h5 >= 95 ? 95 : (h5 >= 80 ? 80 : 0);
  if (level > claudeAlerted) {
    claudeAlerted = level;
    String when = claudeResetText(claudeH5Reset);
    notifPush("Claude", (String("Session ") + h5 + "% used").c_str(), when.length() ? ("resets " + when).c_str() : "", false, false, 0, 0);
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

String claudeStatus() {   // for STATUS: claude=<session>,<week>,<age s>  (or "-")
  if (!claudeAt) return "-";
  return String(claudeH5) + "," + String(claudeD7) + "," + String((millis() - claudeAt) / 1000);
}

// The "Claude" screen: two bars and reset times. Tap / hold / 15 s = back.
void runClaude() {
  modeStr = "claude";
  say("EVT mode=claude");
  evPress = evTap = evHold = evLong = false;
  uint32_t t0 = millis();
  while (millis() - t0 < 15000) {
    service();
    touchUpdate();
    evPress = evLong = false;
    if (take(evTap) || take(evHold) || pendingRequest()) break;
    uint32_t age = claudeAt ? (millis() - claudeAt) / 1000 : 0;
    claudeScreen(claudeH5, claudeResetText(claudeH5Reset).c_str(), claudeD7, claudeResetText(claudeD7Reset).c_str(), claudeAt != 0, age);
    delay(100);
  }
  modeStr = "anim";
}
