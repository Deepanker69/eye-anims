// Stack: a block slides from side to side. Tap to drop it on the tower.
// Whatever hangs over the edge falls off, so the blocks get narrower. Drop it exactly on top for a PERFECT.
title "Stack";
fps 30;

const BH = 6;          // block height in pixels
const BASEY = 58;      // screen y of the base block when the camera is at 0
const RING = 16;       // only the last levels are ever on screen
var bx[RING], bw[RING];
var level, curX, curW, dir, speed, camera;
var fallX, fallW, fallY, perfect;

fn init() {
  bx[0] = 34; bw[0] = 60;
  level = 1;
  curW = 60; curX = 0; dir = 1; speed = 2;
  camera = 0; fallW = 0; perfect = 0;
}

fn blockY(l) { return BASEY - l * BH + camera; }

fn place() {
  var px = bx[(level - 1) % RING], pw = bw[(level - 1) % RING];
  if (abs(curX - px) <= 1) { curX = px; }          // close enough: snap = perfect drop
  var l = max(curX, px), r = min(curX + curW, px + pw);
  if (r <= l) { gameover(level - 1); return; }    // missed the tower completely
  fallW = 0;
  if (curX < l) { fallX = curX; fallW = l - curX; }
  if (curX + curW > r) { fallX = r; fallW = curX + curW - r; }
  if (fallW) fallY = blockY(level); else perfect = 20;
  bx[level % RING] = l; bw[level % RING] = r - l;
  level++;
  curW = r - l;
  speed = min(2 + level / 6, 6);
  if (dir > 0) curX = 0; else curX = 128 - curW;  // the next block comes in from the side it was heading to
}

fn update() {
  curX += dir * speed;
  if (curX + curW > 128) { curX = 128 - curW; dir = -1; }
  if (curX < 0) { curX = 0; dir = 1; }
  if (tap()) place();
  if (level == 0) return;
  var want = max(level * BH - 36, 0);              // keep the top of the tower around y = 22
  if (camera < want) camera++;

  cls();
  for (var l = max(0, level - 10); l < level; l++) {
    var y = blockY(l);
    if (y < 64) frect(bx[l % RING], y, bw[l % RING], BH - 1, 1);
  }
  frect(curX, blockY(level), curW, BH - 1, 1);
  if (fallW) {
    rect(fallX, fallY, fallW, BH - 1, 1);
    fallY += 3;
    if (fallY > 64) fallW = 0;
  }
  num(0, 0, level - 1, 1);
  if (perfect) { perfect--; ctext(0, "PERFECT!", 1); }
}
