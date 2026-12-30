#!/usr/bin/env python3
"""Make the fonts in assets/fonts from Hubot Sans and Libre Franklin.

Usage: scripts/fonts.py HubotSans.ttf LibreFranklin.ttf
Takes the variable fonts of both projects and needs fonttools.
"""
import sys
from pathlib import Path

from fontTools.pens.transformPen import TransformPen
from fontTools.pens.ttGlyphPen import TTGlyphPen
from fontTools.ttLib import TTFont
from fontTools.varLib.instancer import instantiateVariableFont

OUT = Path(__file__).resolve().parent.parent / "assets" / "fonts"
WIDTH = 108
TEXT_SPACE = 250
TITLE_SPACE = 300
FIGURE_WIDTH = 640
FIGURES = "0123456789"
SPACES = (0x20, 0xA0)
TEXT = [("text-regular", "Regular", 400), ("text-medium", "Medium", 500), ("text-half", "SemiBold", 600), ("text-bold", "Bold", 700)]


def cut(source, axes):
    font = instantiateVariableFont(TTFont(source), axes)
    if "STAT" in font:
        del font["STAT"]
    return font


def widen_spaces(font, width):
    names = font.getBestCmap()
    for code in SPACES:
        if code in names:
            font["hmtx"][names[code]] = (width, 0)


def draw_moved(font, name, scale, shift):
    pen = TTGlyphPen(None)
    font.getGlyphSet()[name].draw(TransformPen(pen, (scale, 0, 0, scale, shift, 0)))
    return pen.glyph()


def put_glyph(font, name, glyph, width):
    font["glyf"][name] = glyph
    glyph.recalcBounds(font["glyf"])
    font["hmtx"][name] = (width, glyph.xMin)


def borrow_figures(font, donor):
    scale = font["OS/2"].sCapHeight / donor["OS/2"].sCapHeight
    ours, theirs = font.getBestCmap(), donor.getBestCmap()
    for figure in FIGURES:
        name = theirs[ord(figure)]
        width = round(donor["hmtx"][name][0] * scale)
        put_glyph(font, ours[ord(figure)], draw_moved(donor, name, scale, 0), width)


def align_figures(font):
    names = font.getBestCmap()
    drawn = {}
    for figure in FIGURES:
        name = names[ord(figure)]
        drawn[name] = draw_moved(font, name, 1, round((FIGURE_WIDTH - font["hmtx"][name][0]) / 2))
    for name, glyph in drawn.items():
        put_glyph(font, name, glyph, FIGURE_WIDTH)


def set_names(font, family, style, weight, notices):
    script = f"{family.replace(' ', '')}-{style}"
    table = font["name"]
    table.names = [n for n in table.names if n.nameID not in (7, 21, 22, 25) and n.nameID < 256]
    records = {0: notices, 1: f"{family} {style}", 2: "Regular", 3: script, 4: f"{family} {style}", 6: script, 16: family, 17: style}
    for key, value in records.items():
        table.setName(value, key, 3, 1, 0x409)
        table.setName(value, key, 1, 0, 0)
    font["OS/2"].usWeightClass = weight
    font["OS/2"].fsSelection = (font["OS/2"].fsSelection & 0x80) | 0x40
    font["head"].macStyle = 0


def notice(font):
    return str(font["name"].getDebugName(0))


def save(font, name):
    font.save(OUT / f"{name}.ttf")
    print(f"{name}.ttf")


def make_text(hubot, franklin):
    for name, style, weight in TEXT:
        font = cut(hubot, {"wght": weight, "wdth": WIDTH})
        donor = cut(franklin, {"wght": weight})
        borrow_figures(font, donor)
        widen_spaces(font, TEXT_SPACE)
        set_names(font, "Bloodflow Text", style, weight, f"{notice(font)}. Figures: {notice(donor)}")
        save(font, name)


def make_title(franklin):
    font = cut(franklin, {"wght": 600})
    widen_spaces(font, TITLE_SPACE)
    set_names(font, "Bloodflow Title", "SemiBold", 600, notice(font))
    save(font, "title")


def make_digits(franklin):
    font = cut(franklin, {"wght": 450})
    align_figures(font)
    widen_spaces(font, TEXT_SPACE)
    set_names(font, "Bloodflow Digits", "Regular", 400, notice(font))
    save(font, "digits")


def main(argv):
    if len(argv) != 2:
        print(__doc__)
        return 2
    hubot, franklin = argv
    make_text(hubot, franklin)
    make_title(franklin)
    make_digits(franklin)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
