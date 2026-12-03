"""(Triforce VR) The ZL split: ZL is Link's Z stance and shield alone, the lock-on button the lock-on alone (on with the Shield
button ZR, host/oot_shield_button.c: ZR the shield, ZL the lock-on; and Full Gesture's hands, vr_pad_read). The game takes
ZL twice: Link's pad reading puts it in his held buttons (bit 2 of [component 107 +0x50], which the stance follows) and in
his lock-on component's flags (component 43, +0x1bc bit 3, the lock-on's button), from which that component's update
f_80608d00 locks on. A hook at that update's head (nx2/oot_patches.py patch_lock_button, host/vr_game.c hos_oot_lock_button)
makes bit 3 the lock-on button's while the split is on. No game here: the patch runs on a made-up lifted file, and the
hook's choice and the button's way from the pad are checked in the sources.

python -I -B tests/test_vr_zl_split.py
"""
import ast
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
HEAD = "void f_80608d00(Ctx *__restrict A64_NOESC c) {\n"
CALL = "    if (hos_oot_lock_button(c)) return;\n"
EXTERN = "extern int hos_oot_lock_button(Ctx *c);\n"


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


def py_block(text, marker):
    """a Python statement's lines and the ones indented under it"""
    if marker not in text:
        raise SystemExit("no longer there: " + marker.strip())
    lines = text[text.index(marker):].split("\n")
    indent = len(lines[0]) - len(lines[0].lstrip())
    body = [lines[0]]
    for line in lines[1:]:
        if line.strip() and len(line) - len(line.lstrip()) <= indent:
            break
        body.append(line)
    return "\n".join(body)


def the_patch():
    """LOCK_HEAD and patch_lock_button from nx2/oot_patches.py, run here without the rest of the module"""
    src = (ROOT / "nx2" / "oot_patches.py").read_text(encoding="utf-8")
    keep = [n for n in ast.parse(src).body
            if (isinstance(n, ast.FunctionDef) and n.name == "patch_lock_button") or
            (isinstance(n, ast.Assign) and any(isinstance(t, ast.Name) and t.id == "LOCK_HEAD" for t in n.targets))]
    if len(keep) != 2:
        raise SystemExit("nx2/oot_patches.py no longer has LOCK_HEAD and patch_lock_button")
    ns = {}
    exec(compile(ast.Module(body=keep, type_ignores=[]), "oot_patches.py", "exec"), ns)
    return ns, src


