#!/usr/bin/env python3
"""
EyeBot animation pack generator: draws every animation in code (128x64, 1-bit), encodes the .anim files and updates the index.

  python tools/make_pack.py            # (re)generate all animations into docs/anims + docs/index.txt
  python tools/make_pack.py --sheet    # also write a contact sheet PNG (tools/pack_preview.png) to eyeball the result
  python tools/make_pack.py --only love happy

Drawing happens at 4x size and is shrunk, so shapes are smooth. All motion is keyframed with easing.
"""
import math
import sys
from pathlib import Path

from PIL import Image, ImageDraw

sys.path.insert(0, str(Path(__file__).resolve().parent))
import convert  # noqa: E402

W, H, SS = 128, 64, 4
TAU = math.tau


# ------------------------------------------------------------------ helpers
def S(v):
    return v * SS


def LW(v):
    return max(1, int(round(v * SS)))


def new():
    img = Image.new("L", (W * SS, H * SS), 0)
    return img, ImageDraw.Draw(img)


def to_bits(img):
    small = img.resize((W, H), Image.BOX)
    return small.point(lambda v: 255 if v >= 112 else 0).convert("1", dither=Image.NONE).tobytes()


def ease(t):
    t = max(0.0, min(1.0, t))
    return t * t * (3 - 2 * t)


def lerp(a, b, t):
    return a + (b - a) * t


def track(keys, f):
    """keys: [(frame, value)] sorted. value float or dict of floats. Eased interpolation between keys."""
    if f <= keys[0][0]:
        return keys[0][1]
    for (f0, v0), (f1, v1) in zip(keys, keys[1:]):
        if f0 <= f <= f1:
            t = ease((f - f0) / max(1, f1 - f0))
            if isinstance(v0, dict):
                return {k: lerp(v0[k], v1[k], t) for k in v0}
            return lerp(v0, v1, t)
    return keys[-1][1]


BASE = dict(w=34, h=38, r=11, dx=0, dy=0, to=0, ti=0, bo=0, bi=0, happy=0.0)


def pose(**kw):
    p = dict(BASE)
    p.update(kw)
    return p


def mix(a, b, t):
    return {k: lerp(a[k], b[k], t) for k in a}


def ptrack(keys, f):
    return track([(fr, p) for fr, p in keys], f)


LEFT, RIGHT = (34, 32), (94, 32)


def draw_eye(d, c, p, side):
    """Rounded-rectangle robot eye. side = -1 left eye, +1 right eye (decides which lid corner is 'outer')."""
    cx, cy = c
    w, h = max(2.0, p["w"]), max(2.0, p["h"])
    r = min(p["r"], w / 2, h / 2)
    x0, y0 = cx - w / 2 + p["dx"], cy - h / 2 + p["dy"]
    x1, y1 = x0 + w, y0 + h
    d.rounded_rectangle([S(x0), S(y0), S(x1), S(y1)], radius=S(r), fill=255)
    to, ti = p["to"], p["ti"]
    dl, dr = (to, ti) if side < 0 else (ti, to)
    if dl > 0 or dr > 0:
        d.polygon([(S(x0 - 3), S(y0 - 3)), (S(x1 + 3), S(y0 - 3)), (S(x1 + 3), S(y0 + dr)), (S(x0 - 3), S(y0 + dl))], fill=0)
    bo, bi = p["bo"], p["bi"]
    bl, br = (bo, bi) if side < 0 else (bi, bo)
    if bl > 0 or br > 0:
        d.polygon([(S(x0 - 3), S(y1 + 3)), (S(x1 + 3), S(y1 + 3)), (S(x1 + 3), S(y1 - br)), (S(x0 - 3), S(y1 - bl))], fill=0)
    hp = p["happy"]
    if hp > 0.01:   # happy "^" eye: cut a dark ellipse out of the lower part
        ecy = y0 + h * 0.80 + (1 - hp) * h * 0.9
        d.ellipse([S(cx + p["dx"] - (w / 2 - 5)), S(ecy - h * 0.62), S(cx + p["dx"] + (w / 2 - 5)), S(ecy + h * 0.62)], fill=0)
        if ecy < y1 + 4:
            d.rectangle([S(x0 - 3), S(ecy), S(x1 + 3), S(y1 + 4)], fill=0)


