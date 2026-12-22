// ---------- battery (optional: 1-cell LiPo + TP4056 charger) ----------
// Wiring: battery + -> 100 k -> GPIO3 -> 100 k -> GND (halves the voltage for the ADC). Optional: TP4056 "CHRG" pin
// -> GPIO1 (low while charging). Off until enabled with SET battery 1 (an unconnected pin reads noise).
// (Arduino appends this tab after eye_hub.ino: eye_hub.ino only calls the functions here.)

#define BAT_PIN 3
#define BAT_CHG_PIN 1
#define BAT_DIVIDER 2.0f

int batSimMv = 0;                           // serial test hook: BATSIM <mV> (0 = real reading)
int batWarned = 100;

// Charging without the CHRG wire: plugging the charger in makes the battery voltage jump up (charge current x the
// cell's resistance, ~0.1-0.2 V on a small LiPo) and unplugging makes it drop. History of the smoothed voltage, one
// sample per 2 s reading; ordinary load changes (games, Wi-Fi) move it far less than the threshold.
#define BAT_HIST 30                         // 60 s
#define BAT_STEP_MV 60                      // 10 s average jumped this much within ~20 s = charger plugged in / pulled out
#define BAT_FALL_MV 25                      // falling this much over 60 s = not charging (catches a missed unplug)
int16_t batHist[BAT_HIST];
uint8_t batHistN = 0, batHistAt = 0;
bool batSoftChg = false;

static int batAgo(int samples) { return batHist[(batHistAt + BAT_HIST - samples) % BAT_HIST]; }

// The robot's own current just changed a lot (nap / sleep / wake / game / power mode): the cell voltage springs back
// or sags by tens of mV over the next seconds, which looked like a charger (0.20.0: "charging" when a nap began).
// Start the history again after a 30 s pause, so only jumps that happen without such a change count.
uint32_t batQuietUntil = 0;
void batLoadChanged() {
  batHistN = 0;
  batQuietUntil = millis() + 30000;
  if (!batQuietUntil) batQuietUntil = 1;
}

static void batSoftTick(int mv) {
  if (batQuietUntil) {
    if ((int32_t)(millis() - batQuietUntil) < 0) return;
    batQuietUntil = 0;
  }
  if (batHistN >= 14) {
    // 0.20.1: average of the last 5 readings (10 s) against 5 readings ~20 s earlier; single readings wobble by
    // tens of mV (ADC noise x2 divider, Wi-Fi bursts), and two cells in parallel halve the charger's jump.
    int now5 = mv, old5 = 0;
    for (int i = 1; i <= 4; i++) now5 += batAgo(i);
    for (int i = 10; i <= 14; i++) old5 += batAgo(i);
    int d = now5 / 5 - old5 / 5;
    static uint32_t lastNote = 0;                      // for tuning: how big the steps really are
    if (abs(d) >= 30 && millis() - lastNote > 10000) { lastNote = millis(); say("EVT batstep d=" + String(d) + " mv=" + String(mv)); }
    // 0.20.3: a jump alone is not enough (the reading swings +-60 mV by itself with 2 cells): it must still be up a
    // minute later. A charger keeps pushing the voltage up; the swings fall back within about a minute.
    static uint32_t pendAt = 0;
    static int pendBase = 0;
    if (!batSoftChg) {
      if (!pendAt && d >= BAT_STEP_MV) { pendAt = millis() ? millis() : 1; pendBase = old5 / 5; }
      else if (pendAt && millis() - pendAt >= 60000) {
        if (now5 / 5 >= pendBase + BAT_STEP_MV) batSoftChg = true;
        pendAt = 0;
      }
    } else {
      pendAt = 0;
      if (d <= -BAT_STEP_MV) batSoftChg = false;
    }
  }
  if (batSoftChg && batHistN >= BAT_HIST && batAgo(BAT_HIST) - mv >= BAT_FALL_MV) batSoftChg = false;
  batHist[batHistAt] = (int16_t)mv;
  batHistAt = (batHistAt + 1) % BAT_HIST;
  if (batHistN < BAT_HIST) batHistN++;
}

