"""Draws the graph of the README, for light and dark pages and for wide and narrow ones.

    python3 docs/images/draw.py Inter[opsz,wght].ttf

The font is in github.com/google/fonts, under the Open Font License. Letters become outlines, so that they look the
same everywhere, and each one is stored once in a picture. Needs fontTools.
"""

import math
import sys
from pathlib import Path

from fontTools.pens.svgPathPen import SVGPathPen
from fontTools.pens.transformPen import TransformPen
from fontTools.ttLib import TTFont
from fontTools.varLib.instancer import instantiateVariableFont

THEMES = {
    "light": dict(page="#ffffff", ink="#1f2328", quiet="#59636e", line="#e4e7eb", dot="#6e7781", pale="#b6bdc5",
                  own="#0b7a55", wash=0.06),
    "dark": dict(page="#0d1117", ink="#e6edf3", quiet="#9198a1", line="#262c34", dot="#8b949e", pale="#565e68",
                 own="#3fcf9a", wash=0.09),
}

# Averages of 25 pictures that no part of the library was tuned on: size in kB, and the milliseconds to save and open
# one, each call in a new process. The levels of a program are joined by a line; its usual one has the larger dot.
OWN = "tabella"
OWN_THREADS = ((172, 18.53), (172, 28.94))   # on 8 threads, on one thread
PROGRAMS = [   # name, the usual level, all levels, which one carries the name, and where it stands: wide, narrow
    ("libwebp", 6, [(593, 54.67), (264, 80.82), (249, 120.99), (200, 146.69), (200, 152.03), (200, 159.24),
                    (179, 175.51), (173, 205.14), (171, 296.59), (170, 3311.22)], 0, (12, 5, "start"), (12, 5, "start")),
    ("zenwebp", 1, [(295, 50.66), (179, 172.17)], 0, (-12, 5, "end"), (-11, 5, "end")),
]
SIZES = range(0, 601, 200)
TIMES = (10, 5000)
TICKS = ((10, "10 ms"), (100, "100 ms"), (1000, "1 second"))


class Font:
    def __init__(self, name, path, **axes):
        self.name = name
        font = instantiateVariableFont(TTFont(path), axes)
        self.glyphs = font.getGlyphSet()
        self.names = font.getBestCmap()
        self.unit = font["head"].unitsPerEm

    def width(self, text, size):
        return sum(self.glyphs[self.names[ord(c)]].width for c in text) * size / self.unit

    def outline(self, letter):
        pen = SVGPathPen(self.glyphs, ntos=lambda v: str(round(v)))
        scale = 1000 / self.unit
        self.glyphs[self.names[ord(letter)]].draw(TransformPen(pen, (scale, 0, 0, -scale, 0, 0)))
        return pen.getCommands()


class Picture:
    def __init__(self, width, height, theme):
        self.width, self.height = width, height
        self.colour = THEMES[theme]
        self.outlines = {}
        self.parts = []

    def add(self, part):
        self.parts.append(part)

    def letters(self, font, size, fill, places):
        """Puts letters where they are told to stand, each with its x and y."""
        uses = []
        for letter, x, y in places:
            if letter == " ":
                continue
            key = f"{font.name}{ord(letter)}"
            if key not in self.outlines:
                self.outlines[key] = font.outline(letter)
            uses.append(f'<use href="#{key}" x="{x / size * 1000:.0f}" y="{y / size * 1000:.0f}"/>')
        self.add(f'<g fill="{fill}" transform="scale({size / 1000:g})">{"".join(uses)}</g>')

    def text(self, font, text, x, y, size, fill, anchor="start"):
        x -= {"start": 0, "middle": 0.5, "end": 1}[anchor] * font.width(text, size)
        places = []
        for letter in text:
            places.append((letter, x, y))
            x += font.width(letter, size)
        self.letters(font, size, fill, places)

    def save(self, path):
        outlines = "".join(f'<path id="{key}" d="{d}"/>' for key, d in self.outlines.items())
        path.write_text(
            f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {self.width} {self.height:g}" width="{self.width}" '
            f'height="{self.height:g}"><defs>{outlines}</defs>{"".join(self.parts)}</svg>\n')


