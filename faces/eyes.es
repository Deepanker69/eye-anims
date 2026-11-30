// EyeBot's default face: two rounded robot eyes that blink, look around and change mood on their own,
// and react to the touch sensor (tap = happy, 3 quick taps = love, holding = surprised).
// Built into the firmware (tools/build_games.py -> firmware/eye_hub/face_eyes.h), so it works without Wi-Fi.
title "Eyes";
fps 30;

const EW = 36, EH = 36, R = 10;     // eye size and corner radius
const LCX = 38, RCX = 90, CY = 32;  // eye centres
const NORMAL = 0, HAPPY = 1, CURIOUS = 2, SLEEPY = 3, ANGRY = 4, LOVE = 5;

var lx, ly, tx, ty;                  // look offset now / target, in 1/8 px
var blinkAt, blinkPhase, doubleBlink;
var lookAt, mood, moodEnd, moodAt;
var happyA, sleepyA, angryA, loveA, surpriseA;   // 0..100, eased toward their target
var bounce, taps, tapWindow;

fn rrect(x, y, w, h, r, c) {         // filled rounded rectangle
  if (w <= 0 || h <= 0) return 0;
  r = min(r, min(w, h) / 2);
  frect(x + r, y, w - 2 * r, h, c);
  frect(x, y + r, r, h - 2 * r, c);
  frect(x + w - r, y + r, r, h - 2 * r, c);
  fcircle(x + r, y + r, r, c);
  fcircle(x + w - r - 1, y + r, r, c);
  fcircle(x + r, y + h - r - 1, r, c);
  fcircle(x + w - r - 1, y + h - r - 1, r, c);
}

fn ease(v, target, speed) {
  if (v < target) return min(target, v + speed);
  return max(target, v - speed);
}

fn heart(cx, cy, s) {                // s = size in px (about the width / 2)
  fcircle(cx - s / 2, cy - s / 4, s / 2 + 1, 1);
  fcircle(cx + s / 2, cy - s / 4, s / 2 + 1, 1);
  ftri(cx - s - 1, cy - s / 8, cx + s + 1, cy - s / 8, cx, cy + s, 1);
}

fn setMood(m, frames) {
  mood = m;
  moodEnd = frame() + frames;
}

fn init() {
  lx = 0; ly = 0; tx = 0; ty = 0;
  blinkAt = 40; blinkPhase = 0;
  lookAt = 30; moodAt = rnd(200, 400);
  mood = NORMAL; moodEnd = 0;
  happyA = 0; sleepyA = 0; angryA = 0; loveA = 0; surpriseA = 0;
  bounce = 0; taps = 0; tapWindow = 0;
}

fn think() {
  var f = frame();
  // look somewhere new now and then (often straight ahead)
  if (f >= lookAt) {
    if (rnd(0, 2) == 0) { tx = 0; ty = 0; }
    else { tx = rnd(-15, 15) * 8; ty = rnd(-7, 7) * 8; }
    if (mood == CURIOUS) tx = tx * 3 / 2;
    lookAt = f + rnd(35, 110);
  }
  // blink every few seconds, sometimes twice
  if (blinkPhase == 0 && f >= blinkAt) { blinkPhase = 1; doubleBlink = rnd(0, 5) == 0; }
  if (blinkPhase) {
    blinkPhase++;
    if (blinkPhase > 9) {
      blinkPhase = 0;
      if (doubleBlink) { doubleBlink = 0; blinkAt = f + 3; } else blinkAt = f + rnd(60, 170);
    }
  }
  // a mood of its own once in a while
  if (mood == NORMAL && f >= moodAt) {
    var m = rnd(0, 9);
    if (m < 4) setMood(HAPPY, rnd(50, 100));
    else if (m < 7) setMood(CURIOUS, rnd(70, 140));
    else if (m < 9) setMood(SLEEPY, rnd(90, 160));
    else setMood(ANGRY, rnd(40, 70));
    moodAt = f + rnd(350, 750);
  }
  if (mood != NORMAL && f >= moodEnd) mood = NORMAL;
  // touch
  if (tapWindow) tapWindow--; else taps = 0;
  if (tap()) {
    taps++; tapWindow = 45; bounce = 12;
    if (mood == LOVE) moodEnd = frame() + 110;          // more taps keep the hearts going
    else if (taps >= 3) { setMood(LOVE, 110); taps = 0; }
    else setMood(HAPPY, 50);
    tx = 0; ty = 0;
  }
}

fn eye(cx, cy, w, h, open, side) {   // side: -1 left eye, 1 right eye
  var hh = max(2, h * open / 100);
  var x = cx - w / 2, y = cy - hh / 2;
  rrect(x, y, w, hh, R, 1);
  // happy: a black circle pushed up from below leaves a "^" shaped eye
  if (happyA) {
    var hr = w * 3 / 4;
    fcircle(cx, cy + hh / 2 + hr - (hh * 60 / 100) * happyA / 100, hr, 0);
  }
  // sleepy: heavy upper lid
  if (sleepyA) frect(x - 1, y - 1, w + 2, 1 + hh * 50 / 100 * sleepyA / 100, 0);
  // angry: lids slant down toward the nose
  if (angryA) {
    var d = hh * 55 / 100 * angryA / 100;
    if (side < 0) ftri(x - 1, y - 1, x + w + 1, y - 1, x + w + 1, y + d, 0);
    else ftri(x - 1, y - 1, x + w + 1, y - 1, x - 1, y + d, 0);
  }
}

fn update() {
  think();
  var f = frame();
  lx += (tx - lx) / 4; ly += (ty - ly) / 4;
  var target = 0;
  happyA = ease(happyA, (mood == HAPPY) * 100, 12);
  sleepyA = ease(sleepyA, (mood == SLEEPY) * 100, 5);
  angryA = ease(angryA, (mood == ANGRY) * 100, 10);
  loveA = ease(loveA, (mood == LOVE) * 100, 15);
  surpriseA = ease(surpriseA, down() * 100, 20);

  var open = 100;
  if (blinkPhase) open = abs(blinkPhase - 5) * 22 + 2;   // 100 -> 2 -> 100
  if (mood == SLEEPY) open = open * (70 + sin(f * 4) / 60) / 100;   // drowsy, drifting

  var by = 0;
  if (bounce) { by = -abs(sin(bounce * 30)) * bounce / 2048; bounce--; }
  var breathe = sin(f * 5) / 512;                      // the eyes "breathe" by +-2 px
  var dx = lx / 8, dy = ly / 8 + by;

  // curious: the eye on the side you look at grows, the other shrinks
  var grow = 0;
  if (mood == CURIOUS) grow = clamp(tx / 16, -6, 6);
  var big = surpriseA * 8 / 100;

  cls();
  if (loveA > 50) {
    var s = 13 + abs(sin(f * 12)) / 340;              // beating hearts
    heart(LCX + dx, CY + dy, s);
    heart(RCX + dx, CY + dy, s);
    return 0;
  }
  eye(LCX + dx - grow / 2, CY + dy, EW - grow + big, EH + breathe - grow + big, open, -1);
  eye(RCX + dx - grow / 2, CY + dy, EW + grow + big, EH + breathe + grow + big, open, 1);
}
