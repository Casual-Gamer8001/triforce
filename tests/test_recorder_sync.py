"""RX_VK_RECORDER=sync: every vkCmd* the renderer makes through vk_work.h is packed with deep copies of its arguments, and the packed
calls reach the driver exactly as the direct ones do. No game, no GPU, no Vulkan library.

python -I -B tests/test_recorder_sync.py --headers <Vulkan-Headers/include> [--cxx clang++] [--bench N]

1. The sources: vk_work.h has a macro for each call vk_recorder.h packs and no other, each macro calls its packer, every vkCmd* call
   in a file that includes vk_work.h is one of them, and the files that make vkCmd* calls without it are the known ones (their calls
   do not go through the recorder: a recorder thread would reorder them).
2. tests/recorder_sync_test.cpp, built with the real vk_work.h and vk_recorder.h and a fake Vulkan that logs every call with its
   arguments dereferenced: a frame of the renderer's calls, direct vs packed (sync) vs packed and run later (deferred) while the
   caller poisons its argument memory after each call, must log the same bytes; all packed calls covered; the fallback order kept.
   Run with RX_VK_RECORDER=sync and without, so the switch is read as the renderer reads it.
   RX_VK_RECORDER=defer (step 1.5), against the fake's command buffer lifecycle: two command buffers recorded into interleaved,
   reset/begun/ended/submitted/waited for twice, a query read and a destruction, the caller's memory poisoned; a recording handed
   between two threads under the replay lock; a 2 KB soft budget; a 1 MB hard budget; the second chunk's allocation failing; a
   parallel replay running (par_active); a parallel replay's segments (below). Each must log what the direct calls log, no command
   outside its command buffer's recording, no exception out of a vkCmd*, no block lost. Run with RX_VK_RECORDER=defer (mode 2, logged
   once) and with RX_VK_PARALLEL=4 too (the same: no longer refused).
   RX_VK_RECORDER=thread (step 2): the same frame and lifecycle with every vkCmd* run by a recorder thread, the fake driver slowed
   (1 us a call) so the recorder lags, and in the ordering scenarios the recorder held (50 ms) at each point the producer must wait
   for it (a recording's end, a submit while another command buffer records, the replay lock let go, a pool reset), so a missing
   wait is caught on a loaded runner too, each fake command buffer flagged in use for each call (two calls at once on one are a
   violation), the caller's memory poisoned and each packet poisoned once run; a handoff under the lock; a submit while another
   command buffer's commands are in flight; a pool reset while recording; the lock let go, then the recording ended on another
   thread; an 8 KB ring (backpressure); a packet bigger than its room (made directly, in order; again first in an empty ring); no
   memory for the ring; teardown with work queued (stop, join, lazy restart, vkDestroyDevice); par_active; >= 1e6 packets through a
   16 KB ring, twice, hashed against the direct stream. --throw: a driver call that throws on the recorder thread ends the process
   (exit code 3, FATAL). Run with RX_VK_RECORDER=thread (mode 3, logged once) and with RX_VK_PARALLEL=4 (the same).
   (Triforce, 11-15) Beside a parallel replay's segments (vk_replay.cpp replay_handle), defer and thread: the part before them
   through the ring, the segments begun and given their first timestamps through it and held in flight there, segments_begin,
   par_active, two helper threads (no replay lock) recording theirs directly, then the producer its own, the segments ended and
   submitted in order, the part after through the ring again: the direct log exactly, and the recorder thread makes no call while
   par_active; then with the helpers and the producer at once, compared command buffer by command buffer, no violation.
3. The test has teeth: vk_recorder.h with a copy left shallow (all of them, or only the descriptor writes' image infos), with the
   fallback's drain left out, with no drain before vkEndCommandBuffer, with the replay lock let go without a drain, with a throwing
   allocation (exception safety broken), with the failure's drain left out, or with nothing run before a parallel replay's segments
   (segments_begin left empty, defer and thread), must fail it.
   Thread (each run with --only thread, so the recorder thread's checks alone catch it): no wait before vkEndCommandBuffer, before
   vkQueueSubmit2, at the replay lock's release, before vkResetCommandPool; no backpressure (the ring overwritten); no join at
   teardown; a packet bigger than its room written into the ring when the ring has more free; the recorder's exception swallowed
   (--throw).
4. (Windows) the process ends cleanly with the recorder parked in idle() holding its lock: tests/recorder_exit_test.cpp, a DLL with
   the real headers and an exe that calls ExitProcess (as the window's close does); exit code 0 within 20 s (a watchdog ends only
   that child) and the DLL's last global destructor run. Broken: the old global recorder with its destructor (wake, join).
--bench N: the packet cost per draw on the fake (fakes that do nothing), ns, median of 5; and the recorder thread's.
--overlap F: the replay thread's time a frame, off vs thread, with a fake driver that takes time and drains every K draws.
"""
import argparse
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

RUN_ALL_ARGS = ["--cxx", "{cxx}", "--headers", "{vulkan_headers}"]