def eyes(d, pl, pr=None):
    pr = pr or pl
    draw_eye(d, LEFT, pl, -1)
    draw_eye(d, RIGHT, pr, +1)


def heart(d, cx, cy, s, fill=255):
    pts = []
    for i in range(72):
        t = i / 72 * TAU
        x = 16 * math.sin(t) ** 3
        y = -(13 * math.cos(t) - 5 * math.cos(2 * t) - 2 * math.cos(3 * t) - math.cos(4 * t))
        pts.append((S(cx + x * s), S(cy + y * s)))
    d.polygon(pts, fill=fill)


def star(d, cx, cy, ro, ri, rot=0.0, fill=255):
    pts = []
    for i in range(10):
        a = rot - math.pi / 2 + i * math.pi / 5
        rr = ro if i % 2 == 0 else ri
        pts.append((S(cx + rr * math.cos(a)), S(cy + rr * math.sin(a))))
    d.polygon(pts, fill=fill)


def spiral(d, cx, cy, rmax, rot, turns=2.6, width=2.4):
    pts = []
    n = 90
    for i in range(n + 1):
        t = i / n
        a = rot + t * turns * TAU
        rr = rmax * t
        pts.append((S(cx + rr * math.cos(a)), S(cy + rr * math.sin(a))))
    d.line(pts, fill=255, width=int(S(width)), joint="curve")


def tiny_text(d, x, y, s, scale=2):
    from PIL import ImageFont
    f = ImageFont.load_default()
    tmp = Image.new("L", (40, 14), 0)
    ImageDraw.Draw(tmp).text((0, 0), s, fill=255, font=f)
    bb = tmp.getbbox()
    if not bb:
        return
    tmp = tmp.crop(bb)
    big = tmp.resize((tmp.width * scale * SS, tmp.height * scale * SS), Image.NEAREST)
    d._image.paste(big, (int(S(x)), int(S(y))), big)


def render(n, fn):
    frames = []
    for i in range(n):
        img, d = new()
        fn(d, i, n)
        frames.append(to_bits(img))
    return frames


# ------------------------------------------------------------------ expressions
def a_idle_blink():
    def f(d, i, n):
        t = i / n
        dx = math.sin(TAU * t) * 1.5
        dy = math.sin(TAU * t * 2) * 0.8
        blink = 0.0
        for start in (20, 50):
            if start <= i <= start + 5:
                blink = 1 - abs((i - start) - 2.5) / 2.5
        h = lerp(38, 3, ease(blink))
        p = pose(dx=dx, dy=dy, h=h, r=lerp(11, 1.5, ease(blink)))
        eyes(d, p)
    return render(64, f), 70


def a_look_around():
    def f(d, i, n):
        k = [(0, (0, 0)), (8, (0, 0)), (16, (-11, 0)), (26, (-11, 0)), (36, (11, 1)), (46, (11, 1)), (52, (0, -7)), (58, (0, -7)), (63, (0, 0))]
        dx = track([(a, v[0]) for a, v in k], i)
        dy = track([(a, v[1]) for a, v in k], i)
        squash = abs(dx) / 11 * 6
        p = pose(dx=dx, dy=dy, w=34 - squash * 0.5, h=38 - squash)
        eyes(d, p)
    return render(64, f), 70


