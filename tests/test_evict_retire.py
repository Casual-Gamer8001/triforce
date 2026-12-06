"""Compile and run what the eviction's later passes do with a GPU-drawn texture whose write-back is on the GPU
(gpu/vk/evict_retire.h; no game, no GPU), and read the source: with RX_VK_EVICT_WRITEBACK_WAIT=0 the eviction pass records
the write-backs with the present's uploads and waits for none of them; texture_frame finishes them before the pass, once the
GPU is past their copies; a retiring texture's bytes count as going and it is not chosen again. Unset, the copies are waited
for in the present, as before.

    python -I -B tests/test_evict_retire.py [--cxx clang++]
"""
import argparse
import os
import subprocess
import tempfile
from pathlib import Path

RUN_ALL_ARGS = ["--cxx", "{cxx}"]   # (run_all's compiler: CXX, else clang++, g++ or c++)

ROOT = Path(__file__).resolve().parents[1]


def check_source():
    src = (ROOT / "gpu/vk/vk_texture.cpp").read_text(encoding="utf-8")
    for needle in ('#include "evict_retire.h"',
                   'evict_retire::waits(getenv("RX_VK_EVICT_WRITEBACK_WAIT"))',
                   "if (!evict_writeback_wait()) {",
                   "if (e.flush && (!evict_retire::room(retiring.empty(), retiring_staging, e.tex->guest_size) || retire_record(e.tex, cmd)))",
                   "cmd = upload_cmd();",
                   "if (!flush_record(r.f, cmd)) return false;",
                   "tex->last_value = std::max(tex->last_value, rec_value);",
                   "if (retiring.empty() || retiring.front().value > completed) return;",
                   "ts.push_back(!r.remapped && retire_alive(r.f.clip_lo, t, r.id) && t->retiring ? t : nullptr);",
                   "retire_cancel_remapped(lo, hi);   // ((Triforce) before the loop",
                   "if (!cands.empty()) drawn_others(cands);",
                   "ok = flush_finish(r.f, true);",
                   "    bake_writeback_step(completed);   // (Triforce: what the GPU baked, into the game's memory too)\n    retire_finish(completed);",
                   "uint64_t pending_bytes = evict_retire::pending(retiring_bytes, total_bytes);",
                   "if (tex->last_value > completed || tex->retiring) continue;"):
        if needle not in src:
            raise SystemExit("FAIL: vk_texture.cpp no longer has: " + needle)
    # (the wait stays behind the switch, the default: flush_textures is the eviction's only other way)
    head = src.index("if (!evict_writeback_wait()) {")
    if "flush_textures(batch);" not in src[head:head + 3000]:
        raise SystemExit("FAIL: the eviction's synchronous write-back is no longer the other side of RX_VK_EVICT_WRITEBACK_WAIT")
    if "bool retiring = false;" not in (ROOT / "gpu/vk/vk_texture.h").read_text(encoding="utf-8"):
        raise SystemExit("FAIL: vk_texture.h: a texture does not say it is retiring")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cxx", default=os.environ.get("CXX") or "clang++")
    args = parser.parse_args()
    check_source()
    with tempfile.TemporaryDirectory(prefix="evict-retire-") as tmp:
        exe = Path(tmp) / "evict-retire.exe"
        subprocess.run([args.cxx, "-std=c++20", "-Wall", "-Wextra", "-Werror",
                        str(ROOT / "tests/test_evict_retire.cpp"), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)
    print("PASS: an evicted GPU-drawn texture's write-back finished on a later present with RX_VK_EVICT_WRITEBACK_WAIT=0")


if __name__ == "__main__":
    main()