ROOT = Path(__file__).resolve().parents[1]
VK = ROOT / "gpu" / "vk"
# (files that call vkCmd* without vk_work.h, and why that is right)
UNWRAPPED_OK = {
    "vk_coopmat.cpp": "the cooperative-matrix probe at start: its own command pool, buffer, submit and fence wait",
    "vk_imgui.cpp": "Dear ImGui's overlays: vk_menu.cpp calls boundary(B_DIRECT) before each ui::record/record_to (checked below)",
    "vk_main.cpp": "Triforce's start-up screen as pictures (RX_VK_STARTUP_SHOTS, a lab switch): a command buffer of its own, before any replay",
}
# (files that make a boundary call (RX_REC_BOUNDARIES: begin/end/reset, submit, wait, read, destroy) without vk_work.h, and why no packet
# can be held then: RX_VK_RECORDER=defer drains only through vk_work.h's macros and the replay lock)
BOUNDARY_OK = {
    "vk_coopmat.cpp": "the start-up probe: before any replay, its own vkCmd* direct (nothing held)",
    "vk_main.cpp": "create_swapchain: after device_wait_idle_locked() (vkDeviceWaitIdle through vk_work.h in vk_replay.cpp: drained)",
    "vk_shader.cpp": "program_cache_borrow's and a dropped try's own modules and layouts, which no recorded command uses",
    "vk_imgui.cpp": "its own font/logo texture views, which only its direct recordings use",
}
# (the names a boundary has: a new one in a vk_work.h file must be in RX_REC_BOUNDARIES)
BOUNDARY_NAME = re.compile(r"\b(vk(?:Begin|End|Reset)\w*|vkQueue\w+|vkWait\w+|vkDeviceWaitIdle|vkDestroy\w+|vkFree\w+|"
                           r"vkGetQueryPoolResults|vkGetQueueCheckpointDataNV|vkGetDeviceFaultInfoEXT|vkGetSemaphoreCounterValue|"
                           # ((Triforce) vmaFreeStatsString frees a CPU string (RX_VK_RT_MAP's map, a lab switch): no GPU object)
                           r"vkAcquireNextImageKHR|vma(?:Destroy|Free(?!StatsString)|Invalidate)\w*)\s*\(")


def code(text):
    """the text without // and /* */ comments (string literals in these files hold no comment markers)"""
    return re.sub(r"//[^\n]*", "", re.sub(r"/\*.*?\*/", "", text, flags=re.S))


def recorder_calls(text):
    m = re.search(r"#define RX_REC_CALLS\(V, A\)(.*?)\n\s*\nnamespace", text, re.S)
    if not m:
        raise SystemExit("RX_REC_CALLS not found in vk_recorder.h")
    return re.findall(r"\b[VA]\((vkCmd\w+)\)", m.group(1))


B_DIRECT_STMT = "::mkwvk::rec::boundary(::mkwvk::rec::B_DIRECT);"
# ((Triforce, P4) the boundaries whose arguments go through a counting macro of vk_work.h first: cmd_work.h work_begun, work_submitted)
COUNTED_BOUNDARIES = {"vkBeginCommandBuffer": "RX_WORK_BEGUN", "vkQueueSubmit2": "RX_WORK_SUBMIT"}
# ((Triforce, 11-22, the performance audit's SYNC-27) the boundaries that block on the GPU: after the drain their macro hands the
# driver's call and its arguments to a wrapper that times it (vk_work.h gpu_waits_vk, gpu_wait_kinds.h; tests/test_gpu_waits.py)
TIMED_BOUNDARIES = {"vkQueueWaitIdle": "queue_idle", "vkDeviceWaitIdle": "device_idle", "vkWaitForFences": "fences",
                    "vkWaitSemaphores": "semaphores", "vkGetQueryPoolResults": "query_results"}


C_COMMENT_OR_STRING = re.compile(r'//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])*\'', re.S)
UI_RECORD_CALL = re.compile(r"\bui\s*::\s*record(?:_to)?\s*\(")
# (NVIDIA NGX's create/evaluate: its own commands into cmd; ((Triforce) 12-02) DLSS frame generation's are NGX_VK_CREATE_DLSSG and
# NGX_VK_EVALUATE_DLSSG, helpers of nvsdk_ngx_helpers_dlssg_vk.h that are not named NGX_VULKAN_*_EXT)
# ((Triforce) and DLSS 5's feature 18, through NGX's own create and evaluate: vk_dlss.cpp nr_create_feature, nr_evaluate_feature)
NGX_RECORD_CALL = re.compile(r"\b(?:NGX_(?:VULKAN_\w+_EXT|VK_(?:CREATE|EVALUATE)_DLSSG)|"
                             r"NVSDK_NGX_VULKAN_(?:CreateFeature|EvaluateFeature))\s*\("
                             # ((Triforce) and its direct path, NrDirect: the FP16 model's own create and evaluate, d.create and
                             # d.evaluate through the forwarder, record into cmd as NGX's do)
                             r"|\bd\s*\.\s*(?:create|evaluate)\s*\(\s*d\s*\.\s*model_(?:create|evaluate)\b")
FFX_RECORD_CALL = re.compile(r"\bl\s*\.\s*dispatch\s*\(")   # (AMD FidelityFX's ffxDispatch, through its loaded pointer: its own commands into cmd)
XESS_RECORD_CALL = re.compile(r"\bl\s*\.\s*execute\s*\(")   # (Intel XeSS's xessVKExecute, through its loaded pointer: its own commands into cmd)
# ((Triforce, 12-08) vk_rt_scene.cpp: vkCmdBuildAccelerationStructuresKHR, vkCmdBuildMicromapsEXT and the transform feedback
# calls through the pointers it loads itself (RT_LOAD: as_build, mm_build, xfb_bind, xfb_begin, xfb_end), not vk_work.h: straight
# into cmd)
RT_RECORD_CALL = re.compile(r"(?<![\w.>:])(?:as_build|mm_build|xfb_bind|xfb_begin|xfb_end)\s*\(")
OPAQUE_RECORD_CALL = re.compile(UI_RECORD_CALL.pattern + "|" + NGX_RECORD_CALL.pattern + "|" + FFX_RECORD_CALL.pattern + "|" +
                                XESS_RECORD_CALL.pattern + "|" + RT_RECORD_CALL.pattern + r"|\bnr_(?:create|evaluate)_feature\s*\(")
B_DIRECT_BEFORE = re.compile(r"::\s*mkwvk\s*::\s*rec\s*::\s*boundary\s*\(\s*::\s*mkwvk\s*::\s*rec\s*::\s*B_DIRECT\s*\)\s*;\Z")


def blank_comments(text):
    return C_COMMENT_OR_STRING.sub(lambda m: m.group(0) if m.group(0)[0] in "\"'" else re.sub(r"[^\n]", " ", m.group(0)), text)


def statement_before(code, at):
    """the code up to the end of the statement before the one containing `at` (its ';', '{' or '}')"""
    return code[:max(code.rfind(";", 0, at), code.rfind("{", 0, at), code.rfind("}", 0, at)) + 1].rstrip()


