"""VR's HUD panel over a solid fade: what is drawn on it stays (gpu/vk/shaders/xr_hud.comp; no game, no GPU).

(Triforce VR) The owner: "Game over screen stops drawing the HUD in VR". The HUD panel is made from the game's HUD drawn apart
over black and over white (vk_draw.cpp xr_hud_again): what both show alike is solid, the difference is how much of what is behind
shows through. A full-picture fade (a load zone's black, the start's) is found as the least coverage of a 5x5 grid over the
whole picture; the head's view fades with it and the panel keeps only what covers more than it. The game over (DmF_SY_GameOver,
seen from Link's eyes, its HUD panel shown) draws a solid black backdrop under its GAME OVER and its Continue? choice: nothing can
cover more than a solid fade, so the panel kept nothing, and the headset showed black. Now what is drawn over a fade also stays
by its colour: a pixel of the fade alone, solid or not, is the fade's colour once its coverage is taken out of it.

This reads the shader and checks the panel's arithmetic, as the shader does it, over the cases that matter: text and the HUD over
solid and part-way fades, the fades alone (nothing kept), and a near-black dither (nothing kept). With glslangValidator (or
glslang) on the PATH the shader is compiled too.

    python -I -B tests/test_xr_hud_fade.py
"""
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SHADER = ROOT / "gpu" / "vk" / "shaders" / "xr_hud.comp"


def check(ok, why):
    if not ok:
        raise SystemExit("FAIL: " + why)


def enc(c):
    c = min(max(c, 0.0), 1.0)
    return c * 12.92 if c < 0.0031308 else 1.055 * c ** (1 / 2.4) - 0.055


def dec(c):
    return c / 12.92 if c <= 0.04045 else ((c + 0.055) / 1.055) ** 2.4


def smoothstep(e0, e1, x):
    t = min(max((x - e0) / (e1 - e0), 0.0), 1.0)
    return t * t * (3 - 2 * t)


def drawn(fade_col, fade_a, col=None, a=0.0):
    """a pixel of the HUD drawn apart: over black, then over white (linear), a fade and maybe something over it"""
    out = []
    for bg in (0.0, 1.0):
        c = [fade_a * fade_col[i] + (1 - fade_a) * bg for i in range(3)]
        if col is not None:
            c = [a * col[i] + (1 - a) * c[i] for i in range(3)]
        out.append(c)
    return out


def coverage(black, white):
    return min(max(1 - sum(white[i] - black[i] for i in range(3)) / 3, 0.0), 1.0)


def panel_alpha(black, white, fade, fade_c):
    """the shader's panel alpha at the pixel, with a fade found (its p.layer == 1 branch)"""
    a = coverage(black, white)
    over = min(max((a - fade) / max(1 - fade, 1 / 512), 0.0), 1.0)
    own = [enc(black[i] / a) for i in range(3)] if a > 1 / 512 else fade_c
    d = max(abs(own[i] - fade_c[i]) for i in range(3))
    keep = max(over, a * smoothstep(0.04, 0.12, d))
    return keep if a > 1 / 512 else 0.0


def main():
    src = SHADER.read_text(encoding="utf-8")
    body = src[src.index("if (fade > 0.0) {   // (the fade taken out"):]
    body = body[:body.index("}\n") + 2]
    check("const vec3 own = a > 1.0 / 512.0 ? encode(black / a) : fade_c, d = abs(own - fade_c);" in body and
          "const float keep = max(over, a * smoothstep(0.04, 0.12, max(d.r, max(d.g, d.b))));" in body and
          "panel = a > 1.0 / 512.0 ? panel * (keep / a) : vec4(0.0);" in body,
          "the fade's branch does not keep what is drawn over a fade by its colour")
    gold, gray = [dec(0.9), dec(0.75), dec(0.3)], [dec(0.25)] * 3
    cases = [   # (what, the fade's colour and alpha, what is over it, the panel's alpha wanted)
        ("white text on the game over's solid black", ([0, 0, 0], 1.0), ([1, 1, 1], 1.0), 1.0),
        ("gold text on solid black", ([0, 0, 0], 1.0), (gold, 1.0), 1.0),
        ("dim grey text on solid black", ([0, 0, 0], 1.0), (gray, 1.0), 1.0),
        ("dark text on a solid white flash", ([1, 1, 1], 1.0), ([dec(0.1)] * 3, 1.0), 1.0),
        ("the HUD over a half black fade", ([0, 0, 0], 0.5), ([1, 1, 1], 1.0), 1.0),
        ("white text over a 90% black fade", ([0, 0, 0], 0.9), ([1, 1, 1], 1.0), 1.0),
        ("solid black alone", ([0, 0, 0], 1.0), None, 0.0),
        ("solid white alone", ([1, 1, 1], 1.0), None, 0.0),
        ("half black alone", ([0, 0, 0], 0.5), None, 0.0),
        ("90% black alone", ([0, 0, 0], 0.9), None, 0.0),
        ("a near-black dither on solid black", ([0, 0, 0], 1.0), ([dec(0.01)] * 3, 1.0), 0.0),
    ]
    for what, (fcol, fa), over, want in cases:
        fb, fw = drawn(fcol, fa)
        fade = coverage(fb, fw)
        fade_c = [enc(fb[i] / fade) for i in range(3)]
        black, white = drawn(fcol, fa, *(over if over else (None, 0.0)))
        got = panel_alpha(black, white, fade, fade_c)
        check(abs(got - want) < 0.01, "%s: the panel's alpha %.3f, not %.1f" % (what, got, want))
    compiler = shutil.which("glslangValidator") or shutil.which("glslang")
    if compiler:
        with tempfile.TemporaryDirectory(prefix="xr-hud-") as tmp:
            r = subprocess.run([compiler, "-V", "--target-env", "vulkan1.3", str(SHADER), "-o", str(Path(tmp) / "xr_hud.spv")],
                               capture_output=True, text=True)
            check(r.returncode == 0, "xr_hud.comp does not compile:\n" + r.stdout + r.stderr)
        print("(xr_hud.comp compiles with %s)" % Path(compiler).name)
    else:
        print("(no glslangValidator on the PATH: xr_hud.comp was not compiled)")
    header = (SHADER.parent / "xr_hud_comp_spv.h").read_text(encoding="ascii")
    words = re.findall(r"0x[0-9a-f]{8}", header)
    check(words and words[0] == "0x07230203", "xr_hud_comp_spv.h is not a SPIR-V module")
    print("PASS: the HUD panel keeps what is drawn over a solid fade (the game over's text), and no fade alone")


if __name__ == "__main__":
    sys.exit(main())
