# EyeBot cloud games (EyeScript)

Games in this folder live in the cloud, not on the robot. When you pick one (robot menu: **Games**, or the app),
the robot downloads it over Wi-Fi into RAM, checks it, plays it, and forgets it when you quit. A game is usually
under 1 KB, so adding games never needs a firmware update and never uses the robot's flash.

Flappy and Dino stay built into the firmware so there is always something to play without Wi-Fi.

## Add a game in 4 steps

1. Write `games/<id>.es` (id = file name: 1-12 lowercase letters, digits, `-` or `_`).
2. Try it on the PC: `python tools/eyescript.py run games/<id>.es --frames 300 --tap-every 15 --png shot.png`
3. Build the library: `python tools/build_games.py --preview` (writes `docs/games/<id>.eyg`, a preview PNG and `index.json`).
4. Run `python tests/test_eyescript.py` (every game is played for 3000 random frames and must never crash), then commit and push.
   GitHub Pages publishes it, and robots pick it up on their next list refresh (boot, or **RELOAD** in the app).

Optional, with the robot on the USB cable: `python tests/test_eyescript_device.py COM9` runs everything on the real
board and checks the screen matches the PC pixel for pixel.

## How a game runs

```
title "My Game";      // shown on the start screen (max 16 characters, no , or :)
fps 30;               // frames per second, 1-60 (default 30)

fn init() { ... }     // runs when a round starts (also after "tap = again")
fn update() { ... }   // runs every frame: read input, move things, draw the whole screen
```

The robot shows the start screen (title, "tap to start"), then calls `init()` once and `update()` every frame.
Call `gameover(score)` to end the round: the robot shows the score, saves the best score for this game, and offers
"tap = again / hold = quit". Holding the sensor for 2 seconds always quits.

## Language

Integers only (32-bit, wrapping). No floats: use fixed point (store `y * 16` and divide when drawing).

```
const W = 128, SPEED = 3;          // compile-time constants
var score, x = 10, y;              // global variables (start at 0 unless given a value)
var pipes[8];                      // global arrays (max 4096 cells in total), always start at 0
var lut[4] = {1, 2, 4, 8};         // array with initial values
sprite bird(8, 4) = "..####.." ".######." "########" ".#....#.";   // '#' = pixel on

fn add(a, b) { return a + b; }     // functions: up to 15 parameters, return a value (0 if none)

fn update() {
  var i = 0;                       // locals live inside their { block }
  for (var k = 0; k < len(pipes); k++) { pipes[k] += 1; }
  while (i < 10) { i++; if (i == 3) continue; if (i == 8) break; }
  if (x > 100 && !tap()) x = 0; else if (x < 0) x = 100; else x += SPEED;
}
```

Operators: `+ - * / % & | ^ << >> ~ ! == != < <= > >= && ||` (`&&`/`||` short-circuit), assignments
`= += -= *= /= %= &= |= ^= <<= >>=`, and `++` / `--` as statements. `/` and `%` truncate toward zero like C.
Comments: `// ...` and `/* ... */`.

## Built-in functions

Colour: `0` black, `1` white, `2` invert. The screen is 128 x 64, (0,0) top left. Drawing off-screen is safe.

| Function | What it does |
| --- | --- |
| `cls()` | clear the screen |
| `pixel(x, y, c)` | one pixel |
| `line(x0, y0, x1, y1, c)` | line |
| `rect(x, y, w, h, c)` / `frect(...)` | rectangle outline / filled |
| `circle(x, y, r, c)` / `fcircle(...)` | circle outline / filled (r up to 200) |
| `tri(x0, y0, x1, y1, x2, y2, c)` / `ftri(...)` | triangle outline / filled |
| `text(x, y, "words", size)` | text, 6 x 8 pixels per letter at size 1 (size 1-4) |
| `num(x, y, value, size)` | a number |
| `ctext(y, "words", size)` | text centred horizontally |
| `draw(x, y, sprite, c)` | draw a sprite |
| `getpx(x, y)` | 1 if that pixel is lit (handy for collisions) |
| `tap()` | 1 in the frame the sensor was touched |
| `down()` | 1 while the sensor is held |
| `frame()` | frames since the round started (1, 2, 3 ...) |
| `ms()` | milliseconds since the round started |
| `rnd(lo, hi)` | random number lo..hi (inclusive) |
| `seed(n)` | make the random numbers repeatable |
| `sin(deg)` / `cos(deg)` | sine / cosine x 1024 (`sin(30)` = 512) |
| `abs(v)` `min(a, b)` `max(a, b)` `clamp(v, lo, hi)` `sqrt(v)` | maths |
| `hit(ax, ay, aw, ah, bx, by, bw, bh)` | 1 if two rectangles overlap |
| `gameover(score)` | end the round with this score |
| `best()` | this game's best score on this robot |
| `print(v)` | debug output (shows as `EVT print=` over USB / Bluetooth) |
| `len(array)` | array size (worked out when compiling) |

## Limits (enforced by the robot)

| | |
| --- | --- |
| file size | 32 KB (bytecode 24 KB) |
| variables / arrays | 1024 globals, 64 arrays, 4096 array cells |
| functions / strings / sprites | 255 / 256 (64 chars each) / 64 (max 128 x 64) |
| call depth / stack | 32 calls / 256 values |
| speed | 200,000 instructions per `init()` or `update()` call. The robot runs about 3 million per second, so a typical frame uses well under 5% |

A game that breaks a rule at run time (array index out of range, division by zero, endless loop ...) stops with a
"Game error" screen naming the problem; the robot then goes back to the eyes. A damaged or tampered file is
rejected before it runs (size + SHA-256 from the catalog, CRC, and a full check of every instruction).

## Files

| Path | What |
| --- | --- |
| `games/*.es` | game sources (this folder) |
| `tools/eyescript.py` | compiler, reference VM, renderer, disassembler (`run`, `build`, `disasm`) |
| `tools/build_games.py` | builds `docs/games/` + `index.json` (`--check` verifies it is up to date) |
| `tools/glcdfont.bin` | the robot's 5x7 font (from Adafruit GFX, BSD licence), read from the board by the device test |
| `firmware/eye_hub/escript.h/.cpp` | the VM on the robot |
| `docs/games/index.json` | catalog the robot reads: id, title, file, size, sha256, format, minimum firmware |

## Built-in faces

`faces/*.es` are written in the same language but are **built into the firmware** so they work without Wi-Fi.
`faces/eyes.es` is the robot's default face: rounded eyes that blink, look around, change mood (happy, curious,
sleepy, grumpy), get happy on a tap, show hearts after 3 quick taps and go wide while the sensor is held.
A face never calls `gameover()`; `tap()` / `down()` come from the touch sensor. After changing a face run
`python tools/build_games.py` (regenerates `firmware/eye_hub/face_<id>.h`) and rebuild the firmware.
