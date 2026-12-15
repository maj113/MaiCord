"""Writes the split emoji fixture (fontTools): an emoji family face without the regional indicators, as Android's
NotoColorEmoji.ttf, and a second face with them and one flag, as its NotoColorEmojiFlags.ttf.

SplitEmoji.ttf, family "Noto Color Emoji" (the Linux emoji family): U+1F600 alone.
SplitEmojiFlags.ttf, family "Split Emoji Flags": U+1F0A0 (the sample scalar of the fallback route of the regional
indicators, so fontconfig names it there), U+1F1E6..U+1F1FF and the ligature of U+1F1E8 U+1F1FF (Czechia).

Run from this directory: python make_fonts.py
"""
from fontTools.feaLib.builder import addOpenTypeFeaturesFromString
from fontTools.fontBuilder import FontBuilder
from fontTools.pens.ttGlyphPen import TTGlyphPen


def square(inset):
    pen = TTGlyphPen(None)
    pen.moveTo((inset, inset - 100))
    pen.lineTo((inset, 900 - inset))
    pen.lineTo((1000 - inset, 900 - inset))
    pen.lineTo((1000 - inset, inset - 100))
    pen.closePath()
    return pen.glyph()


def build(path, family, mapping, features):
    names = [".notdef"] + sorted(set(mapping.values()) | {"flag_cz"} if features else set(mapping.values()))
    builder = FontBuilder(1000, isTTF=True)
    builder.setupGlyphOrder(names)
    builder.setupCharacterMap(mapping)
    empty = TTGlyphPen(None).glyph()
    builder.setupGlyf({name: (empty if name == ".notdef" else square(50 + 10 * (i % 20))) for i, name in enumerate(names)})
    builder.setupHorizontalMetrics({name: (1000, 0) for name in names})
    builder.setupHorizontalHeader(ascent=950, descent=-250)
    builder.setupNameTable({"familyName": family, "styleName": "Regular"})
    builder.setupOS2(sTypoAscender=950, sTypoDescender=-250, usWinAscent=950, usWinDescent=250)
    builder.setupPost()
    if features:
        addOpenTypeFeaturesFromString(builder.font, features)
    builder.save(path)


build("SplitEmoji.ttf", "Noto Color Emoji", {0x1F600: "grinning"}, None)
flags = {0x1F0A0: "card_back"}
flags.update({0x1F1E6 + i: "ri_" + chr(ord("a") + i) for i in range(26)})
build("SplitEmojiFlags.ttf", "Split Emoji Flags", flags,
      "feature ccmp { sub ri_c ri_z by flag_cz; } ccmp;\nfeature liga { sub ri_c ri_z by flag_cz; } liga;\n")
