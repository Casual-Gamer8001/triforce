"""NVIDIA DLSS frame generation through NGX on Linux: how the renderer is wired to it, as source checks with a control each.

- ngx_fg_frames (vk_framegen.cpp) takes the inputs, draws the tagged UI pieces' motion with temporal_fsr3_ui_motion(cmd, f), and only
  then hands f.motion to dlss_fg_frame (a speech bubble would shake again under DLSS-G otherwise).
- framegen_world_hud_on() is also on where NGX makes the frames (framegen_ngx_makes()), and stays tied to framegen_on() (no frames made, off).
- The effective row (framegen_row_now) comes from dlss_checks::effective_framegen, so after a create or evaluate failure the row reads
  2x of the renderer's own or FSR 3.1: fsr3fi::asked() answers 1 once NGX failed, and fsr3fi::frames_wanted() never asks for frames
  while NGX makes them.
- The failure policy: one log line, DLSS-G off for the session (vk_dlss.cpp fg_fail sets the flag; no retry in dlss_fg_frame).
- NGX is only asked (fg_start, the one door to ngx_init for DLSS-G) where fg_allowed() says so (device exists, NVIDIA, RX_VK_DLSS not 0), and
  before anything is marked as tried; the per-frame readers do not take g.mu once answered.
- NVIDIA Smooth Motion on: the effective row and framegen_ngx_makes() pass it to dlss_checks (tests/test_dlss_checks.cpp has the rule itself).
- Threaded rendering: every NGX create and evaluate call in vk_dlss.cpp sits after boundary(B_DIRECT) and before note_work(cmd)
  (tests/test_recorder_sync.py checks the rules themselves; this checks the NGX path uses them).

python -I -B tests/test_ngx_backend.py
"""
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
VK = ROOT / "gpu" / "vk"


def block(text, start):
    opening = text.index("{", start)
    depth = 0
    for at in range(opening, len(text)):
        depth += text[at] == "{"
        depth -= text[at] == "}"
        if depth == 0:
            return text[start:at + 1]
    raise SystemExit("unterminated block at %d" % start)


def function(text, head):
    if head not in text:
        raise SystemExit("missing function: " + head)
    return block(text, text.index(head))


def ui_motion_order(body):
    """The reasons the NGX path's order is wrong, empty when right: take, then the one ui_motion call, then f.motion into the inputs"""
    why = []
    body = "\n".join(re.sub(r"//.*", "", line) for line in body.splitlines())   # (code only: a comment may name f.motion)
    if body.count("temporal_fsr3_ui_motion(cmd, f)") != 1:
        return ["ngx_fg_frames calls temporal_fsr3_ui_motion(cmd, f) %d times, not once" % body.count("temporal_fsr3_ui_motion(cmd, f)")]
    take = body.find("fsr3_inputs::take(f)")
    ui = body.index("temporal_fsr3_ui_motion(cmd, f)")
    uses = [m.start() for m in re.finditer(r"\bf\.motion\b", body)]
    if take < 0 or not take < ui:
        why.append("the UI pieces' motion is not drawn after fsr3_inputs::take(f)")
    if not uses:
        why.append("f.motion is never handed to NGX")
    elif not ui < min(uses):
        why.append("f.motion is read before the UI pieces' motion is drawn into it")
    if "dlss_fg_frame(" not in body or body.index("dlss_fg_frame(") < ui:
        why.append("dlss_fg_frame is called before the UI pieces' motion is drawn")
    return why


def gate_covers_ngx(body):
    why = []
    if "framegen_ngx_makes()" not in body:
        why.append("framegen_world_hud_on() is off where NGX makes the frames")
    if "framegen_on()" not in body:
        why.append("framegen_world_hud_on() is not tied to framegen_on() (on where no frames are made)")
    # ((Triforce, 12-05) the switch is read in framegen_world_hud_switch(), which the HUD-free copy's usage asks too: the gate
    # asks it; tests/test_world_hud.py pins what it reads)
    if "RX_VK_FG_WORLD_HUD" not in body and "framegen_world_hud_switch()" not in body:
        why.append("framegen_world_hud_on() lost the RX_VK_FG_WORLD_HUD switch")
    return why


