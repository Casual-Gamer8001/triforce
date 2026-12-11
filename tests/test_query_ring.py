"""(Triforce, 11-23) The recordings' timestamps through a ring the GPU copies them into (RX_VK_QUERY_RING, gpu/vk/vk_replay.cpp;
no game, no GPU).

vkGetQueryPoolResults cost about 0.6 ms a frame on AMD's Windows driver on the thread that replays the frame, and with the recorder
thread each call is a boundary that waits for it. A slot's next use copies its last use's timestamps into a mapped, host-coherent
ring before it resets them; the slot's turn after that reads them from memory. Read from the source:
- the ring: made with the pools, host-coherent or not used (an invalidate would be a recorder boundary), the switch;
- the copy: in the command buffer just begun (no pass open), before the reset (query commands run in submission order), each
  value with its availability word, never waiting on the GPU (a use that was never submitted would hang it), behind a
  transfer-to-host barrier, through vk_work.h (the recorder's list, so the recorder thread keeps it in order);
- the read: only what was copied, only when the copying use was submitted, each value's availability checked; the old path kept
  when there is no ring.
- (12-03) the upload command buffer's two timestamps too, which were still a driver call for each recording with uploads: two
  pairs a slot used in turn with the ring, the use before's pair copied by the recording's command buffer before this use's upload
  command buffer (which runs first on the queue) turns to the other pair; read as the recording's are.
- (12-03) whether the copying use was submitted is recording_wait's answer, asked before it clears r.submitted: the read asked
  r.submitted after the wait, always false, so from v0.7.1 the ring was never read and the recordings' GPU time was 0 on every
  card (the dynamic resolution's clock, the mirrors' demotion trials, the parallel replay's tuner and the overlay read it).

    python -I -B tests/test_query_ring.py
"""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def block(text, marker):
    start = text.index(marker)
    end = text.index('{', start) + 1
    depth = 1
    while depth:
        depth += (text[end] == '{') - (text[end] == '}')
        end += 1
    return text[start:end]


def before(text, *parts):
    at = -1
    for p in parts:
        i = text.find(p, at + 1)
        if i < 0:
            return False
        at = i
    return True