def direct_unbounded(text, fname="vk_menu.cpp", call=UI_RECORD_CALL):
    """Recordings into a command buffer by code vk_work.h does not see (Dear ImGui's ui::record/record_to in vk_menu.cpp,
    NVIDIA NGX's NGX_VULKAN_*_EXT in vk_dlss.cpp; any spacing, split over lines) whose statement before is not the
    B_DIRECT boundary. Comments are blanked first (newlines kept): a boundary in a // or /* */ comment does not count"""
    code = blank_comments(text)
    sites = list(call.finditer(code))
    if not sites:
        return ["%s: no recording call found (the B_DIRECT check needs updating)" % fname]
    return ["%s:%d: a direct recording without boundary(B_DIRECT) as the statement just before" % (fname, code.count("\n", 0, m.start()) + 1)
            for m in sites if not B_DIRECT_BEFORE.search(statement_before(code, m.start()))]


def opaque_unregistered(text, fname):
    """note_work() written out by hand marks commands vk_work.h did not see: each must follow a call this test knows
    (OPAQUE_RECORD_CALL), so a new library recording into the command buffer has to be added here, with its boundary.
    ((Triforce, P4) note_work(cmd): counted in the command buffer the library recorded into, cmd_work.h)"""
    code = blank_comments(text)
    bad = []
    for m in re.finditer(r"(?<![\w:])(?:::\s*mkwvk\s*::\s*)?note_work\s*\([^;()]*\)\s*;", code):
        if not OPAQUE_RECORD_CALL.search(code[max(0, m.start() - 600):m.start()]):   # (in the few statements before it)
            bad.append("%s:%d: note_work() after a recording this test does not know: add it to OPAQUE_RECORD_CALL with a "
                       "B_DIRECT boundary" % (fname, code.count("\n", 0, m.start()) + 1))
    return bad


