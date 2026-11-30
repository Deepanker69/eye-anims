"""Test programs for EyeScript, shared by the offline tests (tests/test_eyescript.py) and the on-board
cross-check (tests/test_eyescript_device.py). Each case runs init() and then `frames` updates with a tap every
`tap` frames; the expected values are what print() must output, in order."""

# (name, source, frames, tap_every, expected prints)
SEMANTICS = [
    # n(x) hides values from the compiler's constant folding, so the VM itself does the arithmetic
    ("arith", """
fn n(x) { return x; }
fn update() {}
fn init() {
  print(n(7) + n(3) * n(2)); print((n(7) + 3) * n(2)); print(n(-7) / n(2)); print(n(-7) % n(2)); print(n(7) % n(-2));
  print(n(2147483647) + n(1)); print(n(-2147483647) - 1 - n(1)); print(n(65536) * n(65536)); print(n(46341) * n(46341));
  print(n(1) << n(31)); print(n(1) << n(32)); print(n(-8) >> n(1)); print(n(-1) >> n(31)); print(n(0x7fffffff)); print(n(0xffffffff));
  print(~n(5)); print(!n(0)); print(!n(7)); print(n(5) & n(3)); print(n(5) | n(3)); print(n(5) ^ n(3));
  var m = n(-2147483647) - 1; var d = n(-1);
  print(m / d); print(m % d); print(-m); print(abs(m));
}""", 0, 0, [13, 20, -3, -1, 1, -2147483648, 2147483647, 0, -2147479015, -2147483648, 1, -4, -1, 2147483647, -1,
             -6, 1, 0, 1, 7, 6, -2147483648, 0, -2147483648, -2147483648]),

    ("compare_logic", """
var calls;
fn side(v) { calls++; return v; }
fn n(x) { return x; }
fn update() {}
fn init() {
  print(n(3) < n(4)); print(n(4) < n(3)); print(n(3) <= n(3)); print(n(3) >= n(4)); print(n(3) == n(3)); print(n(3) != n(3));
  print(n(5) && n(6)); print(n(0) && side(1)); print(calls); print(n(0) || n(9)); print(n(2) || side(1)); print(calls);
  print(n(1) + n(2) == 3 && n(4) > 3 || n(0));
}""", 0, 0, [1, 0, 1, 0, 1, 0, 1, 0, 0, 1, 1, 0, 1]),

    ("control", """
fn update() {}
fn init() {
  var s = 0;
  for (var i = 0; i < 10; i++) { if (i == 2) continue; if (i == 7) break; s += i; }
  print(s);
  var n = 0, k = 100;
  while (k > 1) { if (k % 2 == 0) k /= 2; else k = 3 * k + 1; n++; }
  print(n);
  var t = 0;
  for (var a = 0; a < 4; a++) for (var b = 0; b < 4; b++) { if (b > a) break; t++; }
  print(t);
  if (0) print(111); else if (0) print(222); else print(333);
  for (;;) { t--; if (t < 5) break; }
  print(t);
}""", 0, 0, [19, 25, 10, 333, 4]),

    ("functions", """
fn fib(n) { if (n < 2) return n; return fib(n - 1) + fib(n - 2); }
fn gcd(a, b) { while (b) { var t = b; b = a % b; a = t; } return a; }
fn noret() { var x = 5; }
fn many(a, b, c, d, e, f, g, h) { return a - b + c - d + e - f + g - h; }
fn update() {}
fn init() { print(fib(15)); print(gcd(1071, 462)); print(noret()); print(many(1, 2, 3, 4, 5, 6, 7, 8)); print(later(4)); }
fn later(x) { return x * x; }
""", 0, 0, [610, 21, 0, -4, 16]),

    ("arrays_globals", """
const N = 8;
var g = 40 + 2, h, arr[N], lut[5] = {10, 20, 30};
fn update() {}
fn init() {
  print(g); print(h); print(len(arr)); print(lut[1]); print(lut[4]);
  for (var i = 0; i < len(arr); i++) arr[i] = i * i;
  arr[3] += 100; arr[2]++; arr[1] <<= 4;
  var s = 0;
  for (var i = 0; i < N; i++) s += arr[i];
  print(s); print(arr[3]); print(arr[1]);
}""", 0, 0, [42, 0, 8, 20, 0, 256, 109, 16]),

    ("scoping", """
var x = 1;
fn update() {}
fn init() {
  print(x);
  var x = 2;
  print(x);
  { var x = 3; print(x); }
  print(x);
  for (var i = 0; i < 2; i++) { var y; y += 5; print(y); }
}""", 0, 0, [1, 2, 3, 2, 5, 5]),

    ("math_natives", """
fn update() {}
fn init() {
  print(sin(0)); print(sin(30)); print(sin(90)); print(sin(150)); print(sin(210)); print(sin(-30)); print(sin(720 + 45));
  print(cos(0)); print(cos(60)); print(cos(180)); print(cos(-90)); print(cos(2147483647));
  print(sqrt(0)); print(sqrt(99)); print(sqrt(100)); print(sqrt(-5)); print(sqrt(2147483647));
  print(min(3, -4)); print(max(3, -4)); print(clamp(15, 0, 10)); print(clamp(-5, 0, 10)); print(clamp(5, 0, 10));
  print(hit(0, 0, 10, 10, 9, 9, 5, 5)); print(hit(0, 0, 10, 10, 10, 0, 5, 5));
  print(abs(-9)); print(abs(9));
}""", 0, 0, [0, 512, 1024, 512, -512, -512, 724, 1024, 512, -1024, 0, -616, 0, 9, 10, 0, 46340,
             -4, 3, 10, 0, 5, 1, 0, 9, 9]),

    ("random", """
fn update() {}
fn init() {
  seed(12345);
  for (var i = 0; i < 6; i++) print(rnd(1, 6));
  print(rnd(10, 10)); print(rnd(5, 1) >= 1);
  seed(0); print(rnd(0, 1000000));
  seed(-1); print(rnd(-2147483647 - 1, 2147483647));
}""", 0, 0, None),   # None = compare device with the reference VM only

    ("frames_taps", """
var taps;
fn update() { if (tap()) taps++; if (down()) taps += 100; if (frame() == 10) { print(taps); print(frame()); gameover(taps); } }
""", 50, 3, [404, 10]),

    ("gameover_in_init", """
fn init() { print(1); gameover(77); print(2); }
fn update() { print(3); }
""", 5, 0, [1]),
]