def draw_speed(theme, narrow, regular, bold):
    width, height = (400, 400) if narrow else (840, 440)
    left, right, top, bottom = (44, 4, 14, 50) if narrow else (78, 4, 18, 54)
    small, label = (11, 11.5) if narrow else (13, 14)
    picture = Picture(width, height, theme)
    colour = picture.colour

    def across(ms):
        return left + math.log(ms / TIMES[0]) / math.log(TIMES[1] / TIMES[0]) * (width - left - right)

    def down(kb):
        return height - bottom - kb / SIZES[-1] * 0.977 * (height - top - bottom)

    (kb, ms), (_, slower) = OWN_THREADS
    x, y = across(ms), down(kb)
    picture.add(f'<rect x="{x:.1f}" y="{top}" width="{width - right - x:.1f}" height="{y - top:.1f}" '
                f'fill="{colour["own"]}" fill-opacity="{colour["wash"]}"/>')
    for size in SIZES:
        picture.add(f'<path stroke="{colour["line"]}" d="M{left} {down(size):.1f}H{width - right}"/>')
        name = f"{size:,} kB" if size == SIZES[-1] and not narrow else f"{size:,}"
        picture.text(regular, name, left - (6 if narrow else 10), down(size) + 5, small, colour["quiet"], "end")
    for time, name in TICKS:
        picture.add(f'<path stroke="{colour["quiet"]}" d="M{across(time):.1f} {down(0):.1f}v5"/>')
        picture.text(regular, name, across(time), down(0) + 20, small, colour["quiet"], "middle")
    picture.text(regular, "time to save + time to open", width - right, height - 8, label, colour["ink"], "end")
    if narrow:
        picture.text(regular, "size in kB", 0, height - 8, small, colour["quiet"])
    picture.text(regular, f"bigger and slower than {OWN}", width - right - (8 if narrow else 14), top + 26, label,
                 colour["own"], "end")

    for name, usual, levels, at, wide_place, narrow_place in PROGRAMS:
        points = [(across(ms), down(kb)) for kb, ms in levels]
        if len(points) > 1:
            line = "L".join(f"{px:.1f} {py:.1f}" for px, py in points)
            picture.add(f'<path fill="none" stroke="{colour["pale"]}" stroke-width="1.5" d="M{line}"/>')
        for i, (px, py) in enumerate(points):
            radius = 6 if i == usual else 3.5
            picture.add(f'<circle cx="{px:.1f}" cy="{py:.1f}" r="{radius}" fill="{colour["dot"]}" '
                        f'stroke="{colour["page"]}" stroke-width="1.5"/>')
        dx, dy, anchor = narrow_place if narrow else wide_place
        picture.text(regular, name, points[at][0] + dx, points[at][1] + dy, label, colour["ink"], anchor)

    one = across(slower)
    picture.add(f'<circle cx="{one:.1f}" cy="{y:.1f}" r="5.5" fill="{colour["own"]}"/>')
    picture.text(regular, "on one thread", one + 11, y + (15 if narrow else 17), small, colour["quiet"])
    picture.add(f'<circle cx="{x:.1f}" cy="{y:.1f}" r="{8 if narrow else 10}" fill="{colour["own"]}"/>')
    size = 16 if narrow else 20
    picture.text(bold, OWN, max(x, left + bold.width(OWN, size) / 2 + 2), y + (29 if narrow else 36), size,
                 colour["ink"], "middle")
    return picture


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    regular = Font("r", sys.argv[1], wght=450, opsz=14)
    bold = Font("b", sys.argv[1], wght=680, opsz=14)
    for theme in THEMES:
        for narrow in (False, True):
            path = Path(__file__).with_name(f"speed-{'narrow-' if narrow else ''}{theme}.svg")
            draw_speed(theme, narrow, regular, bold).save(path)


main()