def check_sources():
    rec = (VK / "vk_recorder.h").read_text(encoding="utf-8")
    work = (VK / "vk_work.h").read_text(encoding="utf-8")
    calls = recorder_calls(rec)
    if len(calls) != len(set(calls)):
        raise SystemExit("RX_REC_CALLS names a call twice")
    macros = dict(re.findall(r"#define (vkCmd\w+)\(\.\.\.\) (.*)", work))
    problems = []
    if set(macros) != set(calls):
        problems.append("vk_work.h's macros and RX_REC_CALLS differ: only in vk_work.h %s, only in vk_recorder.h %s"
                        % (sorted(set(macros) - set(calls)), sorted(set(calls) - set(macros))))
    for f, body in macros.items():
        # ((Triforce, P4) the commands that do GPU work pass their arguments through RX_WORK_ON, which counts the command buffer)
        # ((Triforce, 11-26, C15) a push and a bind are told to capturepushkeep.h first, in capture_keep_vk's wrappers, which
        # call the packer's route with the same arguments, each evaluated once)
        kept = {"vkCmdPushConstants": "push", "vkCmdBindPipeline": "bind"}.get(f)
        if kept and body.strip() == "(::mkwvk::capture_keep_vk::%s(__VA_ARGS__))" % kept:
            wrapper = work[work.index("inline void %s(VkCommandBuffer cmd" % kept):]
            wrapper = wrapper[:wrapper.index("\n}\n")]
            if "::mkwvk::rec::rx_%s(cmd, " % f not in wrapper:
                problems.append("vk_work.h: %s's wrapper does not call its packer" % f)
            if "::vkx::" in wrapper:
                problems.append("vk_work.h: %s's wrapper calls the driver directly" % f)
            continue
        if "::mkwvk::rec::rx_%s(__VA_ARGS__)" % f not in body and "::mkwvk::rec::rx_%s(RX_WORK_ON(__VA_ARGS__))" % f not in body:
            problems.append("vk_work.h: %s does not call its packer: %s" % (f, body))
        if "::vkx::" in body:
            problems.append("vk_work.h: %s calls the driver directly" % f)
    for f in calls:   # (each packer defined: generated for V, written for A)
        written = "RX_REC_PACKER void pk_%s(" % f in rec and "auto& rx_%s = Route<::vkx::%s, pk_%s>::call;" % (f, f, f) in rec
        if not re.search(r"\bV\(%s\)" % f, rec) and not written:
            problems.append("vk_recorder.h: no packer for %s" % f)
    # (defer) the boundaries: RX_REC_BOUNDARIES and vk_work.h's drain-first macros agree
    m = re.search(r"#define RX_REC_BOUNDARIES\(K, M\)(.*?)\n\s*\n", rec, re.S)
    if not m:
        raise SystemExit("RX_REC_BOUNDARIES not found in vk_recorder.h")
    bounds = dict((f, k) for k, f in re.findall(r"\b([KM])\((\w+)\)", m.group(1)))
    # ((Triforce, P4) a begin and a submit pass their arguments through RX_WORK_BEGUN / RX_WORK_SUBMIT, which count them: cmd_work.h)
    bmacros = dict(re.findall(r"#define (\w+)\(\.\.\.\) \(::mkwvk::rec::boundary\(::mkwvk::rec::B_\w+\), (::vkx::|::)\w+\("
                              r"(?:RX_WORK_\w+\()?__VA_ARGS__\)?\)\)", work))
    for f, wrapper in TIMED_BOUNDARIES.items():   # ((Triforce, 11-22, SYNC-27) drained first, then the driver's own call, timed)
        if "#define %s(...) (::mkwvk::rec::boundary(::mkwvk::rec::B_%s), ::mkwvk::gpu_waits_vk::%s(::vkx::%s, __VA_ARGS__))" % (f, f, wrapper, f) in work:
            bmacros[f] = "::vkx::"
        else:
            problems.append("vk_work.h: %s's macro does not drain and then call the driver through its timed wrapper" % f)
    for f, q in bmacros.items():
        if f in TIMED_BOUNDARIES:
            continue
        args = "%s(__VA_ARGS__)" % COUNTED_BOUNDARIES[f] if f in COUNTED_BOUNDARIES else "__VA_ARGS__"
        if "#define %s(...) (::mkwvk::rec::boundary(::mkwvk::rec::B_%s), %s%s(%s))" % (f, f, q, f, args) not in work:
            problems.append("vk_work.h: %s's macro calls another function" % f)
    if set(bmacros) != set(bounds) or any(bmacros[f] != ("::vkx::" if k == "K" else "::") for f, k in bounds.items() if f in bmacros):
        problems.append("vk_work.h's boundary macros and RX_REC_BOUNDARIES differ: only in vk_work.h %s, only in vk_recorder.h %s"
                        % (sorted(set(bmacros) - set(bounds)), sorted(set(bounds) - set(bmacros))))
    unwrapped = {}
    unbounded = {}
    routed = 0
    for path in sorted(VK.glob("*.cpp")) + sorted(VK.glob("*.h")):
        if path.name in ("vk_recorder.h", "vk_work.h", "vk_loader.h"):
            continue
        text = code(path.read_text(encoding="utf-8", errors="replace"))
        used = sorted(set(re.findall(r"\b(vkCmd\w+)\s*\(", text)))
        bused = sorted(set(BOUNDARY_NAME.findall(text)))
        if path.suffix == ".h":   # (a header's calls would be changed or not by the file including it: none make any)
            if used or bused:
                problems.append("%s (a header) calls %s: move them into a .cpp that includes vk_work.h" % (path.name, used + bused))
            continue
        if '#include "vk_work.h"' in text:
            routed += 1
            bad = [c for c in used if c not in macros]
            if bad:
                problems.append("%s calls %s, which vk_work.h does not route through the recorder" % (path.name, bad))
            bad = [c for c in bused if c not in bounds]
            if bad:
                problems.append("%s calls %s, which vk_work.h does not drain before (RX_REC_BOUNDARIES)" % (path.name, bad))
            last = text.rfind("#include")
            if text.rfind('#include "vk_work.h"') != last:
                problems.append("%s: vk_work.h is not its last include" % path.name)
        else:
            if used:
                unwrapped[path.name] = used
            if bused:
                unbounded[path.name] = bused
    for name, used in unwrapped.items():
        why = UNWRAPPED_OK.get(name)
        print("not through the recorder: %s %s (%s)" % (name, ", ".join(used), why or "NOT EXPECTED"))
        if not why:
            problems.append("%s calls %s without vk_work.h: not through the recorder" % (name, used))
    for name in set(UNWRAPPED_OK) - set(unwrapped):
        print("(%s: now through the recorder, or no vkCmd* calls; its entry in UNWRAPPED_OK can go)" % name)
    for name, used in unbounded.items():
        why = BOUNDARY_OK.get(name)
        print("boundaries without a drain: %s %s (%s)" % (name, ", ".join(used), why or "NOT EXPECTED"))
        if not why:
            problems.append("%s calls %s without vk_work.h: RX_VK_RECORDER=defer would not drain before them" % (name, used))
    for name in set(BOUNDARY_OK) - set(unbounded):
        print("(%s: no boundary calls without vk_work.h now; its entry in BOUNDARY_OK can go)" % name)
    # (vk_imgui.cpp's entries above hold only if every Dear ImGui recording starts after a B_DIRECT boundary)
    menu = (VK / "vk_menu.cpp").read_text(encoding="utf-8")
    problems += direct_unbounded(menu)
    # (controls: each way of losing the last boundary must be caught: a line comment, a block comment over lines,
    # removal with the call spaced `ui::record_to (`, removal with the call split over lines)
    last = menu.rindex(B_DIRECT_STMT)
    gone = menu[:last] + menu[last + len(B_DIRECT_STMT):]
    call = gone.index("ui::record_to(", last)
    for what, broken in (("in a line comment", menu[:last] + "// " + menu[last:]),
                         ("in a block comment over lines", menu[:last] + "/*\n" + B_DIRECT_STMT + "\n*/" + gone[last:]),
                         ("removed, call spaced", gone[:call] + "ui::record_to (" + gone[call + 14:]),
                         ("removed, call split over lines", gone[:call] + "ui::record_to\n    (" + gone[call + 14:])):
        if not direct_unbounded(broken):
            problems.append("the B_DIRECT check missed a boundary " + what)
    # (NVIDIA NGX records into cmd itself as well: each create/evaluate after a B_DIRECT boundary; control: one removed)
    dlss = (VK / "vk_dlss.cpp").read_text(encoding="utf-8")
    problems += direct_unbounded(dlss, "vk_dlss.cpp", NGX_RECORD_CALL)
    if B_DIRECT_STMT in dlss and not direct_unbounded(dlss.replace(B_DIRECT_STMT, "", 1), "vk_dlss.cpp", NGX_RECORD_CALL):
        problems.append("the B_DIRECT check missed an NGX recording without its boundary")
    # ((Triforce) DLSS 5: feature 18's create and evaluate, each after its own boundary; control: each boundary removed)
    for name in ("NVSDK_NGX_VULKAN_CreateFeature", "NVSDK_NGX_VULKAN_EvaluateFeature", "d.create", "d.evaluate"):
        site = dlss.index(name + "(")
        boundary = dlss.rindex(B_DIRECT_STMT, 0, site)
        broken = dlss[:boundary] + dlss[boundary + len(B_DIRECT_STMT):]
        if not direct_unbounded(broken, "vk_dlss.cpp", NGX_RECORD_CALL):
            problems.append("the B_DIRECT check missed an NR recording without its boundary: " + name)
    # ((Triforce) 12-02) frame generation's create and evaluate are among the NGX calls, each after its own boundary and followed by
    # note_work; control: the boundary before the last of them removed is caught
    fg_calls = [m.start() for m in NGX_RECORD_CALL.finditer(blank_comments(dlss)) if "DLSSG" in m.group(0)]
    if len(fg_calls) < 2:
        problems.append("vk_dlss.cpp: fewer than two NGX_VK_*_DLSSG calls found: update NGX_RECORD_CALL")
    else:
        last_fg = dlss.rindex(B_DIRECT_STMT, 0, dlss.index("NGX_VK_EVALUATE_DLSSG("))
        if not direct_unbounded(dlss[:last_fg] + dlss[last_fg + len(B_DIRECT_STMT):], "vk_dlss.cpp", NGX_RECORD_CALL):
            problems.append("the B_DIRECT check missed a DLSS frame generation evaluate without its boundary")
        clean = blank_comments(dlss)
        for name in ("NGX_VK_CREATE_DLSSG(", "NGX_VK_EVALUATE_DLSSG("):
            at = clean.index(name)
            if "note_work(cmd);" not in clean[at:at + 200]:
                problems.append("vk_dlss.cpp: %s is not followed by note_work(cmd)" % name[:-1])
    # (AMD FSR 4 records into cmd through ffxDispatch: after a B_DIRECT boundary; control: that boundary removed)
    fsr4 = (VK / "vk_fsr4.cpp").read_text(encoding="utf-8")
    problems += direct_unbounded(fsr4, "vk_fsr4.cpp", FFX_RECORD_CALL)
    if not FFX_RECORD_CALL.search(blank_comments(fsr4)):
        problems.append("vk_fsr4.cpp: no ffxDispatch call (l.dispatch) found: update FFX_RECORD_CALL")
    elif not direct_unbounded(fsr4.replace(B_DIRECT_STMT, "", 1), "vk_fsr4.cpp", FFX_RECORD_CALL):
        problems.append("the B_DIRECT check missed an ffxDispatch recording without its boundary")
    # (Intel XeSS records into cmd through xessVKExecute: after a B_DIRECT boundary; control: that boundary removed)
    xess = (VK / "vk_xess.cpp").read_text(encoding="utf-8")
    problems += direct_unbounded(xess, "vk_xess.cpp", XESS_RECORD_CALL)
    if not XESS_RECORD_CALL.search(blank_comments(xess)):
        problems.append("vk_xess.cpp: no xessVKExecute call (l.execute) found: update XESS_RECORD_CALL")
    elif not direct_unbounded(xess.replace(B_DIRECT_STMT, "", 1), "vk_xess.cpp", XESS_RECORD_CALL):
        problems.append("the B_DIRECT check missed an xessVKExecute recording without its boundary")
    # ((Triforce, 12-08) the ray tracing scene part builds its acceleration structures and micromaps, and its transform feedback
    # captures, into cmd through its own pointers: each after a B_DIRECT boundary, so the barriers, dispatches and instance
    # writes recorded before it through vk_work.h reach cmd first; control: one boundary removed)
    scene = (VK / "vk_rt_scene.cpp").read_text(encoding="utf-8")
    problems += direct_unbounded(scene, "vk_rt_scene.cpp", RT_RECORD_CALL)
    if not RT_RECORD_CALL.search(blank_comments(scene)):
        problems.append("vk_rt_scene.cpp: no as_build / mm_build call found: update RT_RECORD_CALL")
    elif not direct_unbounded(scene.replace(B_DIRECT_STMT, "", 1), "vk_rt_scene.cpp", RT_RECORD_CALL):
        problems.append("the B_DIRECT check missed an acceleration structure build without its boundary")
    # (and any other recording vk_work.h does not see must be registered: every hand-written note_work() follows a known one)
    for path in sorted(VK.glob("*.cpp")):
        problems += opaque_unregistered(path.read_text(encoding="utf-8"), path.name)
    for control in ("note_work();", "note_work(cmd);", "::mkwvk::note_work( cmd );"):
        if not opaque_unregistered("void f() {\n    some_sdk_record(cmd);\n    %s\n}\n" % control, "control.cpp"):
            problems.append("the note_work() registry missed an unknown recording (%s)" % control)
    if problems:
        raise SystemExit("\n".join(problems))
    print("PASS sources: %d calls packed and %d boundaries drained, each with its vk_work.h macro; every call in the %d vk_work.h "
          "files routed; no header calls either" % (len(calls), len(bounds), routed))
    return calls


