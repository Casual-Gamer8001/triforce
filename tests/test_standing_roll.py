"""(Triforce) The Shield button ZR's standing roll: A with Link standing still and ZL, ZR or both held (the shield alone,
crouched or not, the Z stance: LockOnWait; ZL alone: Wait too) rolls him ahead; never with nothing held (a slash's stance). The
game's roll test f_8081c350 (x0 the actor, w2 bit 0 a force past its A check) still wants the stick past 0.95 of its tilt
and Wait never asks it, so host/oot_shield_button.c keeps that A from the game, pushes the stick all the way toward Link's
facing until the roll starts, and forces the test meanwhile (hos_oot_roll_query, at the test's head: nx2/oot_patches.py
patch_roll_query). No game here: the patch runs on a made-up lifted file, the hook's and the pad's order are checked in the
source, and the stick's way is checked against the game's own stick yaw as measured (the stick's world yaw, component 107's
[[+0x90]], is the camera's yaw less atan2(x, y): right -90 degrees, up 0, left +90, down 180).

python -I -B tests/test_standing_roll.py
"""
import ast
import math
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
HEAD = "void f_8081c350(Ctx *__restrict A64_NOESC c) {\n"
CALL = "    if (hos_oot_roll_query(c)) return;\n"
EXTERN = "extern int hos_oot_roll_query(Ctx *c);\n"


def block(text, marker):
    if marker not in text:
        raise SystemExit("no longer there: " + marker.strip())
    start = text.index(marker)
    end = text.index("{", start) + 1
    depth = 1
    while depth:
        depth += (text[end] == "{") - (text[end] == "}")
        end += 1
    return text[start:end]


def in_order(text, needles, what):
    at = [text.find(n) for n in needles]
    if -1 in at:
        raise SystemExit("%s no longer has: %s" % (what, needles[at.index(-1)]))
    if at != sorted(at):
        raise SystemExit("%s has these out of order: %s" % (what, " / ".join(needles)))


def the_patch():
    """ROLL_HEAD and patch_roll_query from nx2/oot_patches.py, run here without the rest of the module"""
    src = (ROOT / "nx2" / "oot_patches.py").read_text(encoding="utf-8")
    keep = [n for n in ast.parse(src).body
            if (isinstance(n, ast.FunctionDef) and n.name == "patch_roll_query") or
            (isinstance(n, ast.Assign) and any(isinstance(t, ast.Name) and t.id == "ROLL_HEAD" for t in n.targets))]
    if len(keep) != 2:
        raise SystemExit("nx2/oot_patches.py no longer has ROLL_HEAD and patch_roll_query")
    ns = {}
    exec(compile(ast.Module(body=keep, type_ignores=[]), "oot_patches.py", "exec"), ns)
    return ns, src