# (name, source, frames, tap, expected error name)
RUNTIME_ERRORS = [
    ("div_zero", "fn update() {} fn init() { var z = 0; print(5 / z); }", 0, 0, "division by zero"),
    ("mod_zero", "fn update() {} fn init() { var z = 0; print(5 % z); }", 0, 0, "division by zero"),
    ("index_hi", "var a[4]; fn update() {} fn init() { var i = 4; a[i] = 1; }", 0, 0, "array index out of range"),
    ("index_neg", "var a[4]; fn update() {} fn init() { var i = -1; print(a[i]); }", 0, 0, "array index out of range"),
    ("recursion", "fn r(n) { return r(n + 1); } fn update() {} fn init() { r(0); }", 0, 0, "calls too deep"),
    ("infinite", "fn update() { while (1) {} }", 3, 0, "too slow (infinite loop?)"),
    ("deep_stack", "fn f(a,b,c,d,e,g,h,i,j,k,l,m,n,o,p) { return f(a,b,c,d,e,g,h,i,j,k,l,m,n,o,p); } fn update() {} "
                   "fn init() { f(1,2,3,4,5,6,7,8,9,10,11,12,13,14,15); }", 0, 0, "stack overflow"),
]

# (name, source, frames, tap) - drawing; the device screen must match the PC renderer exactly
DRAWING = [
    ("shapes", """
fn update() {}
fn init() {
  cls();
  rect(2, 2, 30, 20, 1); frect(5, 5, 10, 10, 1); frect(8, 8, 10, 10, 2);
  circle(50, 15, 12, 1); fcircle(80, 15, 9, 1); fcircle(80, 15, 4, 0); circle(110, 15, 0, 1); fcircle(120, 40, 1, 1);
  line(0, 63, 127, 30, 1); line(10, 30, 10, 60, 1); line(20, 40, 60, 40, 1); line(60, 60, 20, 35, 1); line(30, 63, 40, 30, 2);
  tri(70, 30, 100, 50, 64, 62, 1); ftri(100, 30, 127, 63, 90, 55, 1); ftri(5, 50, 25, 50, 15, 50, 1);
  pixel(127, 0, 1); pixel(-5, 3, 1); pixel(64, 32, 2);
  rect(-10, -10, 20, 20, 2); frect(120, 56, 50, 50, 1); circle(0, 63, 30, 2);
}""", 0, 0),
    ("text_sprites", """
sprite heart(9, 8) = ".##...##." "#########" "#########" "#########" ".#######." "..#####.." "...###..." "....#....";
sprite hex(16, 4) = "f0f0 0ff0 aaaa 5555";
fn update() {}
fn init() {
  cls();
  text(0, 0, "Hello, EyeBot!", 1); num(0, 10, -1234567, 1); text(0, 20, "Big", 2); num(40, 20, 42, 3);
  ctext(48, "centered", 1); text(100, 0, "clipped text", 1); text(-8, 56, "left", 1);
  draw(100, 40, heart, 1); draw(110, 50, heart, 2); draw(-4, 30, hex, 1); draw(60, 10, 99, 1); text(0, 0, 999, 1);
  frect(70, 20, 30, 10, 1); text(72, 21, "inv", 1); print(getpx(70, 20)); print(getpx(71, 0)); print(getpx(-1, 0));
}""", 0, 0),
    ("font", """
fn update() {}
fn init() {
  cls();
  text(0, 0, " !\\"#$%&'()*+,-./0123", 1);
  text(0, 8, "456789:;<=>?@ABCDEFGH", 1);
  text(0, 16, "IJKLMNOPQRSTUVWXYZ[\\\\]", 1);
  text(0, 24, "^_`abcdefghijklmnopqr", 1);
  text(0, 32, "stuvwxyz{|}~", 1);
}""", 0, 0),
    ("animated", """
var x, y, vx = 3, vy = 2;
fn update() {
  cls();
  x += vx; y += vy;
  if (x < 0 || x > 120) vx = -vx;
  if (y < 0 || y > 56) vy = -vy;
  frect(x, y, 8, 8, 1);
  fcircle(64 + sin(frame() * 7) / 40, 32 + cos(frame() * 5) / 60, 6, 2);
  num(0, 0, frame(), 1);
}""", 77, 0),
]