def sequence_ok(vk_dlss):
    """Every NGX create/evaluate call is after a B_DIRECT boundary and before note_work(cmd), within one statement run"""
    why = []
    calls = [m.start() for m in re.finditer(r"NGX_VK_(?:CREATE|EVALUATE)_DLSSG\s*\(", vk_dlss)]
    if len(calls) < 2:
        return ["vk_dlss.cpp: fewer than two NGX DLSS-G calls found (%d)" % len(calls)]
    for at in calls:
        before = vk_dlss[max(0, at - 120):at]   # (the boundary is the statement before the call)
        after = vk_dlss[at:at + 200]
        if "::mkwvk::rec::boundary(::mkwvk::rec::B_DIRECT)" not in before:
            why.append("an NGX call at %d has no B_DIRECT boundary before it" % at)
        if "note_work(cmd)" not in after:
            why.append("an NGX call at %d has no note_work(cmd) after it" % at)
    return why


def guard_before_tried(body):
    """Reasons fg_start's guard is wrong: it must be asked, and return, before g.tried is set"""
    why = []
    g = body.find("fg_allowed()")
    t = body.find("g.tried = true")
    if g < 0:
        why.append("fg_start does not ask fg_allowed()")
    if t < 0 or (g >= 0 and not g < t):
        why.append("fg_start sets g.tried before the guard (a refusal would stick for the session)")
    return why


def smooth_wired(row, makes):
    why = []
    for name, body in (("framegen_row_now", row), ("framegen_ngx_makes", makes)):
        if "ngx_smooth_motion()" not in body:
            why.append(name + " does not look at NVIDIA Smooth Motion")
    if "smooth" not in row.split("effective_framegen(", 1)[-1]:
        why.append("framegen_row_now does not hand Smooth Motion to effective_framegen")
    return why


