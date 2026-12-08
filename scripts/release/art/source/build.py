#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 simplysanatori
# SPDX-License-Identifier: GPL-3.0-or-later
"""Draws the artwork of Boto VR: the SVGs beside this file, and from them the Steam library art
(scripts/release/art), the README's cover and the app's own pictures.

Needs rsvg-convert, and Pillow for the cover (a JPEG)."""

import io
import pathlib
import subprocess

from PIL import Image

HERE = pathlib.Path(__file__).resolve().parent
ART = HERE.parent
REPO = ART.parents[2]

INK = "#0d2530"
WHITE = "#fdffff"
PINK = "#f59bb6"
PINK_DARK = "#d9668d"

# The boto (Amazon river dolphin), in a box of 512: body with its long beak, round melon and flukes, the low ridge
# on its back, its big flipper, the mouth.
BODY = (
    "M486 52C490 64 482 80 470 92C456 108 444 124 436 144C426 170 422 200 410 228"
    "C386 282 336 330 278 356C230 378 190 388 156 392C134 396 116 406 102 420"
    "C94 436 80 452 60 458C44 462 38 448 48 436C60 422 70 410 74 400"
    "C62 398 44 392 30 378C18 366 24 350 40 354C60 358 78 366 94 370"
    "C116 356 138 336 162 312C196 276 228 240 262 212C292 188 322 166 348 148"
    "C352 116 378 86 414 82C434 80 446 84 456 78C466 70 476 58 486 52Z"
)
FIN = "M228 250C242 228 262 214 286 206C302 214 306 230 300 244Z"
FLIPPER = "M354 272C384 290 404 322 404 358C404 378 386 382 372 370C350 350 334 322 318 302Z"
MOUTH = "M478 64C464 94 448 116 428 132"
EYE = (414, 126)
# Its extent, with the rounding stroke.
X0, Y0, X1, Y1 = 18, 50, 492, 464

# The letters: one stroke each, on a baseline at 0 with capitals of 100.
GLYPHS = {
    "B": (54, "M0 0V-100H27A24 24 0 0 1 27 -52H0M27 -52A26 26 0 0 1 27 0H0"),
    "o": (60, "M30 -60A30 30 0 1 0 30 0A30 30 0 1 0 30 -60"),
    "t": (36, "M14 -88V-14Q14 0 28 0H36M0 -60H32"),
    "V": (76, "M0 -100L38 0L76 -100"),
    "R": (56, "M0 0V-100H29A26 26 0 0 1 29 -48H0M29 -48L56 0"),
}
STROKE = 18
GAP = 36
SPACE = 58


def dolphin(cx, cy, width, fill=PINK, details=True, opacity=1):
    k = width / (X1 - X0)
    x, y = cx - k * (X0 + X1) / 2, cy - k * (Y0 + Y1) / 2
    s = "".join(f'<path d="{d}"/>' for d in (FIN, FLIPPER, BODY))
    s = f'<g fill="{fill}" stroke="{fill}" stroke-width="4" stroke-linejoin="round">{s}</g>'
    if details:
        s += (
            f'<path d="{MOUTH}" fill="none" stroke="{PINK_DARK}" stroke-width="8" stroke-linecap="round"/>'
            f'<circle cx="{EYE[0]}" cy="{EYE[1]}" r="11" fill="{INK}"/>'
            f'<circle cx="{EYE[0] + 3.6}" cy="{EYE[1] - 4}" r="3.6" fill="#fff"/>'
        )
    return f'<g transform="translate({x:.2f} {y:.2f}) scale({k:.4f})" opacity="{opacity}">{s}</g>'


def lettering(x, baseline, width):
    """The name, from x to x + width."""
    pen, glyphs = 0, []
    for c in "Boto VR":
        if c == " ":
            pen += SPACE - GAP
            continue
        w, d = GLYPHS[c]
        glyphs.append((c, pen, d))
        pen += w + GAP
    total = pen - GAP + STROKE
    k = width / total

    s = ""
    for c, at, d in glyphs:
        s += f'<path transform="translate({at})" d="{d}"/>'
    return (
        f'<g transform="translate({x + k * STROKE / 2:.2f} {baseline:.2f}) scale({k:.4f})" fill="none" stroke="{WHITE}" '
        f'stroke-width="{STROKE}" stroke-linecap="round" stroke-linejoin="round">{s}</g>'
    )