// Divider resistors are +-5 %: SET batcal <permille> corrects the reading. Reference: while the TP4056 is charging in
// its last phase the cell sits at exactly 4.20 V (0.20.4: one robot read 4116 there -> batcal 1020).
int batCal = 1000;
int batCalValue() { return batCal; }
void batSetCal(int v) {
  batCal = constrain(v, 900, 1100);
  prefs.putInt("batcal", batCal);
  batMv = 0;                                          // no smoothing across the change
  batLoadChanged();
  say("OK batcal " + String(batCal));
}

void batInit() {
  batCal = constrain(prefs.getInt("batcal", 1000), 900, 1100);
  batOn = prefs.getBool("battery", false);
  batShow = prefs.getBool("batshow", true);
  if (batOn) { pinMode(BAT_PIN, INPUT); pinMode(BAT_CHG_PIN, INPUT_PULLUP); analogSetPinAttenuation(BAT_PIN, ADC_11db); }
}

int batPercent(int mv) {   // resting LiPo voltage -> charge %, linear between the points
  static const int V[] = {4200, 4100, 4000, 3900, 3800, 3750, 3700, 3650, 3600, 3500, 3300};
  static const int P[] = {100, 90, 80, 65, 50, 40, 30, 20, 12, 5, 0};
  if (mv >= V[0]) return 100;
  for (int i = 1; i < 11; i++)
    if (mv >= V[i]) return P[i] + (P[i - 1] - P[i]) * (mv - V[i]) / (V[i - 1] - V[i]);
  return 0;
}

// From service(): read every 2 s, smooth, warn once at 15 % and 5 %.
void batTick() {
  static uint32_t last = 0;
  if (!batOn || (last && millis() - last < 2000)) return;
  last = millis() ? millis() : 1;
  int mv;
  if (batSimMv) mv = batSimMv;
  else {
    uint32_t sum = 0;
    for (int i = 0; i < 16; i++) sum += analogReadMilliVolts(BAT_PIN);
    mv = (int)(sum / 16 * BAT_DIVIDER * batCal / 1000);
  }
  if (mv < 2500) { batPct = -1; batMv = mv; return; }                // nothing connected
  batMv = (batMv > 2500 && !batSimMv) ? (batMv * 3 + mv) / 4 : mv;   // smoothing (not for the test hook)
  if (!batSimMv) batSoftTick(batMv);
  bool was = batChg;
  batChg = !batSimMv && (digitalRead(BAT_CHG_PIN) == LOW || batSoftChg);   // the CHRG wire, or the voltage jump
  if (batChg != was) {
    say(String("EVT charging=") + (batChg ? 1 : 0) + " mv=" + String(batMv));
    if (batChg) funCharging();                           // pet.ino: eating!
  }
  int p = batPercent(batMv);
  batPct = p;
  if (!batChg && batPct <= 5 && batWarned > 5) { batWarned = 5; notifPush("Battery", "Battery almost empty", "please charge me!", false, false, 0, 0); }
  else if (!batChg && batPct <= 15 && batWarned > 15) { batWarned = 15; notifPush("Battery", "Battery low", (String(batPct) + "% left").c_str(), false, false, 0, 0); }
  if (batChg || batPct > 25) batWarned = 100;
}

void batCommand(const String &cmd, const String &arg) {   // BATSIM <mV> (serial-only test hook)
  batSimMv = constrain(arg.toInt(), 0, 5000);
  say("OK batsim " + String(batSimMv));
}

String batStatus() { return batPct < 0 ? String("-1") : String(batPct); }

// Battery icon with the % (21 x 9) at (x, y) on the eyes; blinks when low. SET batshow 0 = only when low / charging.
void batOverlay(int x, int y) {
  if (!batOn || batPct < 0) return;
  if (!batShow && batPct > 20 && !batChg) return;
  if (batPct <= 15 && !batChg && (millis() / 500) % 2) return;
  batteryIcon(x, y, batPct, batChg);
}
