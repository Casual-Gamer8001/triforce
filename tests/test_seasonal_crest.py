"""((Triforce, 12-05) The Christmas crest and the launcher's seasonal look, read from the source (nothing is built or started).

The crest this season is assets/triforce.png in its Santa hat; the plain crest is kept beside it as assets/triforce_classic.png
(copy it back over assets/triforce.png to end the season), the full-size cut-out as assets/triforce_christmas.png. A seasonal
crest's PNG says where the plain crest's 512 x 468 box lies in it and which season it is for (text chunks, read by
nx2/logo_rgba.py into the start-up screen's header); the start-up screen finds the stones by that box. Checked here:

- the three pictures are 8-bit RGBA PNGs; the classic names no box and no season (the whole picture, as before);
- a crest that names a box has each stone where the box says: inside each stone's search box (vk_startup_screen.h
  stone_masks, mapped through the box) a good share of the pixels are in that stone's colour, and the hat (red) is not in
  the ruby's search box; the box is the plain crest's shape (512 x 468);
- logo_rgba writes the box and the season into the header, and the whole picture with no season for a PNG naming none;
- the launcher: season.css and season.js are on the page (season.js before app.js, which hands it the hello's season), the
  launcher says the season in its hello (Logic/Season.cs, TRIFORCE_SEASON), the Christmas crest pictures ride in ui/img (its
  metal mask small, as crest-gold.png), the snow stops for reduced motion and while the window is hidden, and the browser
  preview's stand-in says the season too.

    python -I -B tests/test_seasonal_crest.py
"""
from pathlib import Path
import colorsys
import re
import struct
import sys
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "nx2"))
import logo_rgba  # noqa: E402

ASSETS = ROOT / "assets"
UI = ROOT / "launcher" / "ui"
# (vk_startup_screen.h stone_masks: hue window, least saturation and value, search box in the 512 x 468 crest)
STONES = {"emerald": (75, 175, 0.30, 0.10, (190, 80, 340, 225)), "sapphire": (190, 265, 0.30, 0.10, (265, 225, 460, 410)),
          "ruby": (332, 378, 0.40, 0.12, (80, 225, 225, 370))}


def png_head(path):
    data = path.read_bytes()
    assert data[:8] == b"\x89PNG\r\n\x1a\n", path
    w, h, depth, colour = struct.unpack(">IIBB", data[16:26])
    return data, w, h, depth, colour


def share(px, w, h, box, stone, crest=(0.0, 0.0, 1.0, 1.0)):
    """the share of the stone's search box (mapped through crest, x0 y0 x1 y1 as shares) that is in its colour"""
    h0, h1, s0, v0, (bx0, by0, bx1, by1) = STONES[stone]
    ox, oy = crest[0] * w, crest[1] * h
    sx, sy = (crest[2] - crest[0]) * w / 512, (crest[3] - crest[1]) * h / 468
    x0, y0 = max(0, int(ox + bx0 * sx)), max(0, int(oy + by0 * sy))
    x1, y1 = min(w, int(ox + bx1 * sx)), min(h, int(oy + by1 * sy))
    hit = n = 0
    for y in range(y0, y1, 2):
        for x in range(x0, x1, 2):
            r, g, b, a = px[(y * w + x) * 4:(y * w + x) * 4 + 4]
            n += 1
            if a <= 127:
                continue
            hue, sat, val = colorsys.rgb_to_hsv(r / 255, g / 255, b / 255)
            hue *= 360
            if hue < 18:
                hue += 360
            hit += sat > s0 and val > v0 and h0 < hue < h1
    return hit / max(1, n), (x0, y0, x1, y1)


