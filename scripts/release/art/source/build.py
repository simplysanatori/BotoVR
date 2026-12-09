#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 simplysanatori
# SPDX-License-Identifier: GPL-3.0-or-later
"""Draws the artwork of Boto VR: the SVGs beside this file, and from them the Steam library art
(scripts/release/art), the README's cover and the app's own pictures.

The boto (the Amazon river dolphin: long thin beak, round melon, low ridge for a back fin, big paddle flippers)
is built around a curved spine from two width profiles, so its outline stays smooth at any size. The letters are
strokes written out below; no font is used.

Needs rsvg-convert, and Pillow."""

import io
import math
import pathlib
import re
import subprocess

from PIL import Image

HERE = pathlib.Path(__file__).resolve().parent
ART = HERE.parent
REPO = ART.parents[2]


# ---------------------------------------------------------------- smooth paths and the spine
def f(v):
    return f"{v:.2f}".rstrip("0").rstrip(".")


def cr_path(pts, closed=True, tension=1.0, start=True):
    """Catmull-Rom through pts as cubic Beziers. Returns the path data."""
    n = len(pts)
    d = f"M{f(pts[0][0])} {f(pts[0][1])}" if start else ""
    rng = range(n) if closed else range(n - 1)
    k = tension / 6
    for i in rng:
        p0 = pts[(i - 1) % n] if closed or i > 0 else pts[0]
        p1 = pts[i]
        p2 = pts[(i + 1) % n]
        p3 = pts[(i + 2) % n] if closed or i + 2 < n else pts[-1]
        c1 = (p1[0] + (p2[0] - p0[0]) * k, p1[1] + (p2[1] - p0[1]) * k)
        c2 = (p2[0] - (p3[0] - p1[0]) * k, p2[1] - (p3[1] - p1[1]) * k)
        d += f"C{f(c1[0])} {f(c1[1])} {f(c2[0])} {f(c2[1])} {f(p2[0])} {f(p2[1])}"
    return d + ("Z" if closed else "")


def runs_path(*runs, closed=True):
    """Smooth runs of points that meet in corners (each run starts where the last ended)."""
    d = ""
    for i, r in enumerate(runs):
        d += cr_path(r, closed=False, start=(i == 0))
    return d + ("Z" if closed else "")


def interp(keys, t):
    """Smooth (Catmull-Rom) interpolation of (t, value) keys."""
    if t <= keys[0][0]:
        return keys[0][1]
    if t >= keys[-1][0]:
        return keys[-1][1]
    for i in range(len(keys) - 1):
        if keys[i][0] <= t <= keys[i + 1][0]:
            break
    t0, v0 = keys[max(i - 1, 0)]
    t1, v1 = keys[i]
    t2, v2 = keys[i + 1]
    t3, v3 = keys[min(i + 2, len(keys) - 1)]
    u = (t - t1) / (t2 - t1)
    # Hermite with Catmull-Rom tangents scaled to the segment, monotone-ish.
    m1 = (v2 - v0) / (t2 - t0) * (t2 - t1) if t2 != t0 else 0
    m2 = (v3 - v1) / (t3 - t1) * (t2 - t1) if t3 != t1 else 0
    h00 = 2 * u**3 - 3 * u**2 + 1
    h10 = u**3 - 2 * u**2 + u
    h01 = -2 * u**3 + 3 * u**2
    h11 = u**3 - u**2
    return h00 * v1 + h10 * m1 + h01 * v2 + h11 * m2


def bez(p0, p1, p2, p3, t):
    a = (1 - t) ** 3
    b = 3 * (1 - t) ** 2 * t
    c = 3 * (1 - t) * t**2
    e = t**3
    return (a * p0[0] + b * p1[0] + c * p2[0] + e * p3[0], a * p0[1] + b * p1[1] + c * p2[1] + e * p3[1])


