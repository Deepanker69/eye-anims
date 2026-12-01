// "Cute" face: big round eyes with shiny pupils that wander around, blink, get sleepy now and then,
// squeeze into happy ^ ^ arcs on a tap and go starry-eyed while the sensor is held.
// Built into the firmware (tools/build_games.py -> firmware/eye_hub/face_cute.h), so it works without Wi-Fi.
title "Cute";
fps 25;                              // 25 fps is smooth for eyes and lighter on the battery than 30

const LCX = 36, RCX = 92, CY = 32, ER = 22, PR = 10;
var lx, ly, tx, ty;                  // pupil offset now / target, in 1/8 px
var lookAt, blinkAt, blinkPh, happyEnd, sleepyEnd, sleepyAt;

fn init() {
  lx = 0; ly = 0; tx = 0; ty = 0;
  lookAt = 20; blinkAt = 60; blinkPh = 0;
  happyEnd = 0; sleepyEnd = 0; sleepyAt = rnd(500, 900);
}

fn eye(cx, cy, lid, wow) {
  fcircle(cx, cy, ER, 1);
  var px = cx + lx / 8, py = cy + ly / 8, r = PR;
  if (wow) r = PR + 3;
  fcircle(px, py, r, 0);
  fcircle(px - 4, py - 4, 3, 1);     // shine
  pixel(px + 3, py + 3, 1);
  pixel(px + 4, py + 3, 1);
  if (wow) {                         // a little star in each pupil
    line(px - 2, py, px + 2, py, 1);
    line(px, py - 2, px, py + 2, 1);
  }
  if (lid > 0) {                     // eyelids: top and bottom close toward the middle
    frect(cx - ER - 1, cy - ER - 1, ER * 2 + 3, lid, 0);
    frect(cx - ER - 1, cy + ER + 2 - lid, ER * 2 + 3, lid, 0);
  }
}

fn happyEye(cx, cy) {                // ^ shaped arc
  fcircle(cx, cy + 4, ER - 2, 1);
  fcircle(cx, cy + 14, ER - 2, 0);
  frect(cx - ER, cy + 10, ER * 2 + 1, 30, 0);
}

fn update() {
  var f = frame();
  if (tap()) { happyEnd = f + 38; sleepyEnd = 0; }
  if (f >= lookAt) {                 // look somewhere new
    tx = rnd(-9, 9) * 8; ty = rnd(-6, 6) * 8;
    if (rnd(0, 3) == 0) { tx = 0; ty = 0; }
    lookAt = f + rnd(25, 75);
  }
  lx += (tx - lx) / 4;               // smooth glide
  ly += (ty - ly) / 4;
  if (f >= sleepyAt) { sleepyEnd = f + 75; sleepyAt = f + rnd(700, 1400); }
  if (f >= blinkAt && blinkPh == 0) { blinkPh = 1; blinkAt = f + rnd(60, 130); }
  var lid = 0;
  if (blinkPh > 0) {                 // 1..8: close then open
    var k = blinkPh;
    if (k > 4) k = 8 - k;
    lid = k * 6;
    blinkPh += 1;
    if (blinkPh > 8) blinkPh = 0;
  }
  if (f < sleepyEnd && lid < 14) lid = 14;
  var bob = 0;
  if ((f / 40) % 2 == 1) bob = 1;    // slow breathing
  cls();
  if (f < happyEnd) {
    happyEye(LCX, CY + bob);
    happyEye(RCX, CY + bob);
    fcircle(LCX - 20, CY + 16, 3, 2);   // rosy cheeks (inverted dots)
    fcircle(RCX + 20, CY + 16, 3, 2);
    return 0;
  }
  var wow = down();
  eye(LCX, CY + bob, lid, wow);
  eye(RCX, CY + bob, lid, wow);
}
