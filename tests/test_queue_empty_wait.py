"""The replay thread's catch-up wait (gpu/vk/vk_replay.cpp wait_queue_empty, 12-08): with the replay on a thread of its own
(RX_VK_ASYNC, Threaded rendering's replay thread), a catch-up (WriteTexels, ReadTexels, a pool remapped) waits for the jobs handed
over BEFORE it by their places, not for a moment with the queue empty and the thread idle.

Why: at the title's black screen the game hands a frame over every few milliseconds. The waiter, woken when the queue emptied,
took the lock a moment later each time and found the next frame's job already taken, and slept again: the game's loading threads
sat in WriteTexels for good ("Black screen at start"; the lab's stuck start: one call 30,006 ms in this wait, the queue empty
and the GPU done whenever looked at). The same build with RX_VK_QUEUE_EMPTY_MOMENT=1 (the old wait) stuck at its first start;
with the new one 8 starts of 8 reached the title.

- a model of the two waits over a replay that is never idle when the waiter looks (each look lands with the next job taken):
  the old wait never ends, the new one ends once the jobs before it have run;
- the wiring (read): each job's place at the hand-over, the newest taken (both places a job is taken), the newest run up to
  as a job from the main loop ends with the waiters told every time, the wait's predicate, the switch documented.

    python -I -B tests/test_queue_empty_wait.py
"""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def model(new_wait, jobs_before=5, looks=200):
    """The replay thread runs a job between each of the waiter's looks, and a new job is handed over each time (the game's
    next frame): at every look the queue holds one job and the thread is busy. True when the wait ends within `looks`."""
    seq_in = jobs_before            # (the waiter's moment: the jobs handed over so far)
    mine = seq_in
    queue = list(range(1, jobs_before + 1))
    done_upto = 0
    for _ in range(looks):
        # the replay thread: takes the oldest job and runs it; meanwhile the game hands the next one over
        job = queue.pop(0)
        seq_in += 1
        queue.append(seq_in)
        done_upto = job
        # the waiter's look: the thread has already taken the next job (busy), the queue is not empty
        busy, empty = True, not queue
        if (empty and not busy) or (new_wait and done_upto >= mine):
            return True
    return False


def need(where, text, needles):
    for n in needles:
        if n not in text:
            raise SystemExit(f"{where} no longer has: {n}")


def main():
    if model(new_wait=False):
        raise SystemExit("the model's old wait ended: the model no longer shows the starvation")
    if not model(new_wait=True):
        raise SystemExit("the new wait did not end once the jobs before it had run")
    print("PASS model: the old wait starves while frames keep coming, the new one ends after its own jobs")
    src = (ROOT / "gpu/vk/vk_replay.cpp").read_text(encoding="utf-8")
    need("gpu/vk/vk_replay.cpp", src, [
        "uint64_t seq = 0;              // ((Triforce, 12-08) its place among every job handed over",
        "uint64_t q_seq_in = 0, q_popped_max = 0, q_done_upto = 0;",
        "    j.seq = ++q_seq_in;",
        "if (have) q_popped_max = std::max(q_popped_max, j.seq);",
        "q_popped_max = std::max(q_popped_max, k.seq);",
        "q_done_upto = q_popped_max;   // ((Triforce, 12-08) every job up to here has run",
        "const uint64_t mine = q_seq_in;",
        "q_idle.wait(lk, [mine] { return (q_jobs.empty() && !q_busy) || (!moment && q_done_upto >= mine); });",
        'getenv("RX_VK_QUEUE_EMPTY_MOMENT")',
    ])
    end = src.index("q_done_upto = q_popped_max;")
    if "q_idle.notify_all();" not in src[end:end + 200] or "if (q_jobs.empty()) q_idle.notify_all();" in src[end:end + 200]:
        raise SystemExit("a job's end no longer tells the waiters every time (they wait for their own jobs, not an empty queue)")
    need("docs/development.md", (ROOT / "docs/development.md").read_text(encoding="utf-8"), ["`RX_VK_QUEUE_EMPTY_MOMENT=1`"])
    print("PASS: the catch-up waits for its own jobs (by their places), the switch to the old wait documented")


if __name__ == "__main__":
    main()