class Spine:
    """A cubic Bezier spine from beak tip (t=0) to tail stock (t=1), reparametrised by arc length."""

    def __init__(self, p0, p1, p2, p3):
        self.c = (p0, p1, p2, p3)
        N = 600
        pts = [bez(*self.c, i / N) for i in range(N + 1)]
        acc = [0.0]
        for i in range(N):
            acc.append(acc[-1] + math.dist(pts[i], pts[i + 1]))
        self.L = acc[-1]
        self._u = [a / self.L for a in acc]
        self._t = [i / N for i in range(N + 1)]

    def raw(self, s):
        # arc-length s in [0,1] -> bezier parameter
        u = self._u
        lo, hi = 0, len(u) - 1
        while hi - lo > 1:
            m = (lo + hi) // 2
            if u[m] < s:
                lo = m
            else:
                hi = m
        a = (s - u[lo]) / (u[hi] - u[lo]) if u[hi] != u[lo] else 0
        return self._t[lo] + a * (self._t[hi] - self._t[lo])

    def at(self, s):
        s = min(max(s, 0), 1)
        t = self.raw(s)
        p = bez(*self.c, t)
        q = bez(*self.c, min(t + 1e-4, 1)) if t < 1 else p
        r = bez(*self.c, max(t - 1e-4, 0))
        tx, ty = (q[0] - r[0]), (q[1] - r[1])
        n = math.hypot(tx, ty) or 1
        tx, ty = tx / n, ty / n
        # tangent points towards the tail; dorsal normal is on the left of the direction of travel
        return p, (tx, ty), (-ty, tx)


def frame(sp, s, u, v):
    """Point at spine s, u along the tangent (towards the tail), v along the dorsal normal (in body lengths)."""
    p, t, n = sp.at(s)
    L = sp.L
    return (p[0] + (t[0] * u + n[0] * v) * L, p[1] + (t[1] * u + n[1] * v) * L)


# ---------------------------------------------------------------- the boto
# Half-widths in body lengths, above (dorsal) and below (ventral) the spine, t from beak tip (0) to tail stock (1).
DORSAL = [
    (0.000, 0.0085), (0.060, 0.0130), (0.120, 0.0175), (0.150, 0.0235), (0.168, 0.038), (0.185, 0.062),
    (0.210, 0.090), (0.240, 0.104), (0.270, 0.103), (0.300, 0.096), (0.335, 0.094), (0.390, 0.103),
    (0.460, 0.114), (0.540, 0.114), (0.620, 0.100), (0.720, 0.074), (0.820, 0.048), (0.920, 0.026), (1.0, 0.018),
]
VENTRAL = [
    (0.000, 0.0085), (0.060, 0.0120), (0.120, 0.0160), (0.165, 0.0230), (0.205, 0.038), (0.255, 0.058),
    (0.320, 0.080), (0.400, 0.101), (0.480, 0.110), (0.560, 0.104), (0.660, 0.084), (0.760, 0.058),
    (0.860, 0.034), (0.940, 0.022), (1.0, 0.017),
]
# The low ridge on the back: a long keel instead of a tall fin.
RIDGE = [(0.50, 0.0), (0.56, 0.004), (0.62, 0.012), (0.665, 0.021), (0.69, 0.020), (0.715, 0.008), (0.74, 0.0)]
BEAK_END = 0.16
DROOP = 0.010  # the beak bends down a little


def ridge(t):
    if t < RIDGE[0][0] or t > RIDGE[-1][0]:
        return 0.0
    return max(interp(RIDGE, t), 0.0)


def droop(t):
    return -DROOP * ((BEAK_END - t) / BEAK_END) ** 2 if t < BEAK_END else 0.0


def samples():
    out = [i / 160 for i in range(161)] + [0.14 + 0.002 * i for i in range(70)]
    return sorted(set(round(x, 5) for x in out))