def test_loader():
    """vk_loader.h without windows.h and the Win32 surface: the same declarations, on any system"""
    text = (VK / "vk_loader.h").read_text(encoding="utf-8")
    text = text.replace("#ifdef _WIN32\n#define VK_USE_PLATFORM_WIN32_KHR", "#if 0\n#define VK_USE_PLATFORM_WIN32_KHR", 1)
    text = text.replace("#include <windows.h>\n", "", 1)
    # (its windows.h switches go too: unused without windows.h, and MinGW's libstdc++ defines NOMINMAX itself (-Werror))
    text = text.replace("#define WIN32_LEAN_AND_MEAN\n#define NOMINMAX\n", "", 1)
    if "windows.h" in text or "#if 0" not in text or "#define NOMINMAX" in text:
        raise SystemExit("vk_loader.h's shape changed: update test_loader()")
    return text


def build(cxx, headers, out, recorder_text, name, extra=(), work_text=None):
    d = out / name
    d.mkdir()
    (d / "vk_loader.h").write_text(test_loader(), encoding="utf-8")
    (d / "vk_work.h").write_text(work_text or (VK / "vk_work.h").read_text(encoding="utf-8"), encoding="utf-8")
    (d / "cmd_work.h").write_text((VK / "cmd_work.h").read_text(encoding="utf-8"), encoding="utf-8")   # ((Triforce, P4) vk_work.h's)
    for h in ("gpu_wait_kinds.h", "lab_ab.h"):   # ((Triforce, 11-22, SYNC-27) vk_work.h's wait wrappers, and the knob they read)
        (d / h).write_text((VK / h).read_text(encoding="utf-8"), encoding="utf-8")
    (d / "lock_census.h").write_text((VK / "lock_census.h").read_text(encoding="utf-8"), encoding="utf-8")   # ((Triforce, THREAD-68) vk_recorder.h's)
    (d / "new_wait.h").write_text((VK / "new_wait.h").read_text(encoding="utf-8"), encoding="utf-8")   # ((Triforce, OS-04) vk_recorder.h's)
    # ((Triforce, 11-26, C15) vk_recorder.h's and cmd_work.h's: the capture push a command buffer holds)
    (d / "capturepushkeep.h").write_text((VK / "capturepushkeep.h").read_text(encoding="utf-8"), encoding="utf-8")
    (d / "vk_recorder.h").write_text(recorder_text, encoding="utf-8")
    exe = d / "recorder_sync_test.exe"
    cmd = [cxx, "-std=c++20", "-O2", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function", "-Wno-missing-field-initializers", "-DVK_NO_PROTOTYPES",
           "-D_CRT_SECURE_NO_WARNINGS",
           *extra, "-I" + str(d), "-I" + str(headers), str(ROOT / "tests" / "recorder_sync_test.cpp"), "-o", str(exe)]
    r = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    if r.returncode:
        raise SystemExit("%s: the build failed:\n%s" % (name, r.stdout))
    return exe


