// Snake: tap to turn clockwise (right). Eat the food to grow. The edges wrap around;
// only running into yourself ends the game.
title "Snake";
fps 30;

const GW = 32, GH = 14;           // grid of 4x4 cells below an 8 px score bar
const CELLS = GW * GH;
var sx[CELLS], sy[CELLS];          // ring buffer of body cells, newest = head
var occ[CELLS];                    // 1 where the body is
var head, length, dir, turns, wait, step, fx, fy, score, grow;

fn cellFree(x, y) { return occ[y * GW + x] == 0; }

fn placeFood() {
  for (var t = 0; t < 60; t++) {
    fx = rnd(0, GW - 1); fy = rnd(0, GH - 1);
    if (cellFree(fx, fy)) return;
  }
  for (var c = 0; c < CELLS; c++) if (occ[c] == 0) { fx = c % GW; fy = c / GW; return; }
}

fn init() {
  for (var c = 0; c < CELLS; c++) occ[c] = 0;
  length = 4; head = 3; dir = 0; turns = 0; score = 0; grow = 0;
  for (var i = 0; i < 4; i++) { sx[i] = 10 + i; sy[i] = 7; occ[7 * GW + 10 + i] = 1; }
  step = 7; wait = step;
  placeFood();
}

fn move() {
  if (turns) { dir = (dir + 1) % 4; turns--; }
  var x = sx[head], y = sy[head];
  if (dir == 0) x++; else if (dir == 1) y++; else if (dir == 2) x--; else y--;
  x = (x + GW) % GW; y = (y + GH) % GH;
  if (grow) grow--;
  else {                                       // tail moves on (before the check, so you may chase your tail)
    var tail = (head - length + 1 + CELLS) % CELLS;
    occ[sy[tail] * GW + sx[tail]] = 0;
    length--;
  }
  if (!cellFree(x, y)) { gameover(score); return; }
  head = (head + 1) % CELLS;
  sx[head] = x; sy[head] = y;
  occ[y * GW + x] = 1;
  length++;
  if (x == fx && y == fy) {
    score++; grow += 2;
    step = max(2, 7 - score / 4);
    placeFood();
  }
}

fn update() {
  if (tap() && turns < 2) turns++;
  wait--;
  if (wait <= 0) { wait = step; move(); }

  cls();
  text(0, 0, "SNAKE", 1);
  num(100, 0, score, 1);
  line(0, 7, 127, 7, 1);
  for (var i = 0; i < length; i++) {
    var c = (head - i + CELLS) % CELLS;
    if (i == 0) frect(sx[c] * 4, 8 + sy[c] * 4, 4, 4, 1);
    else frect(sx[c] * 4, 8 + sy[c] * 4, 3, 3, 1);
  }
  if ((frame() / 4) % 2) rect(fx * 4, 8 + fy * 4, 4, 4, 1); else fcircle(fx * 4 + 1, 9 + fy * 4, 1, 1);
}