class Boto:
    """One boto on a cubic Bezier spine (beak tip first). Its parts are SVG path data in the spine's space."""

    def __init__(self, p0, p1, p2, p3):
        self.sp = Spine(p0, p1, p2, p3)
        self.dor, self.ven = DORSAL, VENTRAL

    def P(self, t, v, u=0.0):
        return frame(self.sp, t, u, v + droop(t))

    def top(self, t):
        return interp(self.dor, t) + ridge(t)

    def bot(self, t):
        return interp(self.ven, t)

    def body(self):
        ts = [t for t in samples() if t > 0.003]
        top = [self.P(t, self.top(t)) for t in ts]
        bot = [self.P(t, -self.bot(t)) for t in ts]
        tip = self.P(0, 0, -0.0085)
        end = self.P(1, 0, 0.012)
        return cr_path([tip] + top + [end] + bot[::-1], closed=True)

    def belly(self, depth=0.5, t0=0.12, t1=0.97):
        """The lighter underside, from the chin to the tail stock."""
        ts = [t for t in samples() if t0 <= t <= t1]
        line = []
        for t in ts:
            w = (t - t0) / (t1 - t0)
            k = math.sin(math.pi * w) ** 1.6
            v = self.bot(t)
            line.append(self.P(t, -v + (v * depth + 0.012) * k))
        outer = [self.P(t, -self.bot(t) - 0.06) for t in ts[::-1]]
        return cr_path(line, closed=False) + "L" + cr_path(outer, closed=False)[1:] + "Z"

    def back(self, depth=0.06, t0=0.26, t1=0.95):
        """The darker back, from behind the melon to the tail; a soft line at a steady depth under the top."""
        ts = [t for t in samples() if t0 <= t <= t1]
        line = []
        for t in ts:
            w = (t - t0) / (t1 - t0)
            k = math.sin(math.pi * w) ** 1.4
            line.append(self.P(t, interp(self.dor, t) - depth * k * min(1, interp(self.dor, t) / 0.06)))
        outer = [self.P(t, self.top(t) + 0.08) for t in ts[::-1]]
        return cr_path(line, closed=False) + "L" + cr_path(outer, closed=False)[1:] + "Z"

    def flipper(self, t=0.29, length=0.21, angle=62, lift=0.72):
        """A big paddle flipper from the flank, swept back by angle degrees from straight down."""
        a = math.radians(angle)
        ax = (math.sin(a), -math.cos(a))  # (u, v): back and down
        pr = (-ax[1], ax[0])  # towards the head side of the flipper
        pr = (-pr[0], -pr[1]) if pr[0] > 0 else pr
        shape = [(-0.07, 0.0), (0.0, 0.17), (0.2, 0.23), (0.45, 0.25), (0.7, 0.21), (0.88, 0.13), (0.985, 0.02),
                 (0.965, -0.08), (0.85, -0.13), (0.6, -0.14), (0.35, -0.12), (0.12, -0.13), (0.0, -0.17)]
        base = -self.bot(t) * lift
        pts = []
        for x, y in shape:
            u = (ax[0] * x + pr[0] * y) * length
            v = (ax[1] * x + pr[1] * y) * length
            pts.append(self.P(t, base + v, u))
        return cr_path(pts, closed=True)

    def flukes(self, span=0.135, sweep=0.10, upper=1.0, lower=0.6):
        """Both fluke lobes spread from the tail stock, round-tipped and broad, with the notch between them."""
        k = sweep / 0.1
        P = lambda u, v: frame(self.sp, 1, u * k if u > 0 else u, v)
        a, b = span * upper, span * lower
        r = [
            self.P(0.9, self.top(0.9) * 0.85), self.P(0.97, self.top(0.97) * 0.97), P(0.01, 0.034),
            P(0.045, 0.05 + 0.25 * a), P(0.072, 0.03 + 0.62 * a),
            P(0.092, a * 0.98), P(0.108, a * 0.9), P(0.109, a * 0.62), P(0.096, a * 0.3), P(0.078, 0.004),
            P(0.096, -b * 0.3), P(0.109, -b * 0.62), P(0.108, -b * 0.9), P(0.092, -b * 0.98),
            P(0.072, -0.03 - 0.62 * b), P(0.045, -0.05 - 0.25 * b), P(0.01, -0.034),
            self.P(0.97, -self.bot(0.97) * 0.97), self.P(0.9, -self.bot(0.9) * 0.85),
        ]
        return runs_path(r[:10], r[9:], closed=True)

    def mouth(self):
        pts = [self.P(t, v) for t, v in
               [(0.012, -0.0012), (0.06, -0.0016), (0.12, -0.0022), (0.17, -0.0012), (0.2, 0.004), (0.214, 0.010)]]
        return cr_path(pts, closed=False)

    def eye(self):
        return self.P(0.236, 0.028)


# ---------------------------------------------------------------- the letters
def arc(rx, ry, x, y, sweep=1, large=0):
    return f"A{f(rx)} {f(ry)} 0 {large} {sweep} {f(x)} {f(y)}"