class SeasonalCrestTests(unittest.TestCase):
    def test_pictures(self):
        for name in ("triforce.png", "triforce_classic.png", "triforce_christmas.png"):
            _, w, h, depth, colour = png_head(ASSETS / name)
            self.assertEqual((depth, colour), (8, 6), name + ": 8-bit RGBA")
            self.assertGreaterEqual(min(w, h), 256, name)
        data, w, h, _, _ = png_head(ASSETS / "triforce_classic.png")
        self.assertEqual(logo_rgba.crest_box(data, w, h), ((0.0, 0.0, 1.0, 1.0), ""), "the classic crest is its own box")

    def test_stones_where_the_box_says(self):
        for name in ("triforce.png", "triforce_christmas.png", "triforce_classic.png"):
            data = (ASSETS / name).read_bytes()
            w, h, px = logo_rgba.decode(data)
            box, season = logo_rgba.crest_box(data, w, h)
            bw, bh = (box[2] - box[0]) * w, (box[3] - box[1]) * h
            self.assertAlmostEqual(bw / bh, 512 / 468, delta=0.01, msg=name + ": the box is the plain crest's shape")
            for stone in STONES:
                got, where = share(px, w, h, box, stone, box)
                self.assertGreater(got, 0.12, "%s: %s's box %s has %.0f%% of its colour" % (name, stone, where, got * 100))
            if season:
                # (the hat's red is above the ruby's box: the top of the ruby's box is under the hat's brim)
                ruby_top = box[1] * h + 225 * bh / 468
                red_rows = [y for y in range(0, int(ruby_top), 2) if any(
                    px[(y * w + x) * 4 + 3] > 127 and px[(y * w + x) * 4] > 150 and px[(y * w + x) * 4 + 1] < 60 and px[(y * w + x) * 4 + 2] < 60
                    for x in range(0, w, 3))]
                self.assertTrue(red_rows, name + ": the hat is above the ruby's box")

    def test_header(self):
        text = logo_rgba.header(str(ASSETS / "triforce_classic.png"))
        self.assertIn("static const float hookshot_logo_box[4] = {0.000000f, 0.000000f, 1.000000f, 1.000000f};", text)
        self.assertIn('static const char hookshot_logo_season[] = "";', text)
        data = (ASSETS / "triforce.png").read_bytes()
        w, h, _ = logo_rgba.decode(data)
        box, season = logo_rgba.crest_box(data, w, h)
        text = logo_rgba.header(str(ASSETS / "triforce.png"))
        self.assertIn("#define HOOKSHOT_LOGO_BOX 1", text)
        self.assertIn('static const char hookshot_logo_season[] = "%s";' % season, text)
        self.assertIn("static const float hookshot_logo_box[4] = {%.6ff, %.6ff, %.6ff, %.6ff};" % box, text)
        for bad in (b"", b"Triforce crest box\x001 2 3", b"Triforce crest box\x00a b c d", b"Triforce crest box\x000 0 0 10"):
            chunk = struct.pack(">I", len(bad)) + b"tEXt" + bad + b"\0\0\0\0"
            self.assertEqual(logo_rgba.crest_box(b"\x89PNG\r\n\x1a\n" + chunk, 10, 10)[0], (0.0, 0.0, 1.0, 1.0), bad)
        screen = (ROOT / "gpu" / "vk" / "vk_startup_screen.h").read_text(encoding="utf-8")
        self.assertIn("ui::logo_box(art.box, &season);", screen)
        self.assertIn("stone_masks(px, w, h, mask, crest);", screen)
        self.assertIn('void logo_box(float box[4], const char** season = nullptr);', (ROOT / "gpu" / "vk" / "vk_imgui.h").read_text(encoding="utf-8"))

    def test_launcher_page(self):
        index = (UI / "index.html").read_text(encoding="utf-8")
        self.assertIn('<link rel="stylesheet" href="season.css">', index)
        self.assertIn('<canvas id="snow"', index)
        scripts = re.findall(r'<script src="([^"]+)"></script>', index)
        self.assertLess(scripts.index("season.js"), scripts.index("app.js"), "season.js is there before app.js's hello")
        app = (UI / "app.js").read_text(encoding="utf-8")
        self.assertIn("case 'hello':", app)
        self.assertRegex(app, r"case 'hello':[^\n]*seasonSet\(m\.season")
        js = (UI / "season.js").read_text(encoding="utf-8")
        for need in ("prefers-reduced-motion", "document.hidden", "requestAnimationFrame", "visibilitychange", "window.seasonSet"):
            self.assertIn(need, js)
        css = (UI / "season.css").read_text(encoding="utf-8")
        for img in ("img/crest-xmas.png", "img/crest-xmas-gold.png"):
            self.assertIn(img, css)
            self.assertEqual((UI / img).read_bytes()[:8], b"\x89PNG\r\n\x1a\n", img)
        self.assertLess(len((UI / "img" / "crest-xmas-gold.png").read_bytes()), 64 * 1024)
        self.assertIn("season: season()", (UI / "demo.js").read_text(encoding="utf-8"))
        cs = (ROOT / "launcher" / "App" / "Backend.Core.cs").read_text(encoding="utf-8")
        self.assertIn('["season"] = Season.Now()', cs)
        season = (ROOT / "launcher" / "Logic" / "Season.cs").read_text(encoding="utf-8")
        self.assertIn('Environment.GetEnvironmentVariable("TRIFORCE_SEASON")', season)
        self.assertIn("now.Month == 12 || (now.Month == 1 && now.Day <= 6)", season)


if __name__ == "__main__":
    unittest.main()
