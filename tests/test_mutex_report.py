"""The 10 s mutex report says where both threads are, and an unlock by another thread is logged (host/nn_os_sync.c).

A player's black screen at the start (v0.9.2) left one line in the log: "mutex 0x100ac110c8: nn.npln.Worker waiting 10 s;
held by nn.npln.Worker (count 2, 1 waiting)". That is nn::async's ExecutionScheduler at rest, in good starts too (29 of the
lab's logs have it): the pool's waiting worker holds its recursive lock twice (DequeueAndCall's lock and WaitForSignal's)
while it sleeps in WaitAny for work, and the next worker waits for the lock. The line now says the waiter's and the holder's
thread ids, guest lr and guest fiber, where the holder took the mutex and locked it again, where it is now and whether it
sleeps in a WaitAny (a pool waiting for work: no hang by itself); the first report whose holder is not parked so logs every
guest thread once (hos_thread_snapshot; HOS_STALL_SNAPSHOT=0: not). The report is made without m->lk. An unlock by a thread that does not hold
the mutex (a guest fiber that locked on one thread and unlocks on another) is still left out, as before, and the first 8 are
logged with where both were.

The real mutex functions (mutex_take to mutex_unlock, the report and the note) are cut out of host/nn_os_sync.c and compiled
with a single-threaded harness: its clock moves 2 s a sleep, and the holder lets go from inside a sleep of the waiter.

    python -I -B tests/test_mutex_report.py [--cc clang]
"""
import argparse
import os
from pathlib import Path
import re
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
typedef long LONG;
typedef struct { int x; } SRWLOCK;
typedef struct { int x; } CONDITION_VARIABLE;
static LONG InterlockedIncrement(volatile LONG *p) { return ++*p; }
static int locks_held;
static void AcquireSRWLockExclusive(SRWLOCK *l) { (void)l; locks_held++; }
static void ReleaseSRWLockExclusive(SRWLOCK *l) { (void)l; locks_held--; }
static void WakeConditionVariable(CONDITION_VARIABLE *cv) { (void)cv; }
static void WakeAllConditionVariable(CONDITION_VARIABLE *cv) { (void)cv; }
typedef struct { uint64_t x[32]; } Ctx;
typedef struct HosThread { const char *name; uint64_t id; unsigned long host; uint64_t lr_now, fiber_now; const void *sleep_cv; } HosThread;
static HosThread *self_;
static HosThread *hos_self(void) { return self_; }
static const char *hos_thread_name(HosThread *t) { return t->name; }
static uint64_t hos_thread_id(HosThread *t) { return t->id; }
static unsigned long hos_thread_host_id(HosThread *t) { return t ? t->host : 0; }
static uint64_t hos_thread_lr_now(HosThread *t) { return t->lr_now; }
static uint64_t hos_thread_fiber_now(HosThread *t) { return t->fiber_now; }
static const void *hos_thread_sleep_cv(HosThread *t) { return t->sleep_cv; }
static Ctx fiber_ctx;   /* (a guest fiber's context: it runs on whichever thread switched to it) */
static uint64_t hos_fiber_of_ctx(const Ctx *c) { return c == &fiber_ctx ? 0x100ac54230ULL : 0; }
static int snapshots;
static void hos_thread_snapshot(const char *why) { (void)why; snapshots++; }
static char logged[16][1024];
static int nlogged, logged_locked;
static void hos_log(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    if (nlogged < 16) vsnprintf(logged[nlogged], sizeof logged[0], fmt, ap);
    nlogged++;
    va_end(ap);
    if (locks_held) logged_locked++;
}
static int64_t now_ns = 1000000000;
static int64_t hos_now_ns(void) { return now_ns; }
enum { HOS_CHAIN_WAIT = 1, HOS_CHAIN_WOKE, HOS_CHAIN_SIGNAL };
#define HOS_CHAIN(kind, key) ((void)(kind), (void)(key))
static volatile int hos_chain_on;
static void hos_chain_note(int kind, uint64_t key, uint64_t lr) { (void)kind, (void)key, (void)lr; }
static CONDITION_VARIABLE mw_cv;   /* (WaitAny's) */
@KINDS@
static void hos_wait_note(const char *what, uint64_t key) { (void)what, (void)key; }
typedef struct Obj {
    uint64_t key; int kind; SRWLOCK lk; CONDITION_VARIABLE cv; HosThread *owner; int count, mwait;
    uint64_t take_lr, relock_lr; const Ctx *take_ctx; int reserved, spin_misses, spin_waits;
    int cv_waiting, cv_owed, cv_mixed, cv_in; struct Obj *cv_mutex, *cv_owed_mutex[8];   /* (the condition variables' helpers) */
} Obj;
static int sleeps;
static void (*on_sleep)(void);
static int hos_cv_sleep(void *cv, void *lk, unsigned ms) {
    (void)cv, (void)lk;
    if (!locks_held) { puts("FAIL: a mutex sleep without m->lk"); exit(1); }
    now_ns += (int64_t)ms * 1000000;
    if (++sleeps > 100) { puts("FAIL: a mutex wait never ended"); exit(1); }
    if (on_sleep) on_sleep();
    return 0;
}
static void spin_until_free(Obj *o) { (void)o; }
@OBJ_SLEEP@
@FUNCTIONS@
static int bad;
static void check(int ok, const char *what) { if (!ok) { printf("FAIL: %s\n", what); bad = 1; } }
static void has(const char *line, const char *part) {
    if (!strstr(line, part)) { printf("FAIL: the line has no \"%s\":\n  %s\n", part, line); bad = 1; }
}
static Ctx at(uint64_t lr) { Ctx c; memset(&c, 0, sizeof c); c.x[30] = lr; return c; }
static HosThread worker1 = {"nn.npln.Worker", 0x60, 1111, 0, 0, 0}, worker2 = {"nn.npln.Worker", 0x61, 2222, 0, 0, 0},
                 porter = {"Porter", 0x62, 3333, 0, 0, 0};