def main():
    ns, patches = the_patch()
    if ns["ROLL_HEAD"] != HEAD:
        raise SystemExit("the hook is no longer at the roll test f_8081c350: %r" % ns["ROLL_HEAD"])
    lifted = ('#include "a64.h"\n\nvoid f_8081c340(Ctx *__restrict A64_NOESC c) {\n    c->x[0] = 0;\n}\n\n' + HEAD +
              "    c->x[8] = 1;\n}\n")
    out, n = ns["patch_roll_query"](lifted)
    if n != 1 or HEAD + CALL not in out or out.count(CALL) != 1:
        raise SystemExit("patch_roll_query did not put the call at f_8081c350's head")
    if '#include "a64.h"\n' + EXTERN not in out:
        raise SystemExit("patch_roll_query did not declare hos_oot_roll_query")
    again, n = ns["patch_roll_query"](out)
    if n != 1 or again != out:
        raise SystemExit("patch_roll_query is not the same when run twice")
    other = lifted.replace(HEAD, HEAD.replace("8081c350", "8081c354"))
    untouched, n = ns["patch_roll_query"](other)
    if n != 0 or untouched != other:
        raise SystemExit("patch_roll_query changed a file without f_8081c350")
    in_order(patches, ["out, n = patch_lock_button(out)", "out, n = patch_roll_query(out)", "roll_sites += n"], "the VR hooks")
    if "if protect_hearts and roll_sites != 1:" not in patches:
        raise SystemExit("a build without the hook is no longer warned about")

    shield = (ROOT / "host" / "oot_shield_button.c").read_text(encoding="utf-8")
    hook = block(shield, "int hos_oot_roll_query(Ctx *c) {")
    vr = "if (!inside && c->x[0] && vr_session_on() && c->x[0] == oot_link_actor()) {"   # (no rolling in a VR session)
    in_order(hook, [vr, "c->x[0] = 0;", "return 1;", "if (inside ||"], "hos_oot_roll_query")
    hook = hook[hook.index("if (inside ||"):]
    in_order(hook, ["if (inside || !g_roll_until || !c->x[0] || c->x[0] != oot_link_actor()) return 0;",
                    "const A64Fn fn = a64_lookup(0x8081c350ULL);", "c->x[2] |= 1;", "inside = 1;", "fn(c);", "inside = 0;",
                    "if (c->x[0] & 1) g_roll_until = 0;", "return 1;"], "hos_oot_roll_query")
    pad = block(shield, "void hos_oot_shield_pad(uint64_t *buttons, int32_t stick[4]) {")
    in_order(pad, ["g_roll_until = 0;\n        shield_clip(0);\n        return;",
                   "if (zr_kept && play && !(now & PAD_ZL)) stick[0] = stick[1] = 0, guard = 1;",
                   'strncmp(st, "CrouchGuard", 11) && strncmp(st, "Rolling", 7)',
                   "if (zl_mine && !zr_kept) {",
                   "if (fresh & PAD_A) {",
                   "const int held = guard || (now & PAD_ZL) != 0;",
                   "if (play && !stab && held && still",
                   'const int standing = !strncmp(st, "LockOnWait", 11) || ((now & PAD_ZL) && !strncmp(st, "Wait", 5));',
                   "if (standing && !*(const uint32_t *)GP(c107 + 0x1850)) {",
                   "const double d = *(const float *)GP(yaw_at) - atan2(r[2], r[8]);",
                   "g_roll_until = t + ROLL_NS, a_kept = 1;",
                   "if (a_kept) *buttons &= ~PAD_A;",
                   "if (g_roll_until) stick[0] = g_roll_stick[0], stick[1] = g_roll_stick[1];",
                   "g_guard_alone = guard, g_lock_alone = lock, g_crouch = crouch, g_stab_hold = stab;"], "the pad's standing roll")

    # (the stick's way: the game's stick world yaw is the camera's less atan2(x, y), as measured: the stick the roll pushes is
    # at his own yaw then, whatever the camera's)
    measured = {(1, 0): -math.pi / 2, (0, 1): 0.0, (-1, 0): math.pi / 2, (0, -1): math.pi}
    for (x, y), off in measured.items():
        if abs(math.remainder(-math.atan2(x, y) - off, 2 * math.pi)) > 1e-9:
            raise SystemExit("the stick's yaw convention no longer matches the measured one at (%d, %d)" % (x, y))
    for cam in (-3.0, -1.25, 0.0, 1.9, 3.1):
        for link in (-2.8, -0.4, 0.0, 1.0, 3.0):
            d = cam - link
            sx, sy = math.sin(d), math.cos(d)
            world = cam - math.atan2(sx, sy)
            if abs(math.remainder(world - link, 2 * math.pi)) > 1e-9 or abs(math.hypot(sx, sy) - 1) > 1e-9:
                raise SystemExit("the pushed stick is not at Link's yaw (camera %.2f, Link %.2f)" % (cam, link))
    print("the roll test's hook goes in once at f_8081c350; A standing still with ZL, ZR or both held is kept, the "
          "test forced and the stick pushed all the way toward Link's facing until the roll starts")


if __name__ == "__main__":
    main()
