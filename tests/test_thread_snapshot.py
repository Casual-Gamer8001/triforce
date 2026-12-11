"""Every guest thread logged once with where it is, a guest fiber's context while it runs one (host/hos_thread.c).

A player's black screen at the start (v0.9.2) left one mutex line in the log, which good starts have too. The first 10 s
mutex report now logs every guest thread once (hos_thread_snapshot): its name, guest and host ids, the guest fiber it runs,
the lr of its last call out of lifted code, x0, up to 8 return addresses of its frame chain from x29 (read only from
committed pages), what it waits on (hos_wait_note: a kind and a guest address, noted by nn_os_sync.c's and hos_svc.c's
waits), whether it sleeps in hos_cv_sleep (in a WaitAny, or another wait) and the virtual core it holds. The
accessors the mutex report uses (hos_thread_lr_now, hos_thread_fiber_now, hos_fiber_of_ctx, hos_thread_sleep_cv,
hos_thread_host_id) read the running context too, and hos_cv_sleep notes the condition variable it sleeps on.

The real struct HosThread, struct HosFiber with fiber_of_ctx, the accessors, hos_thread_snapshot and hos_cv_sleep are cut
out of host/hos_thread.c and compiled with a harness whose guest memory is one buffer (pages past its end uncommitted).

    python -I -B tests/test_thread_snapshot.py [--cc clang]
"""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

RUN_ALL_ARGS = ["--cc", "clang"]

ROOT = Path(__file__).resolve().parents[1]


def fail(message):
    raise SystemExit("FAIL: " + message)


def block(source, marker):
    start = source.index(marker)
    end = source.index("{", start) + 1
    depth = 1
    while depth:
        depth += (source[end] == "{") - (source[end] == "}")
        end += 1
    return source[start:end]


