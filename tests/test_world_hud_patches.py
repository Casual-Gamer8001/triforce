"""World-space UI in made frames: the guarded patches' application, as the build runs it (nx2/oot_patches.py apply, nx2/oot_wide.py install).

Each guarded patch (the three draw wrappers, the two pack sites) is made once, left alone when made before, and left out with one
log line when the game's code differs (another build). The log is read from the build's own output, not from the patch functions:
the line is what a person reading a build log sees.

python -I -B tests/test_world_hud_patches.py
"""
import io
import os
import sys
import tempfile
from contextlib import redirect_stdout
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "nx2"))
import oot_patches  # noqa: E402
import oot_wide  # noqa: E402


def check(cond, what):
    if not cond:
        raise SystemExit("FAIL: " + what)


PICTURE_HEAD = "void f_81550720(Ctx *__restrict A64_NOESC c) {\n"
TEXT_HEAD = "void f_8155cd80(Ctx *__restrict A64_NOESC c) {\n"
EFFECTS_HEAD = "void f_81559230(Ctx *__restrict A64_NOESC c) {\n"
BODY = "    c->x[19]=c->x[0];\nreturn;\n}\n"
WRAPPERS = (("world UI picture wrapper", PICTURE_HEAD, "hos_ui_world_draw(c, ui_world_picture_body, 0);"),
            ("world UI text wrapper", TEXT_HEAD, "hos_ui_world_draw(c, ui_world_text_body, 1);"),
            ("world UI text effects wrapper", EFFECTS_HEAD, "hos_ui_world_draw(c, ui_world_effects_body, 2);"))


def lifted(*heads):
    return '#include "a64.h"\n' + "".join(h + BODY for h in heads)


def run_apply(text, protect_hearts=True):
    """(the patched text, the build's output lines) of oot_patches.apply over one lifted file"""
    with tempfile.TemporaryDirectory() as gen:
        path = os.path.join(gen, "code_000.c")
        with open(path, "w", encoding="utf-8", newline="") as f:
            f.write(text)
        out = io.StringIO()
        with redirect_stdout(out):
            oot_patches.apply(gen, protect_hearts=protect_hearts)
        with open(path, encoding="utf-8", newline="") as f:
            return f.read(), out.getvalue().splitlines()


def world_lines(lines):
    return [l for l in lines if "world UI" in l]


def test_apply_once_skip_before_skip_different():
    full = lifted(PICTURE_HEAD, TEXT_HEAD, EFFECTS_HEAD)
    made, log = run_apply(full)
    for name, _, call in WRAPPERS:
        check(made.count(call) == 1, "applied once: " + call)
        check(sum(1 for l in log if l == "oot_patches: the %s in code_000.c" % name) == 1, "the log names the made %s once" % name)
    check(not [l for l in world_lines(log) if "WARNING" in l], "a supported lift logged a world UI warning: %r" % world_lines(log))
    # (made before: the same text, no second wrapper, still no warning)
    again, log2 = run_apply(made)
    check(again == made, "a lift patched before was patched again")
    for _, _, call in WRAPPERS:
        check(again.count(call) == 1, "doubled on the second run: " + call)
    check(not [l for l in world_lines(log2) if "WARNING" in l], "a lift patched before logged a warning: %r" % world_lines(log2))
    # (code that differs: each function missing in turn is left out, with one warning that names it, and the others still apply)
    for skip, (name, head, call) in enumerate(WRAPPERS):
        heads = [h for i, (_, h, _) in enumerate(WRAPPERS) if i != skip]
        text, lg = run_apply(lifted(*heads))
        check(call not in text, "a lift without the function got its wrapper: " + name)
        warns = [l for l in lg if "WARNING" in l and name in l]
        check(warns == ["oot_patches: WARNING: the %s was found 0 times" % name], "not one warning for the missing %s: %r" % (name, warns))
        others = [l for l in lg if "WARNING" in l and "world UI" in l and name not in l]
        check(not others, "a missing %s warned about another piece: %r" % (name, others))
        for n2, _, c2 in WRAPPERS:
            if n2 != name:
                check(text.count(c2) == 1, "the %s was not made beside a missing %s" % (n2, name))
    # (negative: with none of the three functions, three warnings, nothing wrapped; and the guard sees a made one as not-warned)
    none_text, none_log = run_apply(lifted("void f_00000001(Ctx *__restrict A64_NOESC c) {\n"))
    check("hos_ui_world_draw" not in none_text, "a lift without any function was wrapped")
    check(len([l for l in none_log if "WARNING" in l and "world UI" in l]) == 3, "not three warnings for a lift without them: %r" % world_lines(none_log))
    # (another build's lift, protect_hearts off: nothing wrapped and nothing said)
    plain, plain_log = run_apply(full, protect_hearts=False)
    check("hos_ui_world_draw" not in plain and not world_lines(plain_log), "another build's lift was wrapped or warned about")


class Lifter:
    def __init__(self):
        self.after = {}


class Img:
    def __init__(self, words):
        self.words = words

    def word(self, pc):
        return self.words.get(pc)


def run_install(words):
    lifter = Lifter()
    out = io.StringIO()
    with redirect_stdout(out):
        n = oot_wide.install(lifter, Img(words))
    return lifter, n, out.getvalue().splitlines()


def test_pack_sites():
    ok = {oot_wide.MAIN + o: w for o, w, _ in oot_wide.SITES}
    lf, n, log = run_install(dict(ok))
    for off in (0x15306f4, 0x153cd44):
        check(oot_wide.MAIN + off in lf.after, "a matching pack site was not installed: %#x" % off)
    summary = [l for l in log if l.startswith("world UI:")]
    check(summary == ["world UI: 2 site(s) took the speech bubble tag (1 picture, 1 text)"], "the supported summary: %r" % summary)
    check(not [l for l in log if "left out" in l], "a matching build logged a site left out")
    # (code that differs at one pack site: left out with its one line, the other site still installed, the summary says one did not match)
    for off, side in ((0x15306f4, "picture"), (0x153cd44, "text")):
        words = dict(ok)
        words[oot_wide.MAIN + off] ^= 1
        lf, n, log = run_install(words)
        check(oot_wide.MAIN + off not in lf.after, "a pack site whose word differs was installed: %#x" % off)
        left = [l for l in log if "left out" in l]
        check(len(left) == 1 and ("main+%#x" % off) in left[0], "not one left-out line naming %#x: %r" % (off, left))
        summary = [l for l in log if l.startswith("world UI:")]
        check(len(summary) == 1 and "1 site(s) took" in summary[0] and "a pack site did not match" in summary[0],
              "the summary after a missing %s pack site: %r" % (side, summary))
    # (no word at all, as an image without that address: left out, nothing raised)
    words = dict(ok)
    del words[oot_wide.MAIN + 0x153cd44]
    lf, n, log = run_install(words)
    check(oot_wide.MAIN + 0x153cd44 not in lf.after and any("left out" in l for l in log), "an unreadable pack site was installed")


def main():
    test_apply_once_skip_before_skip_different()
    test_pack_sites()
    print("PASS: the world UI's guarded patches apply once, skip when made before, and log one line when the code differs")


if __name__ == "__main__":
    main()