def lettering():
    """The letters of "Boto VR": one stroke each, cap height 100, baseline 0 (up is negative), round ends."""
    s = 17.0
    h = s / 2
    X = 68.0  # x-height
    top, base = -100 + h, -h
    ov = 1.4
    g = {}
    # B: upper bowl smaller than the lower
    ym = -53.0
    r1 = (ym - top) / 2
    r2 = (base - ym) / 2
    b1, b2 = 22.0, 24.0
    g["B"] = (f"M{h} {base}V{top}H{h + b1}" + arc(r1, r1, h + b1, ym) + f"H{h}M{h + b2} {ym}"
              + arc(r2, r2, h + b2, base) + f"H{h}", h + b2 + r2 + h)
    ro = X / 2 - h + ov
    cx = h + ro - ov  # o is a circle, overshooting the x-height and baseline a little
    g["o"] = (f"M{f(cx - ro)} {f(-X / 2)}" + arc(ro, ro, cx + ro, -X / 2) + arc(ro, ro, cx - ro, -X / 2) + "Z",
              2 * cx)
    rt = 15.0
    g["t"] = (f"M{h + 6} -90V{-h - rt}" + arc(rt, rt, h + 6 + rt, -h, sweep=0) + f"H{h + 6 + rt + 9}"
              f"M{h - 4} {-X + h}H{h + 36}", h + 6 + rt + 9 + h - 3)
    wv = 76.0
    g["V"] = (f"M{h} {top}L{wv / 2} {base}L{wv - h} {top}", wv)
    rb = 25.0
    ymr = -47.0
    r3 = (ymr - top) / 2
    g["R"] = (f"M{h} {base}V{top}H{h + rb}" + arc(r3, r3, h + rb, ymr) + f"H{h}M{h + rb - 2} {ymr}L{h + rb + r3 + 4} {base}",
              h + rb + r3 + 4 + h)
    kern = {"Bo": 16, "ot": 13, "to": 12, "o ": 0, " V": 0, "VR": 10}
    return dict(sw=s, glyphs=g, kern=kern, space=40, cap="round", join="round", track=0)


def layout(text="Boto VR"):
    st = lettering()
    pen = 0.0
    out = []
    prev = None
    for c in text:
        if c == " ":
            pen += st["space"]
            prev = " "
            continue
        if prev and prev != " ":
            pen += st["kern"].get(prev + c, 0) + st["track"]
        d, w = st["glyphs"][c]
        out.append((pen, d))
        pen += w
        prev = c
    return st, out, pen


def word(x, baseline, height, fill, extra=""):
    """The name with its left edge at x, cap height `height`, baseline at `baseline`."""
    st, gl, w = layout()
    k = height / 100.0
    paths = ""
    for px, d in gl:
        paths += f'<path transform="translate({f(px)} 0)" d="{d}"/>'
    attrs = (f'fill="none" stroke="{fill}" stroke-width="{st["sw"]}" stroke-linecap="{st["cap"]}" '
             f'stroke-linejoin="{st["join"]}" stroke-miterlimit="10"')
    return f'<g {extra}><g transform="translate({f(x)} {f(baseline)}) scale({k:.5f})" {attrs}>{paths}</g></g>'


def word_width(height):
    return layout()[2] * height / 100.0


# ---------------------------------------------------------------- helpers
def bbox(*paths):
    xs, ys = [], []
    for d in paths:
        nums = [float(v) for v in re.findall(r"-?\d+(?:\.\d+)?", re.sub(r"[A-Za-z]", " ", d))]
        xs += nums[0::2]
        ys += nums[1::2]
    return min(xs), min(ys), max(xs), max(ys)


def fit(bb, box):
    """The transform that fits bb into box=(x, y, w, h), centred."""
    x0, y0, x1, y1 = bb
    bx, by, bw, bh = box
    k = min(bw / (x1 - x0), bh / (y1 - y0))
    tx = bx + (bw - k * (x1 - x0)) / 2 - k * x0
    ty = by + (bh - k * (y1 - y0)) / 2 - k * y0
    return f"translate({f(tx)} {f(ty)}) scale({k:.5f})", k


def lockup(mark_aspect, text_w, cap, mark_h=410, gap=0.12, W=1400, H=440, pad=14):
    """Place a mark (aspect w/h) and a word of width text_w (at cap) side by side, centred in W x H.
    Returns (mark box (x, y, w, h), text x, baseline, cap) after scaling to fit."""
    mw = mark_h * mark_aspect
    g = gap * mark_h
    total = mw + g + text_w
    k = min(1.0, (W - 2 * pad) / total)
    mw, mh, g, tw, cap = mw * k, mark_h * k, g * k, text_w * k, cap * k
    x0 = (W - (mw + g + tw)) / 2
    return (x0, (H - mh) / 2, mw, mh), x0 + mw + g, H / 2 + cap / 2, cap