def main():
    fg = (VK / "vk_framegen.cpp").read_text(encoding="utf-8")
    dl = (VK / "vk_dlss.cpp").read_text(encoding="utf-8")
    f3 = (VK / "vk_fsr3fi.cpp").read_text(encoding="utf-8")
    bad = []

    # the ui_motion order, and a control: the same body with the call moved after the hand-over, and with it removed
    ngx = function(fg, "int ngx_fg_frames(")
    bad += ui_motion_order(ngx)
    call = "(void)temporal_fsr3_ui_motion(cmd, f);"
    if call not in ngx:
        bad.append("ngx_fg_frames: the call line changed; update this test with it")
    else:
        late = ngx.replace(call, "").replace("dlss_fg_frame(cmd, in, count, k,", call + " dlss_fg_frame(cmd, in, count, k,", 1)
        none = ngx.replace(call, "")
        if not ui_motion_order(late):
            bad.append("control: a ui_motion call after in.motion is read passes")
        if not ui_motion_order(none):
            bad.append("control: no ui_motion call passes")
        twice = ngx.replace(call, call + " " + call, 1)
        if not ui_motion_order(twice):
            bad.append("control: two ui_motion calls pass")

    # the world-HUD gate for the NGX maker, and a control without it
    gate = function(fg, "bool framegen_world_hud_on()")
    bad += gate_covers_ngx(gate)
    if not gate_covers_ngx(gate.replace("framegen_ngx_makes()", "false")):
        bad.append("control: a gate without the NGX maker passes")
    if not gate_covers_ngx(gate.replace("framegen_on()", "true")):
        bad.append("control: a gate not tied to framegen_on() passes")
    idle = function(fg, "void framegen_idle(")
    if "framegen_ngx_makes()" not in idle:
        bad.append("framegen_idle: the HUD layer's release (hud_release(on)) is not asked for where NGX makes the frames")
    if "hud_release(on)" not in idle:
        bad.append("framegen_idle: hud_release(on) (the kept fit) is not used")

    # the effective row and the fallback wiring
    row = function(fg, "int framegen_row_now()")
    if "effective_framegen(" not in row:
        bad.append("framegen_row_now does not take the effective row from dlss_checks::effective_framegen")
    mult = function(fg, "int multiplier()")
    if "framegen_row_now()" not in mult:
        bad.append("multiplier() reads the options' row, not the effective one (NVIDIA DLSS zeroes it)")
    on = function(fg, "bool framegen_on()")
    if "framegen_row_now()" not in on:
        bad.append("framegen_on() reads the options' row, not the effective one")
    asked = function(f3, "uint32_t asked()")
    if "framegen_ngx_failed()" not in asked:
        bad.append("fsr3fi::asked() does not turn FSR 3.1 on once NGX failed (the fallback at 2x)")
    wanted = function(f3, "uint32_t frames_wanted()")
    if "!framegen_ngx_makes()" not in wanted:
        bad.append("fsr3fi::frames_wanted() asks for frames while NGX makes them (two makers)")

    # the failure policy: one line, off for the session, no retry
    fail = function(dl, "fg_fail(") if "fg_fail(" in dl else ""
    if not fail:
        bad.append("vk_dlss.cpp: no fg_fail (the one-line failure and the session flag)")
    else:
        if "failed" not in fail or "fprintf" not in fail and "log" not in fail.lower():
            bad.append("fg_fail neither logs nor sets the session flag")
    frame = function(dl, "bool dlss_fg_frame(")
    if "g.failed.load(" not in frame.split("(void)", 1)[0].split("std::lock_guard", 1)[1][:200]:
        bad.append("dlss_fg_frame does not return at once once DLSS-G has failed (a per-frame retry)")

    # NGX is not asked where it must not be: one guard, before the tried flag; every DLSS-G entry goes through fg_start
    start = function(dl, "bool fg_start(")
    bad += guard_before_tried(start)
    if not guard_before_tried(start.replace("if (!fg_allowed()) return false;", "")):
        bad.append("control: fg_start without the guard passes")
    if not guard_before_tried(start.replace("if (!fg_allowed()) return false;", "").replace("g.tried = true;", "g.tried = true; if (!fg_allowed()) return false;")):
        bad.append("control: a guard after g.tried passes")
    allowed = function(dl, "bool fg_allowed()")
    for need in ("dev.device", "0x10DE", "DLSS_ENV_OFF"):
        if need not in allowed:
            bad.append("fg_allowed() lost its check for " + need)
    # (only fg_probe, which fg_start calls after the guard, may start NGX for DLSS-G: after FgState's definition, no other ngx_init() call)
    rest = dl[dl.index("struct FgState"):].replace(function(dl, "bool fg_probe("), "")
    if "ngx_init()" in rest:
        bad.append("ngx_init() is called after FgState's definition outside fg_probe: a DLSS-G path that skips the guard")
    for head in ("bool dlss_fg_available()", "int dlss_fg_max_frames()"):
        if "fg_allowed()" not in function(dl, head):
            bad.append(head + " does not ask the guard before the lock")
    for head in ("bool dlss_fg_available()", "int dlss_fg_max_frames()", "const char* dlss_fg_version()"):
        if "std::lock_guard" in function(dl, head).split("state.load(", 1)[0]:
            bad.append(head + " takes g.mu before its cached answer")
        if "state.load(" not in function(dl, head):
            bad.append(head + " does not read the cached answer without the lock")

    # NVIDIA Smooth Motion on the effective path, and a control without it
    makes = function(fg, "bool framegen_ngx_makes()")
    bad += smooth_wired(row, makes)
    if not smooth_wired(row.replace("ngx_smooth_motion()", "false"), makes):
        bad.append("control: a row without the Smooth Motion check passes")
    if not smooth_wired(row, makes.replace("ngx_smooth_motion()", "false")):
        bad.append("control: framegen_ngx_makes without the Smooth Motion check passes")

    # threaded rendering
    bad += sequence_ok(dl)
    if not sequence_ok(dl.replace("::mkwvk::rec::boundary(::mkwvk::rec::B_DIRECT)", "(void)0")):
        bad.append("control: NGX calls without B_DIRECT pass")
    if not sequence_ok(dl.replace("note_work(cmd)", "(void)0")):
        bad.append("control: NGX calls without note_work pass")

    # ((Triforce) 12-02) without Streamline, vk_dlssg.cpp's line is said once: vk_reflex.cpp asks dlssg::early() every frame,
    # and with NGX making the frames dlss_frame_generation is on, so it came with each one
    sg = (VK / "vk_dlssg.cpp").read_text(encoding="utf-8")
    stub = sg[sg.index("#ifndef HOOKSHOT_DLSSG\n\nPFN_vkGetInstanceProcAddr early() {"):]
    stub = stub[:stub.index("\n}\n")]
    if "if (asked() && !said.exchange(true)) logf(" not in stub:
        bad.append("vk_dlssg.cpp: without Streamline, early() logs its line every time it is asked, not once")

    if bad:
        for b in bad:
            print("FAIL: " + b)
        sys.exit(1)
    print("PASS: NGX frame generation: ui_motion before f.motion goes to NGX, the world-HUD gate on for the NGX maker, the fallback wiring, "
          "the failure policy and the recorder rules, each with a control that is caught")


if __name__ == "__main__":
    main()
