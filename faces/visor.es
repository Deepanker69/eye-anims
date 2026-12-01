// "Visor" face: a sci-fi robot visor. A light scans left and right with a fading trail, the visor blinks
// shut now and then, a tap makes it look straight at you with two bright eyes, holding the sensor = alert mode.
// Built into the firmware (tools/build_games.py -> firmware/eye_hub/face_visor.h), so it works without Wi-Fi.
title "Visor";
fps 25;

const VX = 6, VY = 18, VW = 116, VH = 28;   // visor frame
const SW = 20;                               // width of the scanning light
var pos, dir, speed, blinkAt, blinkPh, lookEnd, pauseEnd;

fn init() {
  pos = VX + 4; dir = 1; speed = 3;
  blinkAt = 90; blinkPh = 0; lookEnd = 0; pauseEnd = 0;
}

fn dotted(x, y, w, h, step) {               // a faded block: every step-th pixel
  var j = 0;
  while (j < h) {
    var i = (j / 2) % step;
    while (i < w) { pixel(x + i, y + j, 1); i += step; }
    j += 2;
  }
}

fn update() {
  var f = frame(), alert = down();
  if (tap()) lookEnd = f + 50;
  var h = VH;
  if (f >= blinkAt && blinkPh == 0) { blinkPh = 1; blinkAt = f + rnd(80, 160); }
  if (blinkPh > 0) {
    var k = blinkPh;
    if (k > 3) k = 6 - k;
    h = VH - k * 8;
    blinkPh += 1;
    if (blinkPh > 6) blinkPh = 0;
  }
  var top = VY + (VH - h) / 2;
  cls();
  rect(VX - 2, top - 2, VW + 4, h + 4, 1);   // frame
  rect(VX - 1, top - 1, VW + 2, h + 2, 1);
  if (h < 6) return 0;
  if (f < lookEnd) {                          // looking at you: two bright eyes
    var bob = 0;
    if ((f / 6) % 2 == 1) bob = 1;
    frect(VX + 22, top + 5 - bob, 24, h - 10, 1);
    frect(VX + VW - 46, top + 5 - bob, 24, h - 10, 1);
    pixel(VX + 26, top + 8, 0);
    pixel(VX + VW - 42, top + 8, 0);
    return 0;
  }
  if (alert) speed = 7; else speed = 3;
  if (f >= pauseEnd) {
    pos += dir * speed;
    if (pos > VX + VW - SW - 3) { pos = VX + VW - SW - 3; dir = -1; pauseEnd = f + rnd(0, 12); }
    if (pos < VX + 3) { pos = VX + 3; dir = 1; pauseEnd = f + rnd(0, 12); }
  }
  dotted(pos - dir * 18, top + 3, 14, h - 6, 4);   // fading trail behind the light
  dotted(pos - dir * 9, top + 3, 8, h - 6, 2);
  frect(pos, top + 3, SW, h - 6, 1);
  if (alert && (f / 4) % 2 == 0) {
    ctext(54, "! ALERT !", 1);
  } else {
    var d = 0;                                  // status lights under the visor
    while (d < 3) {
      if ((f / 10 + d) % 3 == 0) fcircle(56 + d * 8, 56, 2, 1); else circle(56 + d * 8, 56, 2, 1);
      d += 1;
    }
  }
}