def rotate(pts, deg, c=(500, 300)):
    a = math.radians(deg)
    return tuple((c[0] + (x - c[0]) * math.cos(a) - (y - c[1]) * math.sin(a),
                  c[1] + (x - c[0]) * math.sin(a) + (y - c[1]) * math.cos(a)) for x, y in pts)


def svg(w, h, body, defs="", radius=0):
    if radius:
        defs += f'<clipPath id="frame"><rect width="{w}" height="{h}" rx="{radius}"/></clipPath>'
        body = f'<g clip-path="url(#frame)">{body}</g>'
    return ("<!-- SPDX-License-Identifier: GPL-3.0-or-later. Drawn by build.py. -->\n"
            f'<svg xmlns="http://www.w3.org/2000/svg" width="{w}" height="{h}" viewBox="0 0 {w} {h}">'
            f"<defs>{defs}</defs>{body}</svg>\n")


def rings(cx, cy, r, op=0.055, color="#fff", qs=(1, 0.74, 0.48)):
    return "".join(f'<circle cx="{f(cx)}" cy="{f(cy)}" r="{f(r * q)}" fill="{color}" opacity="{op}"/>' for q in qs)


def shadow(fid, dy, std, color, op):
    return (f'<filter id="{fid}" x="-30%" y="-30%" width="160%" height="160%">'
            f'<feDropShadow dx="0" dy="{dy}" stdDeviation="{std}" flood-color="{color}" flood-opacity="{op}"/></filter>')


def render(name, width):
    r = subprocess.run(["rsvg-convert", "-w", str(width), str(HERE / f"{name}.svg")], check=True, capture_output=True)
    return Image.open(io.BytesIO(r.stdout)).convert("RGBA")


