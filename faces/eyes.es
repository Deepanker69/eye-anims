// EyeBot's default face: two rounded robot eyes full of life. They blink (fast close, slower open), dart around
// with a little squash & stretch, make tiny eye movements while resting, and the eye on the side they look at
// grows (a 3D feel). Every so often a mood of their own: happy, curious, a look around the room, sleepy,
// suspicious side-eye, thinking (up and away), a wink, shy (looking down, blushing), excited (bouncing,
// sparkles), a little sad, grumpy. A tap = a happy / wink / excited / love reaction, holding = surprised.
// (2 / 3 / 4+ quick taps are giggle / dizzy / purr: those are drawn by the firmware, see pet.ino.)
// Built into the firmware (tools/build_games.py -> firmware/eye_hub/face_eyes.h), so it works without Wi-Fi.
title "Eyes";
fps 30;

const EW = 36, EH = 36, R = 10;     // eye size and corner radius
const LCX = 38, RCX = 90, CY = 32;  // eye centres
const NORMAL = 0, HAPPY = 1, CURIOUS = 2, SLEEPY = 3, ANGRY = 4, LOVE = 5, WINK = 6;
const SUSPICIOUS = 7, SCAN = 8, SAD = 9, THINK = 10, EXCITED = 11, SHY = 12;

var lx, ly, tx, ty;                  // look offset now / target, in 1/8 px
var blinkAt, blinkPhase, doubleBlink;
var lookAt, microAt, mood, moodEnd, moodAt, moodStart;
var happyA, sleepyA, angryA, loveA, surpriseA;   // 0..100, eased toward their target
var winkA, squintA, sadA, thinkA, blushA, exciteA;
var bounce, squash;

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

fn star(cx, cy, s) {                 // a little 4-point twinkle
  if (s <= 0) return 0;
  line(cx - s, cy, cx + s, cy, 1);
  line(cx, cy - s, cx, cy + s, 1);
  if (s > 1) { pixel(cx - 1, cy - 1, 1); pixel(cx + 1, cy - 1, 1); pixel(cx - 1, cy + 1, 1); pixel(cx + 1, cy + 1, 1); }
}

fn blush(cx, cy) {                   // three little strokes on the cheek
  line(cx - 7, cy + 2, cx - 4, cy - 1, 1);
  line(cx - 1, cy + 2, cx + 2, cy - 1, 1);
  line(cx + 5, cy + 2, cx + 8, cy - 1, 1);
}

fn setMood(m, frames) {
  mood = m;
  moodStart = frame();
  moodEnd = frame() + frames;
}

fn pickMood() {                      // weights: mostly friendly, now and then a little attitude
  var m = rnd(0, 99);
  if (m < 20) setMood(HAPPY, rnd(50, 100));
  else if (m < 34) setMood(CURIOUS, rnd(70, 140));
  else if (m < 46) setMood(SCAN, 130);
  else if (m < 56) setMood(SLEEPY, rnd(90, 160));
  else if (m < 64) setMood(SUSPICIOUS, rnd(100, 160));
  else if (m < 72) setMood(THINK, rnd(70, 120));
  else if (m < 79) setMood(WINK, 36);
  else if (m < 86) setMood(SHY, rnd(70, 110));
  else if (m < 92) setMood(EXCITED, rnd(45, 70));
  else if (m < 97) setMood(SAD, rnd(80, 120));
  else setMood(ANGRY, rnd(40, 70));
}

fn init() {
  lx = 0; ly = 0; tx = 0; ty = 0;
  blinkAt = 40; blinkPhase = 0; doubleBlink = 0;
  lookAt = 30; microAt = 20; moodAt = rnd(150, 300);
  mood = NORMAL; moodEnd = 0; moodStart = 0;
  happyA = 0; sleepyA = 0; angryA = 0; loveA = 0; surpriseA = 0;
  winkA = 0; squintA = 0; sadA = 0; thinkA = 0; blushA = 0; exciteA = 0;
  bounce = 0; squash = 0;
}

fn think() {
  var f = frame();
  var e = f - moodStart;
  // where to look: some moods have their own gaze, otherwise wander (often straight ahead) with tiny movements
  if (mood == SCAN) {
    if (e < 38) { tx = -144; ty = -8; } else if (e < 92) { tx = 144; ty = -8; } else { tx = 0; ty = 0; }
  } else if (mood == SUSPICIOUS) {
    if ((e / 55) % 2) tx = 128; else tx = -128;
    ty = 0;
  } else if (mood == THINK) { tx = 104; ty = -64; }
  else if (mood == SHY) { tx = -48; ty = 56; }
  else if (mood == SAD) { tx = 0; ty = 48; }
  else if (mood == EXCITED) {
    tx = 0; ty = 0;
    if (e % 14 == 0) bounce = 10;
  } else if (f >= lookAt) {
    if (rnd(0, 2) == 0) { tx = 0; ty = 0; }
    else { tx = rnd(-15, 15) * 8; ty = rnd(-7, 7) * 8; }
    if (mood == CURIOUS) tx = tx * 3 / 2;
    lookAt = f + rnd(35, 110);
    microAt = f + rnd(12, 25);
  } else if (f >= microAt) {         // micro-saccade: a 1 px flick, the eyes never look frozen
    tx = clamp(tx + rnd(-1, 1) * 8, -136, 136);
    ty = clamp(ty + rnd(-1, 1) * 8, -64, 64);
    microAt = f + rnd(12, 30);
  }
  // blink every few seconds, sometimes twice (not during a wink)
  if (blinkPhase == 0 && f >= blinkAt && mood != WINK) { blinkPhase = 1; doubleBlink = rnd(0, 5) == 0; }
  if (blinkPhase) {
    blinkPhase++;
    if (blinkPhase > 8) {
      blinkPhase = 0;
      if (doubleBlink) { doubleBlink = 0; blinkAt = f + 3; } else blinkAt = f + rnd(60, 170);
    }
  }
  // a mood of its own once in a while
  if (mood == NORMAL && f >= moodAt) {
    pickMood();
    moodAt = f + rnd(300, 650);
  }
  if (mood != NORMAL && f >= moodEnd) { mood = NORMAL; lookAt = f + 10; }
  // a tap: happy most of the time, sometimes a wink, an excited bounce or hearts
  if (tap()) {
    var r = rnd(0, 9);
    bounce = 12;
    if (r < 5) setMood(HAPPY, 50);
    else if (r < 7) setMood(WINK, 36);
    else if (r < 9) setMood(EXCITED, 50);
    else setMood(LOVE, 90);
    tx = 0; ty = 0;
  }
}