def main():
    vk = ROOT / "gpu/vk"
    replay = (vk / "vk_replay.cpp").read_text(encoding="utf-8")
    rec = (vk / "vk_recorder.h").read_text(encoding="utf-8")
    work = (vk / "vk_work.h").read_text(encoding="utf-8")
    fails = []

    def check(ok, why):
        if not ok:
            fails.append(why)

    check("V(vkCmdCopyQueryPoolResults)" in rec, "the copy is not in the recorder's list of calls")
    check("#define vkCmdCopyQueryPoolResults(...) (::mkwvk::rec::rx_vkCmdCopyQueryPoolResults(RX_WORK_ON(__VA_ARGS__)))" in work,
          "vk_work.h does not send the copy through the recorder")
    make = block(replay, "void query_ring_make() {")
    check('getenv("RX_VK_QUERY_RING")' in block(replay, "bool query_ring_on() {"), "RX_VK_QUERY_RING is not read")
    check(before(make, "create_buffer_cached(", "VK_MEMORY_PROPERTY_HOST_COHERENT_BIT", "destroy_buffer(ts_ring, ts_ring_alloc);",
                 "ts_ring_map = "), "the ring is used without host-coherent memory")
    begin = block(replay, "void gpu_time_begin(Recording& r) {")
    check(before(begin, "query_ring_make();", "if (ts_ring_map && (ts_pending[r.slot] || ts_up_pending[r.slot])) {",
                 "if (ts_pending[r.slot]) {", "vkCmdCopyQueryPoolResults(r.cmd, ts_pool,",
                 "VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT", "ts_ring_copied[r.slot] = true;",
                 "VK_PIPELINE_STAGE_2_HOST_BIT", "vkCmdPipelineBarrier2(r.cmd, &di);",
                 "vkCmdResetQueryPool(r.cmd, ts_pool, ts_count() * r.slot, ts_count());"),
          "the copy is not made before the reset, with availability, behind a host barrier")
    # ((12-03) the upload command buffer's pair: two a slot, used in turn (ts_up_pair), only with the ring; the use before's pair
    # copied, with availability and behind the same host barrier, before this use's upload command buffer turns to the other pair:
    # that command buffer runs before the copy on the queue, so it must never reset the pair the copy reads)
    check("uint32_t ts_up_query(int slot) { return 4u * (uint32_t)slot + 2u * ts_up_pair[slot]; }" in replay and
          "qi.queryCount = 4 * kRecordings;" in begin, "the uploads' timestamps have not two pairs a slot")
    check(before(begin, "if (ts_up_pending[r.slot]) {", "ts_up_pending[r.slot] = false;",
                 "vkCmdCopyQueryPoolResults(r.cmd, ts_up_pool, ts_up_query(r.slot), 2, ts_ring,",
                 "((VkDeviceSize)r.slot * kRingWords + kRingUpWord) * 8, 16,",
                 "VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT", "ts_ring_up_copied[r.slot] = true;",
                 "vkCmdPipelineBarrier2(r.cmd, &di);", "if (ts_ring_map) ts_up_pair[r.slot] ^= 1;",
                 "vkCmdResetQueryPool(r.upload, ts_up_pool, ts_up_query(r.slot), 2);",
                 "vkCmdWriteTimestamp2(r.upload, VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, ts_up_pool, ts_up_query(r.slot));"),
          "the uploads' pair is not copied before this use turns to the other pair, or the upload command buffer writes elsewhere")
    # (its declaration, ts_up_query's read and the flip: nothing else touches it)
    check(begin.count("ts_up_pair[r.slot] ^= 1") == 1 and replay.count("ts_up_pair[") == 3,
          "the uploads' pair changes somewhere else than at a use's start")
    check("vkCmdWriteTimestamp2(r.upload, VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT, ts_up_pool, ts_up_query(r.slot) + 1);" in
          block(replay, "void gpu_time_end(Recording& r, bool uploads) {"), "the uploads' end timestamp is not in the use's pair")
    check("constexpr int kRingWords = 12, kRingUpWord = 8;" in replay, "the ring's slot has no room for the uploads' pair")
    copy = begin[begin.index("vkCmdCopyQueryPoolResults("):begin.index("VkMemoryBarrier2")]
    check("WAIT_BIT" not in copy, "the copy waits on the GPU for queries a use that was never submitted would never write")
    collect = block(replay, "void gpu_time_collect(Recording& r, bool ran) {")
    check(before(collect, "if (ts_ring_map) {", "if (!ts_ring_copied[r.slot] || !ran) return;", "ts_ring_copied[r.slot] = false;",
                 "got = got && w[2 * i + 1] != 0;", "} else {", "vkGetQueryPoolResults(dev.device, ts_pool,"),
          "the ring is read without its copy, its submit or the availability words, or the old read is gone")
    # (12-03: the slot's last use's submit as recording_wait found it, before it cleared r.submitted; read after the wait,
    # r.submitted is always false and the ring was never read)
    check("r.submitted" not in collect, "gpu_time_collect reads r.submitted, which recording_wait has cleared by then")
    wait = block(replay, "bool recording_wait(Recording& r) {")
    check(before(wait, "rec::wait_part(", "if (!r.submitted) return false;", "r.submitted = false;\n        return true;",
                 "r.submitted = false;\n    return true;"),
          "recording_wait does not answer whether the slot's last use was submitted before it clears r.submitted")
    calls = replay.count("gpu_time_collect(r, ran);")
    check(calls == 3 and replay.count("gpu_time_collect(") == calls + 1,
          "a call of gpu_time_collect does not pass recording_wait's answer (3 expected: the recording, the two segment slots)")
    for begin_fn in ("Recording& begin_recording(uint64_t value) {", "Recording& begin_segment_recording(uint64_t value) {",
                     "Recording& begin_segment_slot(uint64_t value) {"):
        b = block(replay, begin_fn)
        check(before(b, "const bool ran = recording_wait(r);", "gpu_time_collect(r, ran);"),
              begin_fn.split("(")[0] + ": the GPU time collected without the wait's answer")
    # ((12-03) the uploads' pair: from the ring only what the slot's last use copied, when it was submitted, each value's availability
    # checked; a last use never submitted has nothing to copy next; without the ring the driver's read, as before)
    check(before(collect, "if (ts_up_pool) {", "if (ts_ring_map) {", "if (ts_ring_up_copied[r.slot] && ran) {",
                 "ts_ring_map + (size_t)r.slot * kRingWords + kRingUpWord;", "got = w[1] != 0 && w[3] != 0;",
                 "ts_ring_up_copied[r.slot] = false;", "if (!ran) ts_up_pending[r.slot] = false;", "} else if (ts_up_pending[r.slot]) {",
                 "vkGetQueryPoolResults(dev.device, ts_up_pool, ts_up_query(r.slot), 2,", "const int tn = ts_count();"),
          "the upload command buffer's timestamps are read from the ring without its copy, its submit or the availability words, "
          "or no longer from the driver without the ring")
    for f in sorted(vk.glob("*.cpp")):
        text = f.read_text(encoding="utf-8", errors="replace")
        if "vkCmdCopyQueryPoolResults(" in text and f.name != "vk_replay.cpp" and '#include "vk_work.h"' not in text:
            check(False, f.name + " copies query results outside the recorder")
    if fails:
        for f in fails:
            print("FAIL: " + f)
        raise SystemExit(1)
    print("query ring: ok")


if __name__ == "__main__":
    main()
