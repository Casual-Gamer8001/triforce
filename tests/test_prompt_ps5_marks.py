"""The DualSense face's face-button marks drawn larger (nx2/prompt_assets.py larger_marks, kenney_source), with no game file:
Kenney's PlayStation font as the build reads it.

- For each of Cross, Circle, Square and Triangle on the ps5 face: the glyph's bounds are the font's own (its cap, the largest
  contour, kept: the icon's size and advance stay the same in the texts and the textures), its silhouette at 64 pixels is the
  same (its bounds, and all but a few pixels of its antialiased edge: the glyph made again has no hints), and the mark cut
  out of it (its holes) is at least 5 pixels wider and taller than Kenney's.
- The ps4 face keeps Kenney's own, and the ps5 face's other icons (L1) are the font's own.

    python -I -B tests/test_prompt_ps5_marks.py
"""
import sys
from pathlib import Path

RUN_ALL_MODULES = ["fontTools", "PIL"]

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "nx2"))
import prompt_assets as P  # noqa: E402


def check(cond, what):
    if not cond:
        raise SystemExit("FAIL: " + what)


def glyph(source, name):
    """(its bounds, its outline as drawn) of glyph name in the font at source"""
    from fontTools.pens.boundsPen import BoundsPen
    from fontTools.pens.recordingPen import RecordingPen
    from fontTools.ttLib import TTFont
    gset = TTFont(source).getGlyphSet()
    b, r = BoundsPen(gset), RecordingPen()
    gset[name].draw(b)
    gset[name].draw(r)
    return tuple(round(v, 3) for v in b.bounds), r.value


def main():
    face = P.FACES["ps5"]
    kenney = str(Path(P.KENNEY) / face["font"])
    plain, larger = P.Icons("ps4", None), P.Icons("ps5", None)
    for pad in ("south", "east", "west", "north"):
        name = face["prefix"] + face["icons"][pad]
        check(name in P.PS5_MARKS, f"{pad}: {name} is not one of the marks drawn larger")
        own, made = glyph(kenney, name), glyph(P.kenney_source("ps5"), name)
        check(made[0] == own[0], f"{pad}: the glyph's bounds {made[0]}, Kenney's {own[0]}: its cap was not kept")
        check(made[1] != own[1], f"{pad}: the glyph is Kenney's own")
        check(glyph(P.kenney_source("ps4"), name)[1] == own[1], f"{pad}: the ps4 face's glyph is not Kenney's own")
        before, after = plain.masks(pad, 64), larger.masks(pad, 64)
        # (the cap's silhouette: the same bounds, and no more than a few of its edge's pixels other: the glyph is made again
        # without the font's hints for it, which Pillow's FreeType keeps to at 64 pixels; the game's text icons have none)
        from PIL import ImageChops
        other = sum(1 for v in ImageChops.difference(before[1], after[1]).tobytes() if v)
        check(before[1].getbbox() == after[1].getbbox() and other <= 8, f"{pad}: its silhouette at 64 pixels changed ({other})")
        x0, y0, x1, y1 = before[2].point(lambda v: 255 if v > 127 else 0).getbbox()
        a0, b0, a1, b1 = after[2].point(lambda v: 255 if v > 127 else 0).getbbox()
        check(a1 - a0 >= x1 - x0 + 5, f"{pad}: its mark {x1 - x0} pixels wide, now {a1 - a0}")
        check(b1 - b0 >= y1 - y0 + 5, f"{pad}: its mark {y1 - y0} pixels high, now {b1 - b0}")
    l1 = face["prefix"] + face["icons"]["lshoulder"]
    check(glyph(P.kenney_source("ps5"), l1)[1] == glyph(kenney, l1)[1], "the ps5 face's L1 is not Kenney's own")
    print("ok: the DualSense face's four marks larger inside their caps, the caps and the other icons Kenney's own")


if __name__ == "__main__":
    main()