def a_happy():
    def f(d, i, n):
        hp = track([(0, 0), (8, 1), (40, 1), (47, 0)], i)
        bounce = -abs(math.sin(i / n * TAU * 2)) * 2.2 * hp
        p = pose(happy=hp, dy=bounce)
        eyes(d, p)
        if hp > 0.6:                           # blush marks
            for sx in (-1, 1):
                bx = 64 + sx * 38
                for k in range(3):
                    d.line([(S(bx - 5 + k * 4), S(53 + bounce * 0.3)), (S(bx - 2 + k * 4), S(49 + bounce * 0.3))], fill=255, width=LW(1.2))
    return render(48, f), 70


def a_sad():
    def f(d, i, n):
        e = track([(0, 0), (14, 1), (50, 1), (55, 0)], i)
        p = pose(to=18 * e, ti=2 * e, h=38 - 6 * e, dy=3 * e)
        eyes(d, p)
        t = (i % 28) / 28
        for cx in (LEFT[0] - 8,):
            ty = 50 + t * 20
            if e > 0.9 and ty < 64:
                d.ellipse([S(cx - 2), S(ty - 3), S(cx + 2), S(ty + 3)], fill=255)
                d.polygon([(S(cx), S(ty - 8)), (S(cx - 2), S(ty - 2)), (S(cx + 2), S(ty - 2))], fill=255)
    return render(56, f), 80


def a_angry():
    def f(d, i, n):
        e = track([(0, 0), (10, 1), (40, 1), (47, 0)], i)
        shake = math.sin(i * 1.7) * 1.4 * e if 14 < i < 36 else 0
        p = pose(ti=20 * e, to=4 * e, h=38 - 4 * e, dx=shake, dy=2 * e)
        eyes(d, p)
    return render(48, f), 60


def a_surprised():
    def f(d, i, n):
        s = track([(0, 0), (6, 1.35), (12, 0.9), (18, 1.0), (30, 1.0), (36, 0), (39, 0)], i)
        w, h = 34 + 8 * s, 38 + 10 * s
        p = pose(w=w, h=h, r=14)
        eyes(d, p)
        pr = track([(0, 0), (6, 0), (10, 1), (30, 1), (34, 0)], i)
        for c in (LEFT, RIGHT):
            rad = 5.5 * pr
            if rad > 0.5:
                d.ellipse([S(c[0] - rad), S(c[1] - rad), S(c[0] + rad), S(c[1] + rad)], fill=0)
                d.ellipse([S(c[0] - rad * 0.4 - 2), S(c[1] - rad * 0.5 - 2), S(c[0] - rad * 0.4 + 1), S(c[1] - rad * 0.5 + 1)], fill=255)
    return render(40, f), 60


def a_love():
    def f(d, i, n):
        beat = max(0.0, math.sin(i / n * TAU * 2)) ** 3
        s = 0.95 + 0.28 * beat
        heart(d, 34, 31, s)
        heart(d, 94, 31, s)
        for k in range(3):                       # little hearts floating up between the eyes
            t = ((i / n) * 2 + k / 3) % 1
            hx = 64 + math.sin((t + k) * 5) * 6
            hy = 54 - t * 46
            heart(d, hx, hy, 0.22 + 0.1 * (1 - t))
    return render(40, f), 70


def a_dizzy():
    def f(d, i, n):
        a = i / n * TAU
        sway = math.sin(a) * 3
        spiral(d, 34 + sway, 32, 15, a * 2)
        spiral(d, 94 + sway, 32, 15, -a * 2 + 1)
    return render(40, f), 60


def a_wink():
    def f(d, i, n):
        e = track([(0, 0), (12, 0), (18, 1), (34, 1), (40, 0), (47, 0)], i)
        pl = pose(dx=track([(0, 0), (18, 2), (34, 2), (47, 0)], i))
        pr = pose(happy=e, dx=pl["dx"])
        eyes(d, pl, pr)
        if 20 < i < 34:                          # sparkle
            sp = math.sin((i - 20) / 14 * math.pi)
            star(d, 116, 10, 5 * sp + 0.5, 1.6 * sp + 0.3, rot=i * 0.3)
    return render(48, f), 70