def run(exe, env_mode, *args, parallel=None, timeout=600):
    env = dict(os.environ)
    for k in ("RX_VK_RECORDER", "RX_VK_PARALLEL", "RX_VK_RECORDER_POISON", "RX_VK_RECORDER_RING_MB", "RX_VK_RECORDER_STATS"):
        env.pop(k, None)
    if env_mode:
        env["RX_VK_RECORDER"] = env_mode
    if parallel:
        env["RX_VK_PARALLEL"] = parallel
    try:
        return subprocess.run([str(exe), *args], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, env=env, timeout=timeout)
    except subprocess.TimeoutExpired as e:   # (a hang: reported as exit code None)
        out = e.stdout.decode(errors="replace") if isinstance(e.stdout, bytes) else (e.stdout or "")
        return subprocess.CompletedProcess(e.cmd, None, out + "\nTIMEOUT after %d s" % timeout)


# (the environment runs: RX_VK_RECORDER, RX_VK_PARALLEL; the mode the renderer reads; the log lines it must write, once)
ENV_RUNS = (
    ("sync", None, "env mode 1", ()),
    (None, None, "env mode 0", ()),
    ("defer", None, "env mode 2", ("LOG: vk: RX_VK_RECORDER=defer:",)),
    ("defer", "1", "env mode 2", ("LOG: vk: RX_VK_RECORDER=defer:",)),
    # (Triforce, 11-15: beside the helper threads too, no longer refused: a parallel replay's segments make their calls directly)
    ("defer", "4", "env mode 2", ("LOG: vk: RX_VK_RECORDER=defer:",)),
    ("thread", None, "env mode 3", ("LOG: vk: RX_VK_RECORDER=thread: vkCmd* packed",)),
    ("thread", "1", "env mode 3", ("LOG: vk: RX_VK_RECORDER=thread: vkCmd* packed",)),
    ("thread", "4", "env mode 3", ("LOG: vk: RX_VK_RECORDER=thread: vkCmd* packed",)),
)


def env_run_ok(exe, env_mode, parallel, want, logs, show=True):
    r = run(exe, env_mode, parallel=parallel)
    if show:
        print("---- RX_VK_RECORDER=%s RX_VK_PARALLEL=%s\n%s" % (env_mode or "(unset)", parallel or "(unset)", r.stdout.rstrip()))
    lines = r.stdout.splitlines()
    ok = r.returncode == 0 and want in lines and "ALL PASS" in lines
    for l in logs:   # (exactly once)
        ok = ok and sum(1 for x in lines if x.startswith(l)) == 1
    if not logs:
        ok = ok and not any(x.startswith(("LOG: vk: RX_VK_RECORDER=defer", "LOG: vk: RX_VK_RECORDER=thread: vkCmd* packed")) for x in lines)
    ok = ok and not any(" refused" in x for x in lines if x.startswith("LOG: vk: RX_VK_RECORDER="))   # (never refused now)
    return ok, r


UNORDERED_END = "    default: return false;   // (unordered: the end of the list)"


def unordered_calls(rec):
    """the calls rec::unordered() lists (made by the producer without waiting for the recorder)"""
    m = re.search(r"constexpr bool unordered\(Bound k\) \{(.*?)\n\}", rec, re.S)
    if not m or UNORDERED_END not in m.group(1):
        raise SystemExit("rec::unordered() not found, or its shape changed")
    return re.findall(r"^    case B_(\w+): return true;", m.group(1), re.M)


def unordered_too(rec, f):
    """vk_recorder.h with f among the calls the producer makes without waiting for the recorder"""
    return broken(rec, UNORDERED_END, "    case B_%s: return true;\n%s" % (f, UNORDERED_END), "unordered")


def no_wait(work_h, f):
    """vk_work.h with f's boundary macro calling the driver at once (no drain, no wait)"""
    args = "%s(__VA_ARGS__)" % COUNTED_BOUNDARIES[f] if f in COUNTED_BOUNDARIES else "__VA_ARGS__"
    return broken(work_h, "#define %s(...) (::mkwvk::rec::boundary(::mkwvk::rec::B_%s), ::vkx::%s(%s))" % (f, f, f, args),
                  "#define %s(...) (::vkx::%s(%s))" % (f, f, args), f)


EXIT_LINES = ("recorder parked in idle() holding sleep_mu: 1; ExitProcess", "DLL detach: the global destructors ran to the end")