// side: -1 left eye, 1 right eye. cut = upper lid in % of the height (thinking / sleepy).
fn eye(cx, cy, w, h, open, side, cut) {
  var hh = max(2, h * open / 100);
  var x = cx - w / 2, y = cy - hh / 2;
  rrect(x, y, w, hh, R, 1);
  // happy: a black circle pushed up from below leaves a "^" shaped eye
  if (happyA) {
    var hr = w * 3 / 4;
    fcircle(cx, cy + hh / 2 + hr - (hh * 60 / 100) * happyA / 100, hr, 0);
  }
  var lid = max(cut, sleepyA / 2);
  if (lid) frect(x - 1, y - 1, w + 2, 1 + hh * lid / 100, 0);
  // suspicious: squint from the top and the bottom
  if (squintA) {
    var q = hh * 22 / 100 * squintA / 100;
    frect(x - 1, y - 1, w + 2, q + 1, 0);
    frect(x - 1, y + hh - q, w + 2, q + 1, 0);
  }
  // angry: lids slant down toward the nose; sad: down toward the outside
  if (angryA) {
    var d = hh * 55 / 100 * angryA / 100;
    if (side < 0) ftri(x - 1, y - 1, x + w + 1, y - 1, x + w + 1, y + d, 0);
    else ftri(x - 1, y - 1, x + w + 1, y - 1, x - 1, y + d, 0);
  }
  if (sadA) {
    var s = hh * 45 / 100 * sadA / 100;
    if (side < 0) ftri(x - 1, y - 1, x + w + 1, y - 1, x - 1, y + s, 0);
    else ftri(x - 1, y - 1, x + w + 1, y - 1, x + w + 1, y + s, 0);
  }
}

fn update() {
  think();
  var f = frame();
  var ox = lx, oy = ly;
  lx += (tx - lx) / 4; ly += (ty - ly) / 4;
  // squash & stretch: a fast glance makes the eyes a bit wider and flatter, then they settle
  squash = ease(squash, min((abs(lx - ox) + abs(ly - oy)) / 8, 8), 2);

  happyA = ease(happyA, (mood == HAPPY || mood == WINK) * 100, 12);
  sleepyA = ease(sleepyA, (mood == SLEEPY) * 100, 5);
  angryA = ease(angryA, (mood == ANGRY) * 100, 10);
  loveA = ease(loveA, (mood == LOVE) * 100, 15);
  surpriseA = ease(surpriseA, down() * 100, 20);
  winkA = ease(winkA, (mood == WINK && f - moodStart < 26) * 100, 25);
  squintA = ease(squintA, (mood == SUSPICIOUS) * 100, 10);
  sadA = ease(sadA, (mood == SAD) * 100, 6);
  thinkA = ease(thinkA, (mood == THINK) * 100, 10);
  blushA = ease(blushA, (mood == SHY) * 100, 8);
  exciteA = ease(exciteA, (mood == EXCITED) * 100, 15);

  var open = 100;
  if (blinkPhase) {                                     // fast close (3 frames), slower open (5 frames)
    if (blinkPhase <= 3) open = max(2, 100 - blinkPhase * 33);
    else open = (blinkPhase - 3) * 20;
  }
  if (mood == SLEEPY) open = open * (70 + sin(f * 4) / 60) / 100;   // drowsy, drifting

  var by = 0;
  if (bounce) { by = -abs(sin(bounce * 30)) * bounce / 2048; bounce--; }
  var breathe = sin(f * 5) / 512;                      // the eyes "breathe" by +-2 px
  var dx = lx / 8, dy = ly / 8 + by;

  // the eye on the side it looks at grows a little (more when curious)
  var grow = clamp(lx / 24, -5, 5);
  if (mood == CURIOUS) grow = clamp(tx / 16, -7, 7);
  var big = surpriseA * 8 / 100 + exciteA * 4 / 100;
  var sq = squash / 2;

  cls();
  if (loveA > 50) {
    var s = 13 + abs(sin(f * 12)) / 340;              // beating hearts
    heart(LCX + dx, CY + dy, s);
    heart(RCX + dx, CY + dy, s);
    return 0;
  }
  var openR = open * (100 - winkA * 95 / 100) / 100;   // wink: the right eye closes
  eye(LCX + dx - grow / 2, CY + dy, EW - grow + big + sq, EH + breathe - grow + big - sq, open, -1, 0);
  eye(RCX + dx - grow / 2, CY + dy, EW + grow + big + sq, EH + breathe + grow + big - sq, openR, 1, thinkA * 35 / 100);
  if (blushA > 40) { blush(LCX + dx, CY + dy + 22); blush(RCX + dx, CY + dy + 22); }
  if (exciteA > 50) {                                  // sparkles twinkling around the eyes
    star(9, 12, (f / 3) % 4);
    star(119, 44, (f / 3 + 2) % 4);
    star(64, 58, (f / 3 + 1) % 4);
  }
}
