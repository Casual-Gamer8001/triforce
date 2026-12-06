"""(Triforce, 12-05) scripts/framelog.py --made: the pixels of frame generation's made frames out of their two neighbours'
range, beside the game's frames' own, for an A/B of the owner's shadows that flicker in the made frames (the lab's
framelog_stats.py reads the game's frames alone).

A capture of five frames (game, made, game, made, game), grey 40 everywhere (dark: a shadow), the first made frame with a
10x10 patch at 120: that made frame has 100 pixels brighter than both neighbours, all with both neighbours dark; the
second none; the game frame between them none (its neighbours span 40 to 120 there). And the same capture at T 100: none.

    python -I -B tests/test_framelog_made.py
"""
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

RUN_ALL_MODULES = ["numpy"]

ROOT = Path(__file__).resolve().parents[1]
SCRIPT = ROOT / "scripts" / "framelog.py"
W, H = 320, 180


def check(ok, why):
    if not ok:
        raise SystemExit("FAIL: " + why)


def frame(value, patch=None):
    px = bytearray(bytes([value, value, value, 255]) * (W * H))
    if patch is not None:
        for y in range(50, 60):
            for x in range(100, 110):
                o = (y * W + x) * 4
                px[o:o + 3] = bytes([patch] * 3)
    return bytes(px)


def main():
    with tempfile.TemporaryDirectory(prefix="framelog-made-") as tmp:
        path = Path(tmp) / "frames.log"
        frames = [(0, frame(40)), (1, frame(40, 120)), (0, frame(40)), (1, frame(40)), (0, frame(40))]
        with path.open("wb") as f:
            for i, (kind, px) in enumerate(frames):
                f.write(struct.pack("<QII", 1000 + i, i, kind))
                f.write(px)
        r = subprocess.run([sys.executable, "-I", "-B", str(SCRIPT), str(path), "--made"], capture_output=True, text=True)
        check(r.returncode == 0, "framelog.py --made failed:\n" + r.stdout + r.stderr)
        out = r.stdout
        check("made frames (T 10): 2 frames, 50 pixels a frame out of their neighbours' range (50 brighter, 0 darker; "
              "50 with both neighbours dark), 0 frames with 500 or more" in out, "the made frames' counts:\n" + out)
        check("the game's frames: 1 frames, 0 a frame (0 with both neighbours dark)" in out, "the game's frames' counts:\n" + out)
        check("busiest cells (col,row of 16x9): 5,2:100%" in out, "where the made frames' pixels are:\n" + out)
        r = subprocess.run([sys.executable, "-I", "-B", str(SCRIPT), str(path), "--made", "100"], capture_output=True, text=True)
        check(r.returncode == 0 and "made frames (T 100): 2 frames, 0 pixels a frame" in r.stdout, "T 100:\n" + r.stdout + r.stderr)
    print("PASS: framelog.py --made counts the made frames' pixels out of their neighbours' range, the game's frames' beside them")


if __name__ == "__main__":
    main()