HARNESS = r"""
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef void *HANDLE;
typedef int BOOL;
typedef unsigned long DWORD;
typedef struct { void *p; } SRWLOCK, *PSRWLOCK;
typedef struct { void *p; } CONDITION_VARIABLE, *PCONDITION_VARIABLE;
#define SRWLOCK_INIT {0}
#define HOS_TLS_SLOTS 32
typedef struct { uint64_t x[32]; uint64_t tpidr_el0, tpidrro_el0, fpcr, fpsr; void *thread; volatile int poll; } Ctx;
static int shared_held;
static void AcquireSRWLockShared(PSRWLOCK l) { (void)l; shared_held++; }
static void ReleaseSRWLockShared(PSRWLOCK l) { (void)l; shared_held--; }
static void AcquireSRWLockExclusive(PSRWLOCK l) { (void)l; }
static void ReleaseSRWLockExclusive(PSRWLOCK l) { (void)l; }
/* guest memory: 64 KB at 0x1000000, committed; anything else uncommitted */
#define GUEST_BASE 0x1000000ULL
static uint8_t mem[65536] __attribute__((aligned(16)));
#define GP(a) ((void *)(mem + ((uint64_t)(a) - GUEST_BASE)))
#define G64(a) (*(uint64_t *)GP(a))
#define HOS_GUEST_SPACE (1ULL << 39)
#define MEM_COMMIT 0x1000
typedef struct { void *BaseAddress; uint64_t RegionSize; DWORD State; } MEMORY_BASIC_INFORMATION;
static int queries_outside;
static uint64_t VirtualQuery(const void *p, MEMORY_BASIC_INFORMATION *mbi, uint64_t n) {
    (void)n;
    const int in = (const uint8_t *)p >= mem && (const uint8_t *)p + 16 <= mem + sizeof mem;
    if (!in) queries_outside++;
    mbi->State = in ? MEM_COMMIT : 0x2000;
    return sizeof *mbi;
}
static char lines[32][512];
static int nlines;
static void hos_log(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    if (nlines < 32) vsnprintf(lines[nlines], sizeof lines[0], fmt, ap);
    nlines++;
    va_end(ap);
}
static CONDITION_VARIABLE waitany_cv;
const void *hos_sync_waitany_cv(void) { return &waitany_cv; }
static BOOL SleepConditionVariableSRW(PCONDITION_VARIABLE cv, PSRWLOCK lk, DWORD ms, unsigned long f);
@STRUCT@
typedef struct HosThread HosThread;
static HosThread *cur;
static SRWLOCK threads_lock = SRWLOCK_INIT;
static HosThread *threads[8];
static int nthreads;
static int hos_vcore_away(void) { return 0; }
static void hos_vcore_back(void) {}
/* ((Triforce, 12-08) the host's calls by address (host/hos_hostcall.c): one, for the thread in it */
const char *hos_hostcall_name(uint64_t addr) { return addr == 0xC0FFEE0ULL ? "nvnTextureWriteTexels" : NULL; }
@FIBERS@
@ACCESSORS@
@SNAPSHOT@
@CV_SLEEP@
static const void *seen_sleeping;
static BOOL SleepConditionVariableSRW(PCONDITION_VARIABLE cv, PSRWLOCK lk, DWORD ms, unsigned long f) {
    (void)cv, (void)lk, (void)ms, (void)f;
    seen_sleeping = hos_thread_sleep_cv(cur);
    return 1;
}
static int bad;
static void check(int ok, const char *what) { if (!ok) { printf("FAIL: %s\n", what); bad = 1; } }
static void has(const char *line, const char *part) {
    if (!strstr(line, part)) { printf("FAIL: the line has no \"%s\":\n  %s\n", part, line); bad = 1; }
}
static void frame(uint64_t at, uint64_t next, uint64_t lr) { G64(at) = next; G64(at + 8) = lr; }
int main(void) {
    static HosThread main_t, worker, lost;
    static HosFiber fib;
    snprintf(main_t.name, sizeof main_t.name, "sead::MainThread"), main_t.id = 0x51, main_t.host_tid = 100, main_t.vc_held = 1;
    snprintf(worker.name, sizeof worker.name, "nn.npln.Worker"), worker.id = 0x60, worker.host_tid = 200;
    snprintf(lost.name, sizeof lost.name, "Porter"), lost.id = 0x62, lost.host_tid = 300;
    threads[0] = &main_t, threads[1] = &worker, threads[2] = &lost, nthreads = 3;
    /* the main thread: its own context, a chain of three frames */
    main_t.ctx.x[30] = 0x8042cde0, main_t.ctx.x[0] = 0x1234, main_t.ctx.x[29] = GUEST_BASE + 0x100;
    main_t.ctx.x[8] = 0xC0FFEE0ULL;   /* ((Triforce, 12-08) in no wait of ours, inside a host call: named */
    lost.ctx.x[8] = 0xC0FFEE0ULL;     /* (in a wait: the wait is said, not the call) */
    frame(GUEST_BASE + 0x100, GUEST_BASE + 0x200, 0x81000010);
    frame(GUEST_BASE + 0x200, GUEST_BASE + 0x300, 0x81000020);
    frame(GUEST_BASE + 0x300, 0, 0x81000030);
    /* the worker runs a guest fiber (its own context is older), asleep in a WaitAny */
    fib.ft = 0x100ac54230ULL, fib.next = fibers, fibers = &fib;
    worker.ctx.x[30] = 0xdead, worker.ctx.x[29] = 0;
    fib.ctx.x[30] = 0x8504bf28, fib.ctx.x[0] = 0x100ac110c8ULL, fib.ctx.x[29] = GUEST_BASE + 0x1000;
    frame(GUEST_BASE + 0x1000, GUEST_BASE + 0x1000, 0x8504aa14);   /* (a chain that does not go up ends) */
    worker.run_ctx = &fib.ctx, worker.sleep_cv = &waitany_cv;
    /* Porter: x29 off in uncommitted memory, asleep in some other wait */
    static CONDITION_VARIABLE other;
    lost.ctx.x[30] = 0x82145b00, lost.ctx.x[29] = 0x7000000000ULL, lost.sleep_cv = &other;
    lost.wait_what = "a semaphore", lost.wait_key = 0x1009b0c0a8ULL;   /* (as nn_os_sync.c's obj_sleep notes it) */

    check(hos_thread_lr_now(&worker) == 0x8504bf28 && hos_thread_lr_now(&main_t) == 0x8042cde0, "lr now: the running context's");
    check(hos_thread_fiber_now(&worker) == 0x100ac54230ULL && hos_thread_fiber_now(&main_t) == 0, "the fiber run now");
    check(hos_fiber_of_ctx(&fib.ctx) == 0x100ac54230ULL && !hos_fiber_of_ctx(&main_t.ctx) && !hos_fiber_of_ctx(NULL),
          "a context's fiber: a fiber's, not a thread's own");
    check(hos_thread_host_id(&lost) == 300 && hos_thread_sleep_cv(&worker) == &waitany_cv && !hos_thread_host_id(NULL),
          "host ids and sleeps");

    hos_thread_snapshot("a test");
    check(nlines == 4, "a header and a line a thread");
    has(lines[0], "threads: 3 guest threads (a test)");
    has(lines[1], "sead::MainThread (id 0x51, host 100): lr 0x8042cde0 x0 0x1234, in nvnTextureWriteTexels (x8), core 0; frames: "
                  "0x81000010 0x81000020 0x81000030");
    has(lines[2], "nn.npln.Worker (id 0x60, host 200) in guest fiber 0x100ac54230: lr 0x8504bf28 x0 0x100ac110c8, asleep in a "
                  "WaitAny, core -1; frames: 0x8504aa14");
    has(lines[3], "Porter (id 0x62, host 300): lr 0x82145b00 x0 0, waits on a semaphore 0x1009b0c0a8, asleep in a wait, core -1; "
                  "frames: none");
    check(shared_held == 0, "the threads' lock let go");

    /* hos_cv_sleep notes what the thread sleeps on, for the time it sleeps */
    cur = &main_t;
    SRWLOCK lk = SRWLOCK_INIT;
    CONDITION_VARIABLE cv;
    hos_cv_sleep(&cv, &lk, 1);
    check(seen_sleeping == &cv && main_t.sleep_cv == NULL, "hos_cv_sleep notes its condition variable while it sleeps");
    hos_wait_note("an event", 0x10000040ULL);
    check(main_t.wait_what && !strcmp(main_t.wait_what, "an event") && main_t.wait_key == 0x10000040ULL, "hos_wait_note notes the wait");
    hos_wait_note(NULL, 0);
    check(!main_t.wait_what, "and clears it");
    cur = NULL;
    hos_wait_note("an event", 1);   /* (a host thread: nothing to note) */
    puts(bad ? "FAILED" : "ok");
    return bad;
}
"""


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cc", default="clang")
    parser.add_argument("--source", type=Path, default=ROOT / "host/hos_thread.c")
    args = parser.parse_args()
    src = args.source.read_text(encoding="utf-8")
    try:
        fstart = src.index("typedef struct HosFiber {")
        fibers = src[fstart:src.index("} HosFiber;", fstart) + len("} HosFiber;")] + "\n" + \
            "static SRWLOCK fibers_lock = SRWLOCK_INIT;\nstatic HosFiber *fibers;\n" + \
            block(src, "static HosFiber *fiber_of_ctx(Ctx *c) {")
        astart = src.index("unsigned long hos_thread_host_id(HosThread *t)")
        accessors = src[astart:src.index("void hos_thread_snapshot(const char *why) {")]
        accessors = accessors[:accessors.rindex("/*")]   # (the snapshot's comment)
        fixture = (HARNESS.replace("@STRUCT@", block(src, "struct HosThread {") + ";")
                   .replace("@FIBERS@", fibers)
                   .replace("@ACCESSORS@", accessors)
                   .replace("@SNAPSHOT@", block(src, "void hos_thread_snapshot(const char *why) {"))
                   .replace("@CV_SLEEP@", block(src, "int hos_cv_sleep(void *cv, void *lk, unsigned ms) {")))
    except ValueError as e:
        fail("a text this test reads is not there (%s)" % e)
    compiler = shutil.which(args.cc)
    if not compiler:
        raise SystemExit("C compiler not found: " + args.cc)
    flags = subprocess.CREATE_NO_WINDOW if os.name == "nt" else 0
    with tempfile.TemporaryDirectory(prefix="thread-snapshot-") as temporary:
        folder = Path(temporary)
        (folder / "fixture.c").write_text(fixture, encoding="utf-8")
        exe = folder / ("fixture.exe" if os.name == "nt" else "fixture")
        built = subprocess.run([compiler, "-std=gnu17", "-O1", "-w", str(folder / "fixture.c"), "-o", str(exe)],
                               capture_output=True, text=True, timeout=180)
        if built.returncode:
            print(built.stdout + built.stderr)
            fail("the fixture did not build")
        result = subprocess.run([str(exe)], capture_output=True, text=True, timeout=60, creationflags=flags)
        print(result.stdout.strip())
        if result.returncode:
            fail("the snapshot")
    print("PASS: the snapshot logs every guest thread once with its ids, guest fiber, lr, x0, frames from committed pages "
          "(none past them), its sleep (WaitAny or another) and core; the accessors read the running context; hos_cv_sleep "
          "notes its condition variable while it sleeps")


if __name__ == "__main__":
    main()
