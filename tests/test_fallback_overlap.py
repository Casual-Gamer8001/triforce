"""Compile and run the mesh fallback's batches' slices (gpu/vk/fallback_overlap.h, RX_VK_FALLBACK_OVERLAP; no game/GPU), and check
the renderer and the shader translator still use them as the header says.

(Triforce) On a GPU without mesh shaders every task and mesh draw runs as compute that writes its records, then draws them; the
game's plants make many small ones, each alone behind its own barriers. Up to 8 direct ones in a row now take a slice each of the
one records area, their task stages run side by side behind one barrier, then their mesh stages, then their draws in order.

    python -I -B tests/test_fallback_overlap.py [--cxx clang++]
"""
import argparse
import os
import subprocess
import tempfile
from pathlib import Path

RUN_ALL_ARGS = ["--cxx", "{cxx}"]

ROOT = Path(__file__).resolve().parents[1]
SPIRV = "gpu/vk/eden/shader_recompiler/backend/spirv/"


def body(src, signature):
    """A function's text, from its signature to its closing brace at the line's start"""
    at = src.index(signature)
    return src[at:src.index("\n}\n", at)]


def fail(why):
    raise SystemExit("FAIL: " + why)


def check_source():
    """A slice's stride shift reaches every place the stages lay out or read a Soa or Aos record, the host pushes it, and a
    batch's slices are where its stages and its draws look"""
    needles = {
        SPIRV + "emit_spirv.h": ["constexpr u32 MESH_FALLBACK_FIT_SHIFT_PUSH_OFFSET = MESH_FALLBACK_PUSH_OFFSET + 24;",
                                 "constexpr u32 MESH_FALLBACK_PUSH_END = MESH_FALLBACK_PUSH_OFFSET + 32;",
                                 "constexpr u32 CAPTURE_PUSH_OFFSET = MESH_FALLBACK_PUSH_END;"],
        SPIRV + "spirv_emit_context.cpp": ["mesh_fallback_fit_shift_member_index = member_index++;",
                                           "MESH_FALLBACK_FIT_SHIFT_PUSH_OFFSET);"],
        SPIRV + "emit_spirv_mesh.cpp": [
            # (the epilogue's Soa lines, the allocator's check, and the generated vertex stage's Soa reads)
            "ctx.OpIMul(ctx.U32[1], word, fit_now)",
            "ctx.OpULessThanEqual(ctx.U1, base, fit_now)",
            "const Id stride_now{lines ? FallbackFitShifted(ctx, stride) : ctx.Const(stride)};"],
        "gpu/vk/capturepushkeep.h": ["constexpr uint32_t kOffset = 96, kSize = 16;"],
        "gpu/vk/vk_draw.cpp": [
            '#include "fallback_overlap.h"',
            "vkCmdDrawIndirect(cmd, fallback_draw_records, fallback_draw_offset, 1, sizeof(VkDrawIndirectCommand));",
            "c.offset + (VkDeviceSize)Shader::Backend::SPIRV::MESH_FALLBACK_DISPATCH_WORD * 4",
            "fallback_records_address = f->records_address + c.offset;",
            "const uint64_t records_alloc = records + 4096;",
            "fallback_draw_offset = 0, fallback_fit_shift = 0;   // ((Triforce) RX_VK_FALLBACK_OVERLAP: alone, the whole area)"],
        "gpu/vk/vk_replay.cpp": [
            "static const bool batches = fallback_batch_able();",
            "if (batches && fallback_batch_pending() && (h.size < 8 || !fallback_batch_goes_on(h.op, p + 8, h.size - 8)))",
            "if (batches && fallback_batch_pending()) fallback_batch_flush(cmd);"],
        "docs/development.md": ["| `RX_VK_FALLBACK_OVERLAP=<n>` |"],
    }
    for path, wanted in needles.items():
        src = (ROOT / path).read_text(encoding="utf-8")
        for needle in wanted:
            if needle not in src:
                fail(path + " no longer has: " + needle)
    mesh = (ROOT / (SPIRV + "emit_spirv_mesh.cpp")).read_text(encoding="utf-8")
    # (a Soa line stride left unshifted would write a slice's records into the next one's; an allocator's check against the
    # unshifted fit would let a slice's records run into the next one's header)
    if "ctx.Const(fit)" in body(mesh, "void WriteFallbackLines("):
        fail(SPIRV + "emit_spirv_mesh.cpp: WriteFallbackLines strides a line by the unshifted fit")
    if "ctx.Const(fit)" in body(mesh, "void MeshFallbackEpilogue("):
        fail(SPIRV + "emit_spirv_mesh.cpp: MeshFallbackEpilogue checks its records against the unshifted fit")

    draw = (ROOT / "gpu/vk/vk_draw.cpp").read_text(encoding="utf-8")
    replay = (ROOT / "gpu/vk/vk_replay.cpp").read_text(encoding="utf-8")
    # (the batch leaves out the counters' fills, and a GPU where some mesh draws are native, whatever the switch asks: a native
    # draw would go before the batch's. Its default is 8 only where the GPU has no mesh shaders)
    fn = body(draw, "bool fallback_overlap_able() {")
    for needle in ("Shader::Backend::SPIRV::MeshFallbackCounters()", "Shader::Backend::SPIRV::mesh_fallback_global_attributes",
                   "!dev.mesh_shader && dev.mesh_fallback", "(dev.task_mesh_fallback && dev.mesh_only_fallback)",
                   "all_fallback && !counters"):
        if needle not in fn:
            fail("vk_draw.cpp: fallback_overlap_able no longer checks " + needle)
    asked = body(draw, "int fallback_overlap_asked() {")
    if 'getenv("RX_VK_FALLBACK_OVERLAP")' not in asked or "!dev.mesh_shader && dev.mesh_fallback ? 8 : 0" not in asked:
        fail("vk_draw.cpp: RX_VK_FALLBACK_OVERLAP's default is no longer 8 where the GPU has no mesh shaders and 0 elsewhere")
    # (each recording batches or not, whole: its size read at its start, the lab's knob over it; the retired payloads reaped)
    if "fallback_overlap_recording();" not in body(draw, "void draw_begin_recording(int slot, VkCommandBuffer cmd, uint64_t value) {"):
        fail("vk_draw.cpp: a recording's begin no longer sets its batches' size")
    begin = body(draw, "void fallback_overlap_recording() {")
    for needle in ('lab_ab::value_of("fboverlap", asked)', "fallback_overlap_able() && ov >= 2", "fallback_slot_reap();"):
        if needle not in begin:
            fail("vk_draw.cpp: a recording's batches' size no longer has " + needle)
    # (both of a batched draw's stage kinds are pushed its slice's shift: the kept compute's push block, fallback_push_data,
    # set after the shift is, and the graphics draw's, push_constants)
    push = body(draw, "void fallback_push_data(const Program& p, uint32_t first, uint8_t* data) {")
    if "MESH_FALLBACK_FIT_SHIFT_PUSH_OFFSET, &fallback_fit_shift, 4);" not in push:
        fail("vk_draw.cpp: fallback_push_data no longer pushes the slice's shift to the kept compute")
    if "MESH_FALLBACK_FIT_SHIFT_PUSH_OFFSET, &fallback_fit_shift, 4);" not in body(draw, "void push_constants("):
        fail("vk_draw.cpp: the graphics draw's push constants no longer carry the slice's shift")
    keep = body(draw, "bool fallback_keep(")
    shift_at = keep.find("fallback_fit_shift = fallback_slice_shift();")
    push_at = keep.find("fallback_push_data(p, d.first_task, c.push);")
    if shift_at < 0 or push_at < 0 or shift_at > push_at:
        fail("vk_draw.cpp: fallback_keep pushes the kept compute's data before its slice's shift is set, or not at all")
    # (the batch's end: each slice's header, then the task stages side by side, then the mesh stages, each pushed its kept block
    # before it dispatches, with fallback_record's barriers between; then the draws in order)
    flush = body(draw, "void fallback_batch_flush(VkCommandBuffer cmd) {")
    stage = flush[flush.index("const auto stage = [&]"):]
    stage = stage[:stage.index("\n        };")]
    pushed = stage.find("vkCmdPushConstants(cmd, c.p->layout, c.p->push_stages, 0, kPushSize, c.push);")
    dispatched = [at for at in (stage.find("vkCmdDispatchIndirect("), stage.find("vkCmdDispatch(cmd, n, 1, 1);")) if at >= 0]
    if pushed < 0 or len(dispatched) != 2 or pushed > min(dispatched):
        fail("vk_draw.cpp: fallback_batch_flush no longer pushes the kept push block before each dispatch")
    if "checkpoint(cmd, *c.p, 'c');" not in stage:
        fail("vk_draw.cpp: the batch's compute is no longer checkpointed as fallback_record's push_constants marks it")
    order = ["full_barrier(cmd);   // (each slice's last draw has read it)",
             "vkCmdUpdateBuffer(cmd, c.records, c.offset, sizeof hdr, hdr);",
             "fallback_stage_barrier(cmd, VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT,",
             "for (size_t i = 0; i < run.size(); i++) stage(comps[i], false);",
             "fallback_stage_barrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,",
             "for (size_t i = 0; i < run.size(); i++) stage(comps[i], true);",
             "full_barrier(cmd);   // (the records and the draws' commands, which the draws read as indirect arguments)",
             "descriptors_disturbed();",
             "draw(cmd, e.s, e.d);"]
    at = 0
    for step in order:
        at = flush.find(step, at)
        if at < 0:
            fail("vk_draw.cpp: fallback_batch_flush no longer has, in order: " + step)
    # (a batch takes only compute that can wait beside others': no image read, no memory written, and a payload that fits a
    # slot's; never inside draw()'s own second draws; a draw taken has its after-draw guard disarmed, as the batch's end draws
    # it again)
    take = body(draw, "BatchTake fallback_batch_take(")
    if "fallback_compute_batchable(p) && fallback_fits_slice(p, d)" not in take:
        fail("vk_draw.cpp: fallback_batch_take no longer asks fallback_compute_batchable")
    if "pre_retarget_on || world_second_on" not in take:
        fail("vk_draw.cpp: fallback_batch_take batches inside the upscaler's retarget or the world UI's second draw")
    able = body(draw, "bool fallback_compute_batchable(const Program& p) {")
    for needle in ("texture_descriptors.empty()", "image_descriptors.empty()", "texture_buffer_descriptors.empty()",
                   "image_buffer_descriptors.empty()", "return !writes_memory(p);", "if (p.renodx) return false;"):
        if needle not in able:
            fail("vk_draw.cpp: fallback_compute_batchable no longer checks " + needle)
    if "fallback_overlap::kSlotTaskGroups" not in body(draw, "bool fallback_fits_slice(") or \
            "fallback_overlap::kSlotTaskGroups * p.fallback_payload_words" not in body(draw, "bool fallback_slot_buffers_of("):
        fail("vk_draw.cpp: a slot's payload and the draws a batch takes no longer agree on kSlotTaskGroups")
    # (a slot holds one payload: the one it outgrows, and a thread's last ones when it ends, are retired at the recording that
    # last used them, then destroyed once it completed. tests/test_fallback_buffer_cleanup.py runs it)
    slots = body(draw, "bool fallback_slot_buffers_of(")
    if "fallback_slot_retire(have, now);" not in slots or "sets.push_back" in slots:
        fail("vk_draw.cpp: an outgrown slot payload is kept for the thread's life, not retired")
    d = body(draw, "void draw(VkCommandBuffer cmd, NvnState& s, const DrawArgs& d) {")
    if "each_guard.cmd = VK_NULL_HANDLE;" not in d[d.index("fallback_batch_take(cmd, s, p, d)"):]:
        fail("vk_draw.cpp: a draw the batch took runs its after-draw guard before it is drawn")
    # (an occlusion count's draw counted once: where it is first asked, not again at the batch's end or made again alone)
    if "if (occ_live) occ_draw_enter_first();" not in d or \
            "if (!fallback_batch_records && !fallback_no_batch) occ_draw_enter();" not in body(draw, "void occ_draw_enter_first() {"):
        fail("vk_draw.cpp: a batched draw is counted twice by the occlusion queries")
    # (the upscaler before the bloom and the tone mapping's second recording come after the waiting draws, as in the stream)
    for at_point in ("    if (pre_now) {\n", "if (temporal_pre_composite(at.color[0], at.width, at.height, &k)) {\n"):
        after = d[d.index(at_point) + len(at_point):]
        if not after.lstrip().startswith("fallback_batch_flush(cmd);"):
            fail("vk_draw.cpp: the upscaler's points in draw() no longer draw a waiting batch first")

    # (the replay: only state and mesh draws the batch has room for go on through a batch; the counters only while no
    # occlusion query records at them; a part's end draws it first)
    goes = body(replay, "bool fallback_batch_goes_on(uint32_t op, const uint8_t* a, uint32_t avail) {")
    if "if (op == NOP_RESET_COUNTER || op == NOP_REPORT_COUNTER) return !occ_live;" not in goes or \
            "return fallback_batch_room(d.indirect || d.count_addr);" not in goes:
        fail("vk_replay.cpp: fallback_batch_goes_on lets counters through with the occlusion queries on, or indirect draws")
    for op in ("NOP_SET_RT", "NOP_UPDATE_UB", "NOP_DRAW,", "NOP_DRAW_IDX", "NOP_DRAW_INDIRECT", "NOP_DISPATCH", "NOP_BARRIER",
               "NOP_SIGNAL_EVENT", "NOP_WAIT_EVENT", "NOP_SET_TEX_POOL", "NOP_SET_SAMP_POOL", "NOP_COPY_B2B", "NOP_COPY_B2T",
               "NOP_COPY_T2B", "NOP_COPY_T2T", "NOP_CLEAR_COLOR", "NOP_CLEAR_DS", "NOP_CLEAR_BUF", "NOP_CLEAR_TEX", "NOP_END"):
        if op in goes:
            fail("vk_replay.cpp: fallback_batch_goes_on lets " + op + " through a waiting batch")
    split = body(replay, "void maybe_split(VkCommandBuffer& cmd) {")
    flush_at = split.find("    fallback_batch_flush(cmd);\n")
    if flush_at < 0 or flush_at > split.index("submit_recording(*rec_cur, false, 0, true);") or \
            flush_at > split.index("const bool open = in_pass && pass_carry_take();"):
        fail("vk_replay.cpp: a part ends with the fallback's draws still waiting in a batch")
    # (replay()'s and maybe_split's branches are the play profile's (a hash of their control flow): the batch's are in calls)
    loop = body(replay, "void replay(VkCommandBuffer& cmd, NvnState& s, const uint8_t* p, const uint8_t* end = nullptr) {")
    if "fallback_batch_end(cmd);" not in loop[:loop.index("nvn_op_hdr h;")] or \
            loop.index("fallback_batch_before(cmd, h, p);") > loop.index("if (h.size < 8) {") or \
            loop.index("fallback_batch_before(cmd, h, p);") > loop.index("switch (h.op) {"):
        fail("vk_replay.cpp: an op is replayed before a waiting batch it does not go on through is drawn, or the walk ends with one")
    for name, fn in (("replay", loop), ("maybe_split", split)):
        if "fallback_batch_pending()" in fn or "fallback_batch_goes_on(" in fn:
            fail("vk_replay.cpp: " + name + " has the batch's branches in it (its play profile no longer matches): calls only")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cxx", default=os.environ.get("CXX", "clang++"), help="GCC/Clang C++ compiler")
    args = parser.parse_args()
    check_source()
    with tempfile.TemporaryDirectory(prefix="fallback-overlap-") as tmp:
        exe = Path(tmp) / ("fallback-overlap.exe" if os.name == "nt" else "fallback-overlap")
        subprocess.run([args.cxx, "-std=c++20", "-Wall", "-Wextra", "-Werror",
                        str(ROOT / "tests/test_fallback_overlap.cpp"), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)
    print("PASS: the mesh fallback's batches: their slices, the shader's shift, the batch's wiring in the renderer and the replay")


if __name__ == "__main__":
    main()