# ---------------------------------------------------------------- the pictures
class Art:
    """The boto rising through a teal river with soft ripples; the name in white beside or under it."""

    BG = ("#2b9b8f", "#167072", "#0b4552")
    PINK, BELLY, BACK, FAR, NEAR, MOUTH, EYE = "#f592b4", "#fdd4e0", "#e27a9f", "#c95c87", "#ec84a9", "#bc4f7d", "#261420"
    TEXT = "#fff8fb"

    SPINE = ((840, 160), (650, 230), (420, 480), (230, 300))

    def pose(self, rot):
        if rot not in self._poses:
            b = Boto(*rotate(self.SPINE, rot))
            p = dict(body=b.body(), flukes=b.flukes(span=0.14, sweep=0.105), near=b.flipper(0.30, 0.17, angle=52, lift=0.9),
                     far=b.flipper(0.32, 0.15, angle=40, lift=0.75), belly=b.belly(), back=b.back(), mouth=b.mouth())
            self._poses[rot] = (b, p, bbox(p["body"], p["flukes"], p["near"]))
        return self._poses[rot]

    def __init__(self):
        self._poses = {}

    def defs(self):
        return (f'<linearGradient id="abg" x1="0" y1="0" x2="0" y2="1"><stop stop-color="{self.BG[0]}"/>'
                f'<stop offset=".55" stop-color="{self.BG[1]}"/><stop offset="1" stop-color="{self.BG[2]}"/></linearGradient>'
                + shadow("ash", 12, 14, "#032429", 0.38) + shadow("atx", 5, 7, "#032429", 0.5)
                + shadow("alo", 5, 6, "#032429", 0.4))

    def boto(self, box, rot=-25, shade=True):
        b, p, bb = self.pose(rot)
        tr, k = fit(bb, box)
        e = b.eye()
        L = b.sp.L
        cid = f"abody{abs(rot)}"
        s = (f'<clipPath id="{cid}"><path d="{p["body"]}"/></clipPath>'
             f'<path d="{p["far"]}" fill="{self.FAR}"/>'
             f'<path d="{p["flukes"]}" fill="{self.PINK}"/>'
             f'<path d="{p["body"]}" fill="{self.PINK}"/>'
             f'<g clip-path="url(#{cid})"><path d="{p["belly"]}" fill="{self.BELLY}"/><path d="{p["back"]}" fill="{self.BACK}"/></g>'
             f'<path d="{p["near"]}" fill="{self.NEAR}"/>'
             f'<path d="{p["mouth"]}" fill="none" stroke="{self.MOUTH}" stroke-width="{f(L * 0.0068)}" stroke-linecap="round"/>'
             f'<circle cx="{f(e[0])}" cy="{f(e[1])}" r="{f(L * 0.0125)}" fill="{self.EYE}"/>'
             f'<circle cx="{f(e[0] + L * 0.004)}" cy="{f(e[1] - L * 0.004)}" r="{f(L * 0.0038)}" fill="#fff"/>')
        filt = ' filter="url(#ash)"' if shade else ""
        return f'<g{filt}><g transform="{tr}">{s}</g></g>'

    def bg(self, w, h, ringset):
        return f'<rect width="{w}" height="{h}" fill="url(#abg)"/>' + "".join(rings(*r) for r in ringset)

    def wordmark(self, x, base, cap):
        return word(x, base, cap, self.TEXT, 'filter="url(#atx)"')

    def icon(self, radius=0):
        return svg(512, 512, self.bg(512, 512, [(70, 70, 190), (470, 470, 230)]) + self.boto((36, 36, 440, 440), -25),
                   self.defs(), radius)

    def portrait(self):
        cap = 96
        w = word_width(cap)
        return svg(600, 900, self.bg(600, 900, [(60, 110, 200), (590, 520, 230), (70, 900, 250)])
                   + self.boto((40, 56, 520, 580), -25) + self.wordmark((600 - w) / 2, 770, cap), self.defs())

    def wide(self):
        cap = 88
        w = word_width(cap)
        return svg(920, 430, self.bg(920, 430, [(40, 60, 190), (900, 420, 230), (520, 0, 120)])
                   + self.boto((36, 40, 372, 350), -14) + self.wordmark(420 + (460 - w) / 2, 215 + cap / 2, cap), self.defs())

    def hero(self):
        return svg(1920, 620, self.bg(1920, 620, [(160, 40, 300), (980, 650, 330), (1840, 120, 260)])
                   + self.rays() + self.boto((1080, 40, 760, 540), -12), self.defs())

    def rays(self):
        s = '<linearGradient id="aray" x1="0" y1="0" x2="0" y2="1"><stop stop-color="#fff" stop-opacity=".09"/><stop offset="1" stop-color="#fff" stop-opacity="0"/></linearGradient>'
        for x, w in ((1180, 90), (1380, 140), (1640, 70)):
            s += f'<path d="M{x} -10H{x + w}L{x + w - 260} 640H{x - 330}Z" fill="url(#aray)"/>'
        return s

    def logo(self):
        """Transparent, for over the hero and dark pages; the shadow stays inside the picture."""
        cap = 150
        x0, y0, x1, y1 = self.pose(-16)[2]
        box, tx, base, cap = lockup((x1 - x0) / (y1 - y0), word_width(cap), cap, mark_h=384, gap=0.08, pad=36)
        mark = f'<g filter="url(#alo)">{self.boto(box, -16, shade=False)}</g>'
        return svg(1400, 440, mark + self.wordmark(tx, base, cap), self.defs())

    def cover(self):
        """The README's cover, 1280x640: the wide picture's layout."""
        cap = 120
        w = word_width(cap)
        return svg(1280, 640, self.bg(1280, 640, [(60, 80, 260), (1240, 600, 320), (720, 0, 170)])
                   + self.boto((60, 60, 520, 520), -14) + self.wordmark(600 + (620 - w) / 2, 320 + cap / 2, cap), self.defs())

def main():
    art = Art()
    pieces = dict(portrait=art.portrait(), wide=art.wide(), hero=art.hero(), cover=art.cover(), logo=art.logo(),
                  icon=art.icon(), app=art.icon(radius=112))
    for name, text in pieces.items():
        (HERE / f"{name}.svg").write_text(text)
    for name, width in (("portrait", 600), ("wide", 920), ("hero", 1920), ("icon", 512)):
        render(name, width).convert("RGB").save(ART / f"{name}.png", optimize=True)
    render("logo", 1400).save(ART / "logo.png", optimize=True)
    for n in (256, 128, 64):
        render("icon", n).convert("RGB").save(ART / f"icon-{n}.png", optimize=True)
    render("cover", 1280).convert("RGB").save(REPO / "docs/images/cover.jpg", quality=92, optimize=True)
    # The app's own icon (window, About, the menu): the rounded tile, which also sits well on a dark page.
    for suffix, n in (("", 200), ("@2x", 400), ("@4x", 800)):
        render("app", n).save(REPO / f"Data/Sys/Resources/botovr_logo{suffix}.png", optimize=True)
    render("app", 256).save(REPO / "Data/botovr.png", optimize=True)


if __name__ == "__main__":
    main()