def main():
    ns, patches = the_patch()
    if ns["LOCK_HEAD"] != HEAD:
        raise SystemExit("the hook is no longer at the lock-on component's update f_80608d00: %r" % ns["LOCK_HEAD"])
    lifted = ('#include "a64.h"\n\nvoid f_80608cf0(Ctx *__restrict A64_NOESC c) {\n    c->x[0] = 0;\n}\n\n' + HEAD +
              "    c->x[8] = 1;\n}\n")
    out, n = ns["patch_lock_button"](lifted)
    if n != 1 or HEAD + CALL not in out or out.count(CALL) != 1:
        raise SystemExit("patch_lock_button did not put the call at f_80608d00's head")
    if '#include "a64.h"\n' + EXTERN not in out:
        raise SystemExit("patch_lock_button did not declare hos_oot_lock_button")
    again, n = ns["patch_lock_button"](out)
    if n != 1 or again != out:
        raise SystemExit("patch_lock_button is not the same when run twice")
    other = lifted.replace(HEAD, HEAD.replace("80608d00", "80608d04"))
    untouched, n = ns["patch_lock_button"](other)
    if n != 0 or untouched != other:
        raise SystemExit("patch_lock_button changed a file without f_80608d00")
    vr_hooks = py_block(patches, "        if protect_hearts:   # ((Triforce VR) the arms' hook")
    in_order(vr_hooks, ["out, n = patch_strafe(out)", "out, n = patch_lock_button(out)", "lock_sites += n"], "the VR hooks")
    if "if protect_hearts and lock_sites != 1:" not in patches:
        raise SystemExit("a build without the hook is no longer warned about")

    vr = (ROOT / "host" / "vr_game.c").read_text(encoding="utf-8")
    if "static int zl_split(void) { return __atomic_load_n(&g_zl_split, __ATOMIC_RELAXED); }" not in vr:
        raise SystemExit("the split is no longer turned on by vr_game_zl_split alone")
    hook = block(vr, "int hos_oot_lock_button(Ctx *c) {")
    in_order(hook, ["if (inside || !zl_split() || !c->x[0]) return 0;",
                    "if (!comps || rd_ptr(comps + 0x158) != c->x[0]) return 0;",
                    "rd_ptr(comps + 107 * 8)", "rd_ptr(c107 + 0x50)",
                    "rd(c->x[0] + 0x1bc, &flags, 2)", "rd(c107 + 0x28, state, 8)",
                    "const uint64_t mgr = rd_ptr(0x84eb4840ULL);",
                    "const int open = !(mgr && rd_ptr(mgr + 0x68)) && !(state[1] & 0x1800) && !(state[0] & 0x40000);",
                    "const int lock = open && __atomic_load_n(&g_lock_button, __ATOMIC_RELAXED) && !g_ocarina_stick;",
                    "if (lock) want |= 8;",
                    "else if (buttons & 4 && !(state[1] >> 28 & 1)) want &= (uint16_t)~8;",
                    "if (want != flags) poke(c->x[0] + 0x1bc, &want, 2);"], "hos_oot_lock_button")
    returns = [r.strip() for r in re.findall(r"\breturn\b([^;]*);", hook)]
    if not returns or any(r not in ("0", "1") for r in returns) or returns.count("1") != 1:
        raise SystemExit("hos_oot_lock_button lets the game's update go on (0), or runs it itself once (1): %r" % returns)
    in_order(hook, ["const A64Fn update = a64_lookup(0x80608d00ULL);", "update(c);", "poke(comp + 0x38, none, sizeof none)",
                    "return 1;"], "the shield alone's targets cleared after the game's update")
    in_order(hook, ["update(c);", "rd(comp + 0x78, &count, 4)", "poke(entry, &head, 8)", "poke(comp + 0x88, &head, 8);",
                    "poke(comp + 0x78, &zero, 4)"], "the shield alone's target entries given back before their count is cleared")

    hid = (ROOT / "host" / "nn_hid.c").read_text(encoding="utf-8")
    if "vr_game_lock_button" in hid:
        raise SystemExit("nn_hid.c gives the lock-on button a pad's own button: L stays the game's")
    in_order(hid, ["vr_pad_read(c, &buttons, stick);", "hos_oot_shield_pad(&buttons, stick);",
                   "radial_menu_pad_read(c, &buttons, stick);"], "nn_hid.c's pad read")
    shield = (ROOT / "host" / "oot_shield_button.c").read_text(encoding="utf-8")
    in_order(shield, ["const int vr_own = vr_session_on() && !vr_simplified_sprint();", "if (vr_own || !setting()) {",
                      "vr_game_zl_split(0), vr_game_lock_button(0);",
                      "vr_game_zl_split(1);", "vr_game_lock_button((now & PAD_ZL) != 0);",
                      "*buttons = (now & ~PAD_ZR) | PAD_ZL;"], "the Shield button's split")
    pad = block(vr, "void vr_pad_read(Ctx *c, uint64_t *buttons, int32_t stick[4]) {")
    in_order(pad, ["vr_game_zl_split((*buttons & split) && !pad_last());", "vr_game_lock_button((*buttons & lock) != 0);",
                   "*buttons &= ~(lock | split | jump);"], "Full Gesture's split")
    head = (ROOT / "host" / "vr_game.h").read_text(encoding="utf-8")
    for decl in ("void vr_game_zl_split(int on);", "void vr_game_lock_button(int held);"):
        if decl not in head:
            raise SystemExit("host/vr_game.h no longer declares " + decl)
    print("the lock-on button's hook goes in once at f_80608d00; with the split on the lock-on button sets the lock-on's bit, "
          "ZL alone clears it; only the Shield button ZR and Full Gesture's hands turn it on")


if __name__ == "__main__":
    main()
