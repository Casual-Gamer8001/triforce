"""Right handed Link's arm in VR: the arms' hook and the mirror as one step in his world pass (host/vr_body.c; no game).

(Triforce VR) The owner: "if the mirrored version of any animation set plays (grabbing the sword in the right hand, the shield
in the left, or items that are normally one hand in the opposite), the animation system freaks out trying to rapidly mirror
on and off". Link's world pass (f_81501400) runs as bone ranges on several workers; each range's start waits for the mirror
(ma_lock), the first to get there mirrors his locals, the rest find them mirrored and make their worlds. The arms' hook
(hos_oot_after_anim, which puts his arms on the controllers in the space before the mirror) took another lock (ob_lock),
and while he aimed or held an item each range ran it again, forced, before waiting: its unmirrored arms landed over the
mirror another range was making its worlds from, and a hook under way on another thread could land in the middle of the
mirror, which then took its arms for its own. Either way that frame's arm was drawn on the other side. Now the world pass
takes ob_lock, then ma_lock, around the hook and the mirror together, and runs the hook only for the animation's new write
(in the first range to get there); the hook, called so, neither tries for the lock nor lets it go.

This reads the source:
- hos_oot_world_pass takes ob_lock before ma_lock (no other order anywhere), lets them go the other way round, and calls
  the arms' hook only inside the fresh write's branch, before the mirror, with ob_held set;
- hos_oot_after_anim never lets ob_lock go itself (ob_unlock), and tries for it only when the world pass does not hold it;
- nothing else sets arms_forced.

    python -I -B tests/test_vr_mirror_arms.py
"""
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def check(ok, why):
    if not ok:
        raise SystemExit("FAIL: " + why)


def block(text, head):
    start = text.index(head)
    end = text.index("{", start) + 1
    depth = 1
    while depth:
        depth += (text[end] == "{") - (text[end] == "}")
        end += 1
    return text[start:end]


def main():
    src = (ROOT / "host" / "vr_body.c").read_text(encoding="utf-8")
    wp = block(src, "void hos_oot_world_pass(Ctx *c) {")
    ob, ma = wp.find("AcquireSRWLockExclusive(&ob_lock);"), wp.find("AcquireSRWLockExclusive(&ma_lock);")
    check(0 <= ob < ma, "the world pass does not take ob_lock before ma_lock")
    rel_ma, rel_ob = wp.find("ReleaseSRWLockExclusive(&ma_lock);"), wp.find("ReleaseSRWLockExclusive(&ob_lock);")
    check(ma < rel_ma < rel_ob, "the world pass does not let ma_lock go before ob_lock")
    fresh = wp.find("if (fresh) {")
    call = wp.find("ob_held = 1, arms_forced = aiming, hos_oot_after_anim(c), arms_forced = 0, ob_held = 0;")
    mirror = wp.find("ma_part_mirror(c, part, mp);")
    check(ma < fresh < call < mirror < rel_ma, "the arms' hook is not called for the fresh write alone, under both locks, before the mirror")
    check(wp.count("hos_oot_after_anim(c)") == 1, "the world pass calls the arms' hook more than once")
    check("if (inside) return;" in wp and wp.index("if (inside) return;") < ob, "a world pass inside our own guest calls would take the locks twice")
    hook = block(src, "void hos_oot_after_anim(Ctx *c) {")
    check("ReleaseSRWLockExclusive(&ob_lock)" not in hook, "the arms' hook lets ob_lock go itself (it is the world pass's while it calls)")
    check("if (!ob_held && !TryAcquireSRWLockExclusive(&ob_lock)) return;" in hook, "the arms' hook tries for ob_lock while the world pass holds it")
    check(hook.count("ob_unlock();") == 3, "the arms' hook does not let the lock go on each of its ways out")
    unlock = block(src, "static void ob_unlock(void) {")
    check("if (!ob_held) ReleaseSRWLockExclusive(&ob_lock);" in unlock, "ob_unlock lets go a lock the world pass holds")
    sets = [m.start() for m in re.finditer(r"arms_forced = (?!0)", src)]
    check(len(sets) == 1 and wp.find("arms_forced = aiming") >= 0, "arms_forced is set outside the world pass")
    # (no ob_lock taken while ma_lock is held elsewhere: the order is ob_lock, ma_lock. ma_seen, the other holder of ma_lock)
    seen = block(src, "static void ma_seen(Ctx *c, uint64_t actor) {")
    check("ob_lock" not in seen, "ma_seen takes ob_lock while holding ma_lock")
    mirror_fn = block(src, "static void ma_part_mirror(Ctx *c, int part, MaPart *mp) {")
    check("ob_lock" not in mirror_fn, "the mirror takes ob_lock itself")
    print("PASS: the arms' hook and the mirror as one step in Link's world pass, ob_lock then ma_lock")


if __name__ == "__main__":
    sys.exit(main())