def exit_test(cxx, headers, out, recorder_text, name):
    """(Windows) recorder_exit_test.cpp's DLL and exe built with this vk_recorder.h; (ok, what it printed); None elsewhere"""
    if os.name != "nt":
        return None
    d = out / name
    d.mkdir()
    (d / "vk_loader.h").write_text(test_loader(), encoding="utf-8")
    (d / "vk_work.h").write_text((VK / "vk_work.h").read_text(encoding="utf-8"), encoding="utf-8")
    (d / "cmd_work.h").write_text((VK / "cmd_work.h").read_text(encoding="utf-8"), encoding="utf-8")   # ((Triforce, P4) vk_work.h's)
    for h in ("gpu_wait_kinds.h", "lab_ab.h"):   # ((Triforce, 11-22, SYNC-27) vk_work.h's wait wrappers, and the knob they read)
        (d / h).write_text((VK / h).read_text(encoding="utf-8"), encoding="utf-8")
    (d / "lock_census.h").write_text((VK / "lock_census.h").read_text(encoding="utf-8"), encoding="utf-8")   # ((Triforce, THREAD-68) vk_recorder.h's)
    (d / "new_wait.h").write_text((VK / "new_wait.h").read_text(encoding="utf-8"), encoding="utf-8")   # ((Triforce, OS-04) vk_recorder.h's)
    # ((Triforce, 11-26, C15) vk_recorder.h's and cmd_work.h's: the capture push a command buffer holds)
    (d / "capturepushkeep.h").write_text((VK / "capturepushkeep.h").read_text(encoding="utf-8"), encoding="utf-8")
    (d / "vk_recorder.h").write_text(recorder_text, encoding="utf-8")
    src = str(ROOT / "tests" / "recorder_exit_test.cpp")
    flags = ["-std=c++20", "-O2", "-Wall", "-Wextra", "-Werror", "-DVK_NO_PROTOTYPES", "-D_CRT_SECURE_NO_WARNINGS"]
    for cmd in ([cxx, *flags, "-shared", "-DRX_EXIT_DLL", "-I" + str(d), "-I" + str(headers), src, "-o", str(d / "rx_exit.dll")],
                [cxx, *flags, src, "-o", str(d / "rx_exit.exe")]):
        r = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        if r.returncode:
            raise SystemExit("%s: the exit fixture's build failed:\n%s" % (name, r.stdout))
    try:   # (the watchdog: only this child is ended)
        r = subprocess.run([str(d / "rx_exit.exe"), str(d / "rx_exit.dll")], stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                           text=True, timeout=20)
    except subprocess.TimeoutExpired:
        return False, "TIMEOUT: the process did not end within 20 s of ExitProcess"
    lines = r.stdout.splitlines()
    return r.returncode == 0 and all(l in lines for l in EXIT_LINES), "exit code %s: %s" % (r.returncode, " | ".join(lines))