def a_suspicious():
    def f(d, i, n):
        look = track([(0, 0), (10, 0), (20, -9), (36, -9), (46, 9), (58, 9), (63, 0)], i)
        e = track([(0, 0), (8, 1), (55, 1), (63, 0)], i)
        pl = pose(to=12 * e, ti=12 * e, h=36 - 4 * e, dx=look, dy=2 * e)            # flat, narrowed lid
        pr = pose(to=4 * e, ti=17 * e, h=36 - 2 * e, dx=look, dy=2 * e)             # slanted: one brow raised
        eyes(d, pl, pr)
    return render(64, f), 70


def a_cool_shades():
    def f(d, i, n):
        drop = track([(0, -34), (12, -34), (22, 3), (26, -1), (29, 0), (50, 0), (60, -34), (63, -34)], i)
        if i < 24 or i >= 54:
            eyes(d, pose(dy=2))
        for cx in (34, 94):                           # dark outline first, so the lenses never merge with the eyes
            d.rounded_rectangle([S(cx - 26), S(21 + drop), S(cx + 26), S(53 + drop)], radius=S(11), fill=0)
        for cx in (34, 94):
            d.rounded_rectangle([S(cx - 23), S(24 + drop), S(cx + 23), S(50 + drop)], radius=S(9), fill=255)
        d.rectangle([S(57), S(30 + drop), S(71), S(33 + drop)], fill=255)
        d.line([(S(11), S(31 + drop)), (S(2), S(27 + drop))], fill=255, width=LW(2))
        d.line([(S(117), S(31 + drop)), (S(126), S(27 + drop))], fill=255, width=LW(2))
        if 32 <= i <= 50:                             # glint sweeping over the lenses
            gx = lerp(-10, 150, (i - 32) / 18)
            d.polygon([(S(gx - 7), S(51)), (S(gx - 2), S(51)), (S(gx + 8), S(24)), (S(gx + 3), S(24))], fill=0)
    return render(64, f), 60


def a_star_eyes():
    def f(d, i, n):
        s = 1 + 0.2 * math.sin(i / n * TAU * 2)
        star(d, 34, 32, 17 * s, 7.5 * s, rot=math.sin(i / n * TAU) * 0.25)
        star(d, 94, 32, 17 * s, 7.5 * s, rot=-math.sin(i / n * TAU) * 0.25)
        for k in range(4):
            t = ((i / n) * 2 + k / 4) % 1
            sx = [8, 56, 72, 120][k]
            sy = [12, 56, 8, 54][k]
            sp = math.sin(t * math.pi)
            star(d, sx, sy, 3.5 * sp + 0.2, 1.1 * sp + 0.1)
    return render(40, f), 70


def a_crying():
    def f(d, i, n):
        e = track([(0, 0), (8, 1), (48, 1), (55, 0)], i)
        shake = math.sin(i * 1.3) * 0.9 * e
        p = pose(to=16 * e, ti=3 * e, h=36 - 8 * e, dy=2 * e, dx=shake)
        eyes(d, p)
        if e > 0.9:
            for cx in (LEFT[0] - 4, RIGHT[0] + 4):
                for k in range(3):
                    t = ((i / 14) + k / 3) % 1
                    y = 44 + t * 24
                    d.line([(S(cx), S(y)), (S(cx), S(y + 4))], fill=255, width=LW(2.2))
    return render(56, f), 60


def a_confused():
    def f(d, i, n):
        a = i / n
        wander = math.sin(a * TAU) * 4
        pl = pose(w=40, h=44, dx=wander * 0.5, dy=-1)
        pr = pose(w=26, h=26, r=8, dx=wander * 0.5, dy=4, to=6)
        eyes(d, pl, pr)
        if 8 < i < 56:
            bob = math.sin(a * TAU * 3) * 1.2
            tiny_text(d, 110, 2 + bob, "?", scale=2)
    return render(64, f), 70