static Obj m, m2, m3;
static Ctx unlock_ctx;
static int release_at, done;
static void let_go2(void);
static void holder_lets_go(void) {   /* (the holder unlocks twice from inside the waiter's sleep) */
    if (sleeps != release_at) return;
    HosThread *was = self_;
    self_ = &worker1;
    unlock_ctx = at(0x8504aa74);
    mutex_unlock(&m, 0x100ac110c8ULL, &unlock_ctx);
    unlock_ctx = at(0x8504afe0);
    mutex_unlock(&m, 0x100ac110c8ULL, &unlock_ctx);
    self_ = was;
}
int main(void) {
    const int snap = !(getenv("HOS_STALL_SNAPSHOT") && getenv("HOS_STALL_SNAPSHOT")[0] == '0');
    m.key = 0x100ac110c8ULL, m2.key = 0x100bb00000ULL, m3.key = 0x100cc00000ULL;
    /* nn::async's scheduler at rest: worker1 locks in DequeueAndCall, again in WaitForSignal, and sleeps in WaitAny */
    Ctx c1 = at(0x8504aef4), c2 = at(0x8504aa14), c3 = at(0x8504aef4);
    self_ = &worker1;
    mutex_lock(&m, m.key, &c1);
    mutex_lock(&m, m.key, &c2);
    check(m.owner == &worker1 && m.count == 2 && m.take_lr == 0x8504aef4 && m.relock_lr == 0x8504aa14,
          "the holder's take and its lock again are noted");
    worker1.sleep_cv = &mw_cv, worker1.lr_now = 0x8504bf28;
    /* worker2 waits for it; the holder lets go at the 7th sleep (14 s) */
    self_ = &worker2, sleeps = 0, release_at = 7, on_sleep = holder_lets_go;
    mutex_lock(&m, m.key, &c3);
    on_sleep = NULL;
    check(m.owner == &worker2 && m.count == 1 && m.take_lr == 0x8504aef4 && m.relock_lr == 0 && m.take_ctx == &c3,
          "the waiter has the mutex after the holder's two unlocks, its take noted");
    check(nlogged == 1, "one report for the wait of 14 s");
    const char *l = logged[0];
    has(l, "mutex 0x100ac110c8 (obj ");
    has(l, "nn.npln.Worker waiting 10 s; held by nn.npln.Worker (count 2, 1 waiting)");
    has(l, "The waiter: thread id 0x61 (host 2222), lr 0x8504aef4.");
    has(l, "The holder: thread id 0x60 (host 1111), took it at lr 0x8504aef4, locked it again last at lr 0x8504aa14");
    has(l, "it is at lr 0x8504bf28 now, asleep in a WaitAny (a worker pool waiting for work holds its lock so: no hang by itself)");
    check(!strstr(l, "guest fiber"), "no fiber named where none runs");
    check(!logged_locked, "the report is made without m->lk");
    check(snapshots == 0, "no snapshot for a holder parked in a WaitAny (a pool at rest)");

    /* a second long wait: reported, the snapshot not again; the holder runs a guest fiber now, the waiter is one */
    self_ = &porter;
    Ctx p = at(0x82145b00);
    mutex_lock(&m2, m2.key, &p);
    porter.sleep_cv = NULL, porter.lr_now = 0x82146000, porter.fiber_now = 0x100acd1090ULL;
    self_ = &worker1, sleeps = 0, nlogged = 0;
    fiber_ctx = at(0x8504b4f8);
    on_sleep = let_go2;
    mutex_lock(&m2, m2.key, &fiber_ctx);
    on_sleep = NULL;
    check(done && m2.owner == &worker1, "the second waiter has its mutex");
    check(nlogged == 1, "one report for the second wait");
    has(logged[0], "The waiter: thread id 0x60 (host 1111), lr 0x8504b4f8 in guest fiber 0x100ac54230.");
    has(logged[0], "it is at lr 0x82146000 in guest fiber 0x100acd1090 now, running (or in a wait of another kind)");
    check(snapshots == snap, snap ? "a holder not parked in a WaitAny: the threads logged once"
                                   : "HOS_STALL_SNAPSHOT=0: no snapshot");

    /* a guest fiber locks on one thread and unlocks on another: left held, as before; logged, at most 8 times */
    self_ = &worker2, nlogged = 0;
    fiber_ctx = at(0x8504b500);
    mutex_lock(&m3, m3.key, &fiber_ctx);
    self_ = &porter;
    fiber_ctx = at(0x8504b600);
    for (int i = 0; i < 10; i++) mutex_unlock(&m3, m3.key, &fiber_ctx);
    check(m3.owner == &worker2 && m3.count == 1, "an unlock by another thread leaves the mutex held, as before");
    check(nlogged == 8, "the first 8 unlocks by another thread are logged");
    has(logged[0], "mutex 0x100cc00000: Porter (lr 0x8504b600 in guest fiber 0x100ac54230) unlocks it while nn.npln.Worker "
                   "holds it (count 1, taken at lr 0x8504b500 in guest fiber 0x100ac54230): left held, as before");
    /* the holder's own unlock still works, and an unlock of a free mutex logs nothing */
    self_ = &worker2;
    Ctx u = at(0x1);
    mutex_unlock(&m3, m3.key, &u);
    check(!m3.owner && m3.count == 0, "the holder's own unlock lets go");
    nlogged = 0;
    mutex_unlock(&m3, m3.key, &u);
    check(nlogged == 0, "an unlock of a free mutex logs nothing");
    if (locks_held) { printf("FAIL: %d locks left held\n", locks_held); bad = 1; }
    puts(bad ? "FAILED" : "ok");
    return bad;
}
static void let_go2(void) {   /* (the holder of m2 lets go at the waiter's 7th sleep, after the report) */
    if (sleeps != 7) return;
    HosThread *was = self_;
    self_ = &porter;
    Ctx c = at(0x82145c00);
    mutex_unlock(&m2, m2.key, &c);
    self_ = was;
    done = 1;
}
"""


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cc", default="clang")
    parser.add_argument("--source", type=Path, default=ROOT / "host/nn_os_sync.c")
    args = parser.parse_args()
    source = args.source.read_text(encoding="utf-8")
    try:
        start = source.index("static int mutex_take(Obj *m, HosThread *self) {")
        end = source.index("/* a condition variable's wait: the mutex given back whatever its count; the count it had */")
        part = source[start:end]
        for name in ("static void mutex_took(", "static int stall_snapshot_on(void) {", "static void mutex_report_wait(",
                     "static void mutex_unlock_foreign(", "static int mutex_unlock(Obj *m, uint64_t guest, Ctx *c) {"):
            if name not in part:
                fail("%s is not between mutex_take and mutex_release_all" % name)
        lock = block(source, "static void mutex_lock(Obj *m, uint64_t guest, Ctx *c) {")
    except ValueError as e:
        fail("a text this test reads is not there (%s)" % e)
    # (the report is made outside m->lk: released before, taken again after, inside the 10 s branch)
    report = lock[lock.index("if (told_at && hos_now_ns() > told_at) {"):]
    if not (0 <= report.find("ReleaseSRWLockExclusive(&m->lk);") < report.find("mutex_report_wait(")
            < report.find("AcquireSRWLockExclusive(&m->lk);")):
        fail("mutex_lock's 10 s report is not made between a release and a retake of m->lk")
    kinds = re.search(r"enum \{ K_MUTEX = 1[^}]*\};", source).group(0)
    obj_sleep = source[source.index("static const char *const kind_names[]"):source.index("/* Wait on o->cv until")]
    fixture = HARNESS.replace("@KINDS@", kinds).replace("@OBJ_SLEEP@", obj_sleep).replace("@FUNCTIONS@", part)
    compiler = shutil.which(args.cc)
    if not compiler:
        raise SystemExit("C compiler not found: " + args.cc)
    flags = subprocess.CREATE_NO_WINDOW if os.name == "nt" else 0
    with tempfile.TemporaryDirectory(prefix="mutex-report-") as temporary:
        folder = Path(temporary)
        (folder / "fixture.c").write_text(fixture, encoding="utf-8")
        exe = folder / ("fixture.exe" if os.name == "nt" else "fixture")
        built = subprocess.run([compiler, "-std=gnu17", "-O1", "-w", str(folder / "fixture.c"), "-o", str(exe)],
                               capture_output=True, text=True, timeout=180)
        if built.returncode:
            print(built.stdout + built.stderr)
            fail("the fixture did not build")
        base = {k: v for k, v in os.environ.items() if not k.startswith("HOS_")}
        for snapshot in ("", "0"):
            env = dict(base)
            if snapshot:
                env["HOS_STALL_SNAPSHOT"] = snapshot
            mode = "HOS_STALL_SNAPSHOT=%s" % (snapshot or "unset")
            result = subprocess.run([str(exe)], env=env, capture_output=True, text=True, timeout=60, creationflags=flags)
            print(mode + ":", result.stdout.strip())
            if result.returncode:
                fail(mode)
    print("PASS: the 10 s mutex report names both threads' ids, lr and guest fiber, the holder's take, lock again and place "
          "now (asleep in a WaitAny: a pool at rest, no snapshot), without m->lk; one with a holder not parked logs the threads "
          "once (HOS_STALL_SNAPSHOT=0: not); an unlock by another thread is left out as before and logged 8 times at most")


if __name__ == "__main__":
    main()