def broken(text, old, new, what):
    if text.count(old) != 1:
        raise SystemExit("vk_recorder.h's shape changed (%s): update the broken variants" % what)
    return text.replace(old, new)


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--cxx", default="clang++")
    p.add_argument("--headers", required=True, help="the Vulkan headers' include folder")
    p.add_argument("--bench", type=int, default=0, help="also time the packets: N draws a run")
    p.add_argument("--overlap", type=int, default=0, help="also model the overlap: F frames a run")
    a = p.parse_args()
    check_sources()

    work = ROOT / "work"
    work.mkdir(exist_ok=True)
    out = Path(tempfile.mkdtemp(prefix="recorder-sync-", dir=work))
    rec = (VK / "vk_recorder.h").read_text(encoding="utf-8")
    exe = build(a.cxx, a.headers, out, rec, "real")
    failed = False
    for env_mode, parallel, want, logs in ENV_RUNS:
        if not env_run_ok(exe, env_mode, parallel, want, logs)[0]:
            failed = True
    if failed:
        raise SystemExit("FAIL: the packed calls differ from the direct ones, or the mode or its log line is wrong")
    ex = exit_test(a.cxx, a.headers, out, rec, "exit")
    if ex is None:
        print("---- exit with the recorder parked: SKIP (not Windows)")
    else:
        print("---- exit with the recorder parked in idle() holding its lock, then ExitProcess: %s" % ex[1])
        if not ex[0]:
            raise SystemExit("FAIL: the process does not end cleanly with the recorder parked")
        old = broken(broken(rec, "inline Recorder& g_rec = *new Recorder;", "inline Recorder g_rec;", "g_rec"),
                     "    // (no destructor: the recorder lives as long as the process, below)\n",
                     "    ~Recorder() {\n        if (th.joinable()) {\n            stop_req.store(true);\n            wake();\n            th.join();\n"
                     "        }\n        if (base) ::operator delete(base, std::align_val_t(64));\n    }\n", "dtor")
        ob = exit_test(a.cxx, a.headers, out, old, "exit_broken")
        print("---- broken: the old global recorder with its destructor (wake, join) -> %s\n  %s" % ("caught" if not ob[0] else "NOT CAUGHT", ob[1]))
        if ob[0]:
            raise SystemExit("FAIL: the exit test passes the old destructor")
    r = run(exe, None, "--throw", timeout=60)   # (the recorder thread's exception: loud, exit code 3)
    print("---- --throw: exit code %s\n%s" % (r.returncode, r.stdout.rstrip()))
    if r.returncode != 3 or "FATAL: RX_VK_RECORDER=thread" not in r.stdout:
        raise SystemExit("FAIL: an exception on the recorder thread did not end the process loudly")

    work_h = (VK / "vk_work.h").read_text(encoding="utf-8")
    # (each: what is broken, vk_recorder.h, vk_work.h, the environment it runs in)
    variants = [
        ("shallow copies (dup hands the caller's pointer on)",
         broken(rec, "        std::memcpy(static_cast<void*>(d), p, sizeof(T) * n);\n        return d;\n",
                "        (void)d;\n        return p;\n", "dup"), work_h, ("sync", None)),
        ("descriptor writes' image infos not copied",
         broken(rec, "c[i].pImageInfo = e.dup(w[i].pImageInfo, w[i].descriptorCount);",
                "c[i].pImageInfo = w[i].pImageInfo;", "push descriptors"), work_h, ("sync", None)),
        ("fallback without the drain (order)",
         broken(rec, "    else drain();\n    t_arena().fallbacks++;", "    t_arena().fallbacks++;", "fallback"), work_h, ("sync", None)),
        ("defer: no drain before vkEndCommandBuffer",
         rec, no_wait(work_h, "vkEndCommandBuffer"), (None, None)),
        ("defer: the replay lock let go without a drain",
         broken(rec, "        boundary(B_REPLAY_UNLOCK);\n        t_prod = nullptr;", "        t_prod = nullptr;", "unlock"), work_h, (None, None)),
        ("defer: exception safety broken (a throwing chunk allocation)",
         broken(broken(rec, "::operator new(cap, std::align_val_t(64), std::nothrow)", "::operator new(cap, std::align_val_t(64))", "new"),
                "void* alloc(size_t n, size_t align) noexcept {", "void* alloc(size_t n, size_t align) {", "noexcept"), work_h, (None, None)),
        ("defer: an allocation failure's call made before the held ones (no drain)",
         broken(rec, "            if (md == DEFER) drain();   // (what is held first", "            if (0) drain();   // (what is held first",
                "failure drain"), work_h, (None, None)),
        ("defer: nothing run before a parallel replay's segments (segments_begin left empty)",
         broken(rec, "inline void segments_begin() { boundary(B_PAR); }", "inline void segments_begin() {}", "segments_begin"), work_h,
         (None, None)),
        # (the recorder thread's: run with --only thread)
        ("thread: no wait before vkEndCommandBuffer", rec, no_wait(work_h, "vkEndCommandBuffer"), ("--only", None)),
        ("thread: no wait before vkQueueSubmit2", rec, no_wait(work_h, "vkQueueSubmit2"), ("--only", None)),
        ("thread: the replay lock let go without waiting for the recorder",
         broken(rec, "        boundary(B_REPLAY_UNLOCK);\n        t_prod = nullptr;", "        t_prod = nullptr;", "unlock"), work_h, ("--only", None)),
        ("thread: a command pool reset without waiting for the recorder", rec, no_wait(work_h, "vkResetCommandPool"), ("--only", None)),
        ("thread: no backpressure (the ring overwritten)",
         broken(broken(rec, "    void wait_room(uint64_t need) {\n", "    void wait_room(uint64_t need) {\n        if (need) return;\n", "room"),
                "        lim = base + off + room;", "        lim = base + off + tail;", "lim"), work_h,
         ("--only", None)),
        ("thread: a packet bigger than its room written into the ring when it has more free (the room not the limit)",
         broken(rec, "        lim = base + off + room;", "        lim = base + off + std::min<uint64_t>(tail, cap - (w - r_seen));",
                "room limit"), work_h, ("--only", None)),
        ("thread: no join at teardown", broken(rec, "    th.join();\n    ready.store(false);", "    ready.store(false);", "join"), work_h,
         ("--only", None)),
        ("thread: the recorder thread's exception swallowed",
         broken(rec, "        recorder_fatal(e.what());", "        (void)e;", "fatal"), work_h, ("--throw", None)),
        # (rec::unordered(): a call that does depend on the ring added to it must fail a check)
        ("thread: vkQueueSubmit2 made without waiting (added to unordered())", unordered_too(rec, "vkQueueSubmit2"), work_h, ("--only", None)),
        ("thread: direct recording (Dear ImGui) without waiting (B_DIRECT added to unordered())", unordered_too(rec, "DIRECT"), work_h,
         (None, None)),
        ("thread: vkDestroyBuffer made without waiting (added to unordered())", unordered_too(rec, "vkDestroyBuffer"), work_h, ("--only", None)),
        ("thread: vkEndCommandBuffer made without waiting (added to unordered())", unordered_too(rec, "vkEndCommandBuffer"), work_h, ("--only", None)),
        ("thread: vkGetQueryPoolResults made without waiting (added to unordered())", unordered_too(rec, "vkGetQueryPoolResults"), work_h,
         ("--only", None)),
    ] + [  # (the calls it lists made with a wait after all (boundary() ignoring unordered()): the check that each runs with packets
        # in flight must fail; with none listed, nothing to check)
        ("thread: the calls of unordered() (%s) waiting after all" % ", ".join(unordered_calls(rec)),
         broken(rec, "        else if (unordered(k)) return;\n", "", "skip"), work_h, ("--only", None))
    ][:1 if unordered_calls(rec) else 0] + [
        ("thread: the ring not run before a parallel replay's segments (segments_begin left empty)",
         broken(rec, "inline void segments_begin() { boundary(B_PAR); }", "inline void segments_begin() {}", "segments_begin"), work_h,
         ("--only", None)),
    ]
    for i, (what, text, wtext, (env_mode, parallel)) in enumerate(variants):
        exe_b = build(a.cxx, a.headers, out, text, "broken%d" % i, work_text=wtext)
        if env_mode == "--only":
            r = run(exe_b, None, "--only", "thread", timeout=120)
            caught = r.returncode != 0
        elif env_mode == "--throw":
            r = run(exe_b, None, "--throw", timeout=30)
            caught = not (r.returncode == 3 and "FATAL: RX_VK_RECORDER=thread" in r.stdout)
        else:
            r = run(exe_b, env_mode)
            caught = r.returncode != 0
        lines = [l for l in r.stdout.splitlines() if l.startswith(("MISMATCH", "FAIL", "PASS sync", "PASS deferred", "env mode", "TIMEOUT",
                                                                     "the recorder"))]
        if not lines:
            lines = ["(no output: exit code %s)" % r.returncode]
        print("---- broken: %s -> %s (exit code %s)\n  %s" % (what, "caught" if caught else "NOT CAUGHT", r.returncode, "\n  ".join(lines[:6])))
        if not caught:
            raise SystemExit("FAIL: a broken recorder (%s) passed" % what)
    if a.bench or a.overlap:   # (with the renderer's CPU flags, nx2/build.py's CPU: RX_MARCH or x86-64-v3)
        fast = build(a.cxx, a.headers, out, rec, "bench", ["-march=" + os.environ.get("RX_MARCH", "x86-64-v3"), "-ffp-contract=off"])
        if a.bench:
            r = run(fast, None, "--bench", str(a.bench))
            print(r.stdout.rstrip())
        if a.overlap:
            r = run(fast, None, "--overlap", str(a.overlap))
            print(r.stdout.rstrip())
    shutil.rmtree(out, ignore_errors=True)
    print("PASS recorder sync: identical streams, poisoned caller memory, coverage, fallback order; broken variants caught")


if __name__ == "__main__":
    main()