def a_tired():
    def f(d, i, n):
        lid = track([(0, 0), (14, 8), (26, 20), (36, 22), (40, 4), (44, 12), (58, 24), (63, 0)], i)
        nod = track([(0, 0), (30, 3), (38, 5), (41, 0), (63, 0)], i)
        p = pose(to=lid, ti=lid, h=38 - lid * 0.2, dy=nod)
        eyes(d, p)
        if lid > 15:
            for k, (zx, zy, zs) in enumerate(((100, 12, 4), (108, 5, 5))):
                if i % 24 > k * 6:
                    d.line([(S(zx), S(zy)), (S(zx + zs), S(zy)), (S(zx), S(zy + zs)), (S(zx + zs), S(zy + zs))], fill=255, width=LW(1.3))
    return render(64, f), 80


# ------------------------------------------------------------------ fun scenes
def a_heartbeat():
    def ecg(u):                                       # one heartbeat, u in 0..1 -> y offset (negative = up)
        def seg(a, b, y0, y1):
            return y0 + (y1 - y0) * (u - a) / (b - a)
        if u < 0.08: return 0
        if u < 0.16: return seg(0.08, 0.16, 0, -3) if u < 0.12 else seg(0.12, 0.16, -3, 0)
        if u < 0.30: return 0
        if u < 0.33: return seg(0.30, 0.33, 0, 4)
        if u < 0.38: return seg(0.33, 0.38, 4, -22)
        if u < 0.44: return seg(0.38, 0.44, -22, 9)
        if u < 0.48: return seg(0.44, 0.48, 9, 0)
        if u < 0.60: return 0
        if u < 0.72: return -4 * math.sin((u - 0.60) / 0.12 * math.pi)
        return 0

    def f(d, i, n):
        beat = max(0.0, math.sin(i / n * TAU * 2)) ** 3
        heart(d, 16, 32, 0.62 + 0.16 * beat)
        off = i * (96 / n) * 2
        pts = [(S(x), S(32 + ecg(((x - 34 + off) % 96) / 96))) for x in range(34, 128)]
        d.line(pts, fill=255, width=LW(2))
    return render(48, f), 55


def a_spinner():
    def f(d, i, n):
        for k in range(10):
            a = i / n * TAU + k * TAU / 10
            r = 3.6 * (0.35 + 0.65 * (k / 9))
            x, y = 64 + 19 * math.cos(a), 32 + 19 * math.sin(a)
            d.ellipse([S(x - r), S(y - r), S(x + r), S(y + r)], fill=255)
    return render(30, f), 45


def a_bounce_ball():
    def f(d, i, n):
        t = i / n
        h = abs(math.cos(t * math.pi * 2)) ** 0.8
        y = 47 - h * 36
        near = 1 - h
        sx, sy = 1 + 0.35 * near ** 3, 1 - 0.3 * near ** 3
        r = 9
        d.ellipse([S(64 - r * sx), S(y + 9 - r * sy * 1.0), S(64 + r * sx), S(y + 9 + r * sy)], fill=255)
        sw = 14 * (1 - h * 0.6)
        d.ellipse([S(64 - sw), S(57), S(64 + sw), S(60)], fill=255)
        d.line([(S(6), S(61)), (S(122), S(61))], fill=255, width=LW(1))
    return render(40, f), 50


def a_pacman():
    def f(d, i, n):
        x = lerp(-14, 150, i / n)
        mouth = (math.sin(i * 0.9) + 1) / 2 * 38 + 4
        d.pieslice([S(x - 11), S(21), S(x + 11), S(43)], start=mouth, end=360 - mouth, fill=255)
        for dx in range(12, 130, 14):
            if dx > x + 8:
                d.ellipse([S(dx - 2), S(30), S(dx + 2), S(34)], fill=255)
        gx = x - 30
        d.pieslice([S(gx - 10), S(21), S(gx + 10), S(41)], start=180, end=360, fill=255)
        d.rectangle([S(gx - 10), S(31), S(gx + 10), S(43)], fill=255)
        for k in range(4):
            d.polygon([(S(gx - 10 + k * 5), S(43)), (S(gx - 7.5 + k * 5), S(46 if (i + k) % 2 else 43)), (S(gx - 5 + k * 5), S(43))], fill=255)
        for ex in (gx - 4, gx + 4):
            d.ellipse([S(ex - 2.5), S(28), S(ex + 2.5), S(34)], fill=0)
    return render(64, f), 55