# (name, source, expected substring of the compile error)
COMPILE_ERRORS = [
    ("no_update", "fn init() {}", "needs fn update()"),
    ("unknown_var", "fn update() { q = 1; }", "unknown variable 'q'"),
    ("unknown_fn", "fn update() { zap(); }", "unknown function 'zap'"),
    ("arity", "fn f(a) {} fn update() { f(1, 2); }", "takes 1 argument"),
    ("native_arity", "fn update() { cls(1); }", "cls() takes 0"),
    ("const_assign", "const A = 1; fn update() { A = 2; }", "is a const"),
    ("dup_global", "var a; var a; fn update() {}", "already defined"),
    ("dup_local", "fn update() { var a; var a; }", "already defined here"),
    ("break_outside", "fn update() { break; }", "break outside a loop"),
    ("local_array", "fn update() { var a[3]; }", "arrays must be global"),
    ("array_no_index", "var a[3]; fn update() { print(a); }", "is an array"),
    ("bad_char", "fn update() { $ }", "unexpected character"),
    ("unclosed_str", 'fn update() { text(0, 0, "abc, 1); }', "unclosed string"),
    ("missing_brace", "fn update() { cls();", "missing }"),
    ("const_div0", "const A = 1 / 0; fn update() {}", "division by zero"),
    ("update_params", "fn update(a) {}", "takes no parameters"),
    ("init_calls_user", "fn f() { return 1; } var g = f(); fn update() {}", "cannot call your own functions"),
    ("big_array", "var a[5000]; fn update() {}", "array size"),
    ("sprite_size", 'sprite s(2, 2) = "###"; fn update() {}', "needs 4 pixels"),
    ("title_long", 'title "This title is far too long"; fn update() {}', "title must be"),
    ("fps", "fps 0; fn update() {}", "fps must be 1-60"),
    ("builtin_name", "fn cls() {} fn update() {}", "built-in"),
    ("semicolon", "fn update() { var a = 1 }", "expected ';'"),
]
