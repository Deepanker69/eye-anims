// ---------- battery (optional: 1-cell LiPo + TP4056 charger) ----------
// Wiring: battery + -> 100 k -> GPIO3 -> 100 k -> GND (halves the voltage for the ADC). Optional: TP4056 "CHRG" pin
// -> GPIO1 (low while charging). Off until enabled with SET battery 1 (an unconnected pin reads noise).
// (Arduino appends this tab after eye_hub.ino: eye_hub.ino only calls the functions here.)

#define BAT_PIN 3
#define BAT_CHG_PIN 1
#define BAT_DIVIDER 2.0f

int batSimMv = 0;                           // serial test hook: BATSIM <mV> (0 = real reading)
int batWarned = 100;

void batInit() {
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
    mv = (int)(sum / 16 * BAT_DIVIDER);
  }
  if (mv < 2500) { batPct = -1; batMv = mv; return; }                // nothing connected
  batMv = (batMv > 2500 && !batSimMv) ? (batMv * 3 + mv) / 4 : mv;   // smoothing (not for the test hook)
  batChg = !batSimMv && digitalRead(BAT_CHG_PIN) == LOW;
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