def a_equalizer():
    def f(d, i, n):
        for k in range(12):
            ph = k * 0.9
            hgt = 6 + 20 * (0.5 + 0.5 * math.sin(i / n * TAU * 2 + ph)) * (0.55 + 0.45 * math.sin(i / n * TAU * 3 + ph * 2) ** 2)
            hgt += 14 * (0.5 + 0.5 * math.sin(i / n * TAU + k))
            x0 = 6 + k * 10
            d.rectangle([S(x0), S(58 - hgt), S(x0 + 7), S(58)], fill=255)
            d.rectangle([S(x0), S(58 - hgt - 4), S(x0 + 7), S(58 - hgt - 2.5)], fill=255)
    return render(32, f), 55


def a_wifi_connect():
    def f(d, i, n):
        stage = (i // 8) % 5
        d.ellipse([S(60), S(50), S(68), S(58)], fill=255)
        for k, r in enumerate((14, 25, 36)):
            if stage > k:
                d.arc([S(64 - r), S(54 - r), S(64 + r), S(54 + r)], start=225, end=315, fill=255, width=LW(4))
    return render(40, f), 90


def a_rain_cloud():
    def f(d, i, n):
        for cx, cy, r in ((46, 22, 11), (60, 16, 14), (76, 22, 12), (88, 25, 8)):
            d.ellipse([S(cx - r), S(cy - r), S(cx + r), S(cy + r)], fill=255)
        d.rectangle([S(46), S(22), S(88), S(33)], fill=255)
        for k in range(9):
            t = ((i / 10) + k * 0.37) % 1
            x = 44 + k * 6 - t * 6
            y = 36 + t * 30
            if y < 63:
                d.line([(S(x), S(y)), (S(x - 2), S(y + 5))], fill=255, width=LW(1.5))
    return render(40, f), 60


def a_fireworks():
    def f(d, i, n):
        for (bx, by, st, k0) in ((36, 24, 0, 0), (92, 20, 26, 5)):
            t = (i - st) / 30
            if t < 0:
                continue
            if t < 0.3:                                # rocket
                y = 63 - (63 - by) * ease(t / 0.3)
                d.line([(S(bx), S(y)), (S(bx), S(y + 6))], fill=255, width=LW(2))
                d.ellipse([S(bx - 1.5), S(y - 1.5), S(bx + 1.5), S(y + 1.5)], fill=255)
            elif t < 1:                                # burst: two rings of sparks + trails
                u = (t - 0.3) / 0.7
                for ring, cnt, reach in ((0, 16, 27), (1, 10, 15)):
                    for k in range(cnt):
                        a = k * TAU / cnt + ring * 0.2 + k0
                        rr = reach * (1 - (1 - u) ** 2)
                        px, py = bx + math.cos(a) * rr, by + math.sin(a) * rr + 9 * u * u
                        sz = (2.4 if ring == 0 else 1.8) * (1 - u) + 0.5
                        d.ellipse([S(px - sz), S(py - sz), S(px + sz), S(py + sz)], fill=255)
                        if u < 0.7:
                            qx, qy = bx + math.cos(a) * rr * 0.82, by + math.sin(a) * rr * 0.82 + 9 * u * u * 0.8
                            d.line([(S(qx), S(qy)), (S(px), S(py))], fill=255, width=LW(1))
    return render(60, f), 60


def a_radar():
    def f(d, i, n):
        a = i / n * TAU
        d.ellipse([S(64 - 29), S(32 - 29), S(64 + 29), S(32 + 29)], outline=255, width=LW(1.2))
        d.ellipse([S(64 - 15), S(32 - 15), S(64 + 15), S(32 + 15)], outline=255, width=LW(1))
        d.line([(S(35), S(32)), (S(93), S(32))], fill=255, width=LW(0.8))
        d.line([(S(64), S(3)), (S(64), S(61))], fill=255, width=LW(0.8))
        for k, wd in ((0, 2.2), (1, 1.2), (2, 1.0)):    # bright sweep arm + two fading echoes
            aa = a - k * 0.22
            d.line([(S(64), S(32)), (S(64 + 29 * math.cos(aa)), S(32 + 29 * math.sin(aa)))], fill=255, width=LW(wd))
        for (bx, by, ba) in ((78, 20, 5.2), (50, 42, 2.4), (72, 44, 1.0)):
            diff = (a - ba) % TAU
            if diff < 2.4:
                sz = 3.4 * (1 - diff / 2.4)
                d.ellipse([S(bx - sz), S(by - sz), S(bx + sz), S(by + sz)], fill=255)
    return render(48, f), 60


PACK = {
    "idle_blink": a_idle_blink, "look_around": a_look_around, "happy": a_happy, "sad": a_sad, "angry": a_angry,
    "surprised": a_surprised, "love": a_love, "dizzy": a_dizzy, "wink": a_wink, "suspicious": a_suspicious,
    "cool_shades": a_cool_shades, "star_eyes": a_star_eyes, "crying": a_crying, "confused": a_confused, "tired": a_tired,
    "heartbeat": a_heartbeat, "spinner": a_spinner, "bounce_ball": a_bounce_ball, "pacman": a_pacman,
    "equalizer": a_equalizer, "wifi_connect": a_wifi_connect, "rain_cloud": a_rain_cloud, "fireworks": a_fireworks, "radar": a_radar,
}


def sheet(done, path):
    cols = 4
    cell_w, cell_h = 128 * 2 + 8, 64 * 2 + 20
    rows = math.ceil(len(done) * 1 / 1)
    tiles = []
    for name, frames in done.items():
        idxs = [int(len(frames) * k / 4) for k in range(4)]
        for j in idxs:
            im = Image.frombytes("1", (W, H), frames[j]).convert("L").resize((W * 2, H * 2), Image.NEAREST)
            tiles.append((name if j == idxs[0] else "", im))
    per = 4
    out = Image.new("RGB", (per * cell_w + 100, len(done) * cell_h), (14, 12, 40))
    d = ImageDraw.Draw(out)
    for n_i, (name, frames) in enumerate(done.items()):
        d.text((6, n_i * cell_h + 8), name, fill=(255, 200, 80))
        for k in range(per):
            j = int(len(frames) * k / per)
            im = Image.frombytes("1", (W, H), frames[j]).convert("RGB").resize((W * 2, H * 2), Image.NEAREST)
            out.paste(im, (100 + k * cell_w, n_i * cell_h + 4))
    out.save(path)


def main(argv):
    only = None
    if "--only" in argv:
        only = argv[argv.index("--only") + 1:]
    want_sheet = "--sheet" in argv
    done = {}
    convert.ANIMS.mkdir(parents=True, exist_ok=True)
    for name, fn in PACK.items():
        if only and name not in only:
            continue
        frames, delay = fn()
        blob = convert.encode(frames, delay)
        back, bd = convert.decode(blob)
        assert back == frames and bd == delay
        (convert.ANIMS / f"{name}.anim").write_bytes(blob)
        done[name] = frames
        print(f"{name:14s} {len(frames):3d} frames @ {delay:3d} ms  {len(blob):6d} bytes")
    convert.rebuild_index()
    if want_sheet:
        out = Path(__file__).resolve().parent / "pack_preview.png"
        sheet(done, out)
        print("sheet:", out)


if __name__ == "__main__":
    main(sys.argv[1:])