def rings(cx, cy, r):
    return "".join(
        f'<circle cx="{cx}" cy="{cy}" r="{r * q:.1f}" fill="#fff" opacity=".06"/>' for q in (1, 0.74, 0.45)
    )


def svg(w, h, body, background=True, radius=0):
    s = (
        "<!-- SPDX-License-Identifier: GPL-3.0-or-later. Drawn by build.py. -->\n"
        f'<svg xmlns="http://www.w3.org/2000/svg" width="{w}" height="{h}" viewBox="0 0 {w} {h}">'
    )
    if background:
        s += (
            '<defs><linearGradient id="bg" x2="0" y2="1"><stop stop-color="#2f9c8f"/>'
            '<stop offset=".55" stop-color="#16706f"/><stop offset="1" stop-color="#0b4d55"/></linearGradient>'
            f'<clipPath id="c"><rect width="{w}" height="{h}" rx="{radius}"/></clipPath></defs>'
            f'<g clip-path="url(#c)"><rect width="{w}" height="{h}" fill="url(#bg)"/>{body}</g>'
        )
    else:
        s += body
    return s + "</svg>\n"


def lockup(x, cy, width):
    """The dolphin and the name beside it, from x to x + width."""
    d = 0.355 * width
    text = 0.575 * width
    cap = 100 * text / 562  # the name's width in glyph units (B o t o V R, gaps, stroke)
    return dolphin(x + d / 2, cy, d) + lettering(x + width - text, cy + cap * 0.53, text)


def pieces():
    return {
        "portrait": svg(
            600, 900,
            rings(60, 110, 170) + rings(585, 520, 210) + rings(70, 880, 230)
            + dolphin(300, 352, 500) + lettering(75, 738, 450),
        ),
        "wide": svg(
            920, 430,
            rings(40, 70, 170) + rings(880, 400, 210) + rings(470, 20, 120) + lockup(95, 215, 730),
        ),
        "hero": svg(
            1920, 620,
            rings(120, 60, 260) + rings(980, 640, 300) + rings(1820, 90, 230)
            + dolphin(1400, 315, 560, details=False, opacity=0.22),
        ),
        "cover": svg(
            1280, 640,
            rings(60, 100, 250) + rings(1220, 590, 310) + rings(660, 20, 180) + lockup(120, 320, 1040),
        ),
        "logo": svg(1400, 440, lockup(8, 220, 1384), background=False),
        "icon": svg(512, 512, dolphin(256, 258, 392)),
        "app": svg(512, 512, dolphin(256, 258, 392), radius=104),
    }


def render(name, width):
    r = subprocess.run(
        ["rsvg-convert", "-w", str(width), str(HERE / f"{name}.svg")], check=True, capture_output=True
    )
    return Image.open(io.BytesIO(r.stdout))


def main():
    for name, text in pieces().items():
        (HERE / f"{name}.svg").write_text(text)
    for name, width in (("portrait", 600), ("wide", 920), ("hero", 1920), ("icon", 512)):
        render(name, width).convert("RGB").save(ART / f"{name}.png", optimize=True)
    render("logo", 1400).save(ART / "logo.png", optimize=True)
    for n in (256, 128, 64):
        render("icon", n).convert("RGB").save(ART / f"icon-{n}.png", optimize=True)
    render("cover", 1280).convert("RGB").save(REPO / "docs/images/cover.jpg", quality=92, optimize=True)
    for suffix, n in (("", 200), ("@2x", 400), ("@4x", 800)):
        render("app", n).save(REPO / f"Data/Sys/Resources/botovr_logo{suffix}.png", optimize=True)
    render("app", 256).save(REPO / "Data/botovr.png", optimize=True)


if __name__ == "__main__":
    main()
