// Heli Cave: hold the sensor to fly up, let go to drop. Stay inside the cave and dodge the rocks.
// The cave gets narrower the further you fly.
title "Heli Cave";
fps 30;

const COLS = 34;          // cave columns of 4 px (one more than the screen, for scrolling)
const HX = 20;            // helicopter x
const HW = 10, HH = 6;    // helicopter size
var top[COLS], bot[COLS], rock[COLS];   // ring buffer, rock = y of a rock in that column (0 = none)
var first, sub, y, vy, dist, center, sinceRock;

sprite heli(10, 6) =        // faces right, tail rotor on the left
  ".#########"
  ".....#...."
  "#..######."
  "##.#######"
  "#..######."
  "....#..#..";

fn newColumn(i) {
  var gap = max(24, 46 - dist / 120);
  center = clamp(center + rnd(-3, 3), 8 + gap / 2, 56 - gap / 2);
  top[i] = center - gap / 2;
  bot[i] = center + gap / 2;
  rock[i] = 0;
  sinceRock++;
  if (dist > 200 && sinceRock > 14 && rnd(0, 6) == 0) {
    rock[i] = rnd(top[i] + 2, bot[i] - 12);
    sinceRock = 0;
  }
}

fn init() {
  center = 32; dist = 0; sinceRock = 0;
  for (var i = 0; i < COLS; i++) { top[i] = 9; bot[i] = 55; rock[i] = 0; }
  first = 0; sub = 0;
  y = 28 * 16; vy = 0;               // y in 1/16 pixels
}

fn update() {
  if (down()) vy -= 9; else vy += 6;
  vy = clamp(vy, -40, 40);
  y += vy;
  dist++;

  sub += 2;                           // scroll 2 px per frame
  if (sub >= 4) {
    sub -= 4;
    newColumn(first);
    first = (first + 1) % COLS;
  }

  cls();
  var hy = y / 16;
  var dead = hy < 0 || hy + HH > 64;
  for (var i = 0; i < COLS; i++) {
    var c = (first + i) % COLS, x = i * 4 - sub;
    frect(x, 0, 4, top[c], 1);
    frect(x, bot[c], 4, 64 - bot[c], 1);
    if (rock[c]) frect(x, rock[c], 4, 10, 1);
    if (x + 4 > HX && x < HX + HW) {
      if (hy < top[c] || hy + HH > bot[c]) dead = 1;
      if (rock[c] && hit(HX, hy, HW, HH, x, rock[c], 4, 10)) dead = 1;
    }
  }
  draw(HX, hy, heli, 2);
  if ((frame() / 2) % 2) line(HX + 2, hy, HX + 9, hy, 2);   // spinning rotor
  frect(0, 0, 26, 9, 0);
  num(1, 1, dist / 10, 1);
  if (dead) gameover(dist / 10);
}
