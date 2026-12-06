"""WaitAny leaves an event's signal set, as Horizon's does (host/nn_os_sync.c event_peek, HOS_MW_TAKE).

Horizon's holder of an event reads the flag under the event's lock and leaves it set (MultiWaitHolderOfEvent::IsSignaled in
the SDK); WaitAny, TryWaitAny and WaitAnyImpl clear nothing, and the TryWaitEvent or WaitEvent the game makes after takes an
auto-clear event's signal. The host's scan took it. nn::async's Await(EventType*) looks with TryWaitAny, parks its task, and
looks again with TryWaitAny once the scheduler's WaitAny has seen the event set and resumed it: with the signal taken by the
scheduler's look the task found the event clear and parked again, for good (and ExecutionBlocker::IsBlocked's TryWaitAny took
signals the same way). A start that set such an event before its task parked went on; one that set it after did not.

The real functions (event_signal, event_wait_body's try path, the HOS_EVENT_ATOMIC ones, event_peek, holder_ready, wait_any,
Link/Unlink, poke_multiwait and the watched-address table) are cut out of host/nn_os_sync.c and compiled with a single-threaded
harness that plays Await's steps on an auto-clear event set after the task parked:
- by default the resumed task's TryWaitAny finds the event set, IsBlocked's look takes nothing, TryWaitEvent takes the signal
  once; a manual-clear event stays set; an untimed WaitAny that sleeps until the event is set returns its holder;
- HOS_MW_TAKE=1: the scheduler's WaitAny takes it, as before 12-05 (the lost wake), so the switch gives the old behaviour;
- both with and without HOS_EVENT_ATOMIC=1.
The source is read too: the event case of holder_ready goes through event_peek, which takes only with the switch, and wait_any
reads the switch before it takes mw_lock (its log line).

    python -I -B tests/test_mw_event_take.py [--cc clang]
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
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef long LONG;
typedef unsigned long DWORD;
typedef struct { int x; } SRWLOCK;
typedef struct { int x; } CONDITION_VARIABLE;
#define SRWLOCK_INIT {0}
#define CONDITION_VARIABLE_INIT {0}
#define INFINITE 0xFFFFFFFFu
#define hos_log(...) ((void)0)
static LONG InterlockedCompareExchange(volatile LONG *p, LONG x, LONG c) { LONG v = *p; if (v == c) *p = x; return v; }
static LONG InterlockedIncrement(volatile LONG *p) { return ++*p; }
static LONG InterlockedDecrement(volatile LONG *p) { return --*p; }
static int lock_depth;
static void AcquireSRWLockExclusive(SRWLOCK *l) { (void)l; lock_depth++; }
static void ReleaseSRWLockExclusive(SRWLOCK *l) { (void)l; lock_depth--; }
static void WakeAllConditionVariable(CONDITION_VARIABLE *cv) { (void)cv; }
static void WakeConditionVariable(CONDITION_VARIABLE *cv) { (void)cv; }
typedef struct Obj {
    uint64_t key, event; int kind, sem_max; struct Obj **links; int nlinks, caplinks; struct Obj *mw;
    int64_t due_ns, sig_ns; int sem, qlen, qcap, signaled, autoclear, mwait; SRWLOCK lk; CONDITION_VARIABLE cv;
} Obj;
static int64_t now_ns = 1000;
static int64_t hos_now_ns(void) { return now_ns += 100000; }
enum { HOS_CHAIN_WAIT = 1, HOS_CHAIN_WOKE, HOS_CHAIN_SIGNAL };
#define HOS_CHAIN(kind, key) ((void)(kind), (void)(key))
static volatile int hos_chain_on;
static void hos_chain_note(int kind, uint64_t key, uint64_t lr) { (void)kind, (void)key, (void)lr; }
static int sleeps;
static void (*on_sleep)(void);
static int hos_cv_sleep(void *cv, void *lk, unsigned ms) {
    (void)cv, (void)lk, (void)ms;
    if (++sleeps > 1000) { puts("FAIL: a wait never ended"); exit(1); }
    if (on_sleep) on_sleep();
    return 0;
}
static void spin_until_set(Obj *o, volatile int *flag) { (void)o, (void)flag; }
static void hos_wait_note(const char *what, uint64_t key) { (void)what, (void)key; }
static int wait_until(Obj *o, int64_t deadline) { (void)o, (void)deadline; return 0; }
static int wake_lat_on(void) { return 0; }
static void wake_lat_note(int how, int64_t lat_ns) { (void)how, (void)lat_ns; }
@KINDS@
@HOLDER_ENUM@
static Obj objs[64];
static Obj *obj(uint64_t key, int kind) { objs[key].key = key; objs[key].kind = kind; return &objs[key]; }
static Obj *obj_nockpt(uint64_t key, int kind) { return obj(key, kind); }
typedef struct { uint64_t x[8]; } Ctx;
#define ARG(i) (c->x[i])
#define HLE(name) static void name(Ctx *c)
@FUNCTIONS@
static int bad;
static void check(int ok, const char *what) { if (!ok) { printf("FAIL: %s\n", what); bad = 1; } }
static void call(void (*f)(Ctx *), uint64_t a, uint64_t b) { Ctx c = {{a, b}}; f(&c); }
enum { EV = 1, MAN = 2, TASK_MW = 10, SCHED_MW = 11, BLOCKER_MW = 12, OTHER_MW = 13, HOLDER = 20, MAN_HOLDER = 21 };
static void set_event(void) { if (sleeps == 3) event_signal(&objs[EV]); }
int main(void) {
    const int take = getenv("HOS_MW_TAKE") && atoi(getenv("HOS_MW_TAKE")) != 0;
    objs[EV].key = EV, objs[EV].kind = K_EVENT, objs[EV].autoclear = 1;    /* (an auto-clear event, as the game's) */
    objs[MAN].key = MAN, objs[MAN].kind = K_EVENT, objs[MAN].autoclear = 0;
    objs[HOLDER].event = EV, objs[HOLDER].sem_max = H_EVENT;               /* (Await's one holder, on its task's stack) */
    objs[MAN_HOLDER].event = MAN, objs[MAN_HOLDER].sem_max = H_EVENT;
    (void)event_atomic();

    /* nn::async's Await(EventType*): the task looks (its own GroupWait: TryWaitAny), the event is clear: it parks */
    call(LINK, TASK_MW, HOLDER);
    check(wait_any(TASK_MW, 0) == 0, "the task's first look finds the event clear");
    call(UNLINK, HOLDER, 0);
    /* the scheduler monitors the parked task's holder; the event is set only now; its WaitAny resumes the task */
    call(LINK, SCHED_MW, HOLDER);
    event_signal(&objs[EV]);
    check(wait_any(SCHED_MW, -1) == HOLDER, "the scheduler's WaitAny returns the parked task's holder once the event is set");
    call(UNLINK, HOLDER, 0);
    /* ExecutionBlocker::IsBlocked: a TryWaitAny of its own */
    call(LINK, BLOCKER_MW, HOLDER);
    const uint64_t blocker_saw = wait_any(BLOCKER_MW, 0);
    call(UNLINK, HOLDER, 0);
    /* the resumed task looks again */
    call(LINK, TASK_MW, HOLDER);
    const uint64_t task_saw = wait_any(TASK_MW, 0);
    call(UNLINK, HOLDER, 0);
    if (!take) {
        check(blocker_saw == HOLDER, "IsBlocked's TryWaitAny sees the event set");
        check(task_saw == HOLDER, "the resumed task's TryWaitAny still finds the event set (no signal taken by a WaitAny)");
        check(objs[EV].signaled == 1, "the auto-clear event is still set after three WaitAny looks");
        check(event_wait_body(&objs[EV], 0, 1) == 1, "TryWaitEvent takes the signal");
        check(event_wait_body(&objs[EV], 0, 1) == 0, "and it is gone after");
    } else {
        check(blocker_saw == 0 && task_saw == 0, "HOS_MW_TAKE=1: the scheduler's WaitAny took the signal, as before 12-05");
        check(objs[EV].signaled == 0, "HOS_MW_TAKE=1: the auto-clear event is clear after the scheduler's WaitAny");
    }
    objs[EV].signaled = 0;

    /* a manual-clear event stays set through any number of looks, either way */
    call(LINK, SCHED_MW, MAN_HOLDER);
    event_signal(&objs[MAN]);
    check(wait_any(SCHED_MW, 0) == MAN_HOLDER && wait_any(SCHED_MW, -1) == MAN_HOLDER && objs[MAN].signaled == 1,
          "a manual-clear event stays set through WaitAny");
    call(UNLINK, MAN_HOLDER, 0);

    /* an untimed WaitAny that sleeps until the event is set returns its holder; two multi-waits over it both see it */
    call(LINK, SCHED_MW, HOLDER);
    sleeps = 0, on_sleep = set_event;
    check(wait_any(SCHED_MW, -1) == HOLDER && sleeps >= 3, "an untimed WaitAny returns the holder of the event set while it slept");
    on_sleep = NULL;
    call(UNLINK, HOLDER, 0);
    call(LINK, OTHER_MW, HOLDER);
    const uint64_t other_saw = wait_any(OTHER_MW, 0);
    call(UNLINK, HOLDER, 0);
    check(other_saw == (take ? 0 : HOLDER), take ? "HOS_MW_TAKE=1: a second multi-wait finds the signal taken"
                                                 : "a second multi-wait over the same auto-clear event sees it set too");
    if (lock_depth) { printf("FAIL: %d locks left held\n", lock_depth); bad = 1; }
    puts(bad ? "FAILED" : "ok");
    return bad;
}
"""


def fixture(source):
    parts = [source[source.index("static const char *const kind_names[]"):source.index("/* Wait on o->cv until")],
             source[source.index("static SRWLOCK mw_lock = SRWLOCK_INIT;"):source.index("/* o: the object that changed")],
             block(source, "static void poke_multiwait("),
             re.search(r"static volatile LONG mw_take_on = -1;", source).group(0),
             block(source, "static void mw_take_read(void) {"),
             block(source, "static int event_take_atomic(Obj *e) {"),
             block(source, "static int event_wait_atomic(Obj *e, int64_t timeout_ns, int try_only) {"),
             block(source, "static int event_wait_body(Obj *e, int64_t timeout_ns, int try_only) {"),
             block(source, "static int event_peek(Obj *e) {"),
             block(source, "static void event_signal(Obj *e) {"),
             block(source, "static int holder_ready("), block(source, "static uint64_t holder_watch("),
             block(source, "static uint64_t wait_any(")]
    defines = []
    for alias, name in (("LINK", "LinkMultiWaitHolder"), ("UNLINK", "UnlinkMultiWaitHolder")):
        marker = re.search(r"HLE\((_ZN2nn2os\d+%sE\w*)\)" % name, source)
        parts.append(block(source, marker.group(0)))
        defines.append("#define %s %s" % (alias, marker.group(1)))
    enum = re.search(r"enum \{ H_EVENT[^}]*\};", source).group(0)
    kinds = re.search(r"enum \{ K_MUTEX = 1[^}]*\};", source).group(0)
    return HARNESS.replace("@KINDS@", kinds).replace("@HOLDER_ENUM@", enum).replace("@FUNCTIONS@", "\n".join(parts + defines))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cc", default="clang")
    parser.add_argument("--source", type=Path, default=ROOT / "host/nn_os_sync.c")
    args = parser.parse_args()
    source = args.source.read_text(encoding="utf-8")

    # the source: the scan's event look is event_peek, which takes a signal only with HOS_MW_TAKE; wait_any reads the switch
    # before mw_lock (mw_take_read may log)
    try:
        ready, peek, wait = block(source, "static int holder_ready("), block(source, "static int event_peek(Obj *e) {"), \
            block(source, "static uint64_t wait_any(")
    except ValueError as e:
        fail("a function this test reads is not there (%s)" % e)
    if "case H_EVENT: return event_peek(obj_nockpt(h->event, K_EVENT));" not in ready:
        fail("holder_ready's event case no longer goes through event_peek")
    code = re.sub(r"/\*.*?\*/", " ", peek, flags=re.S)
    if "take" not in code or not re.search(r"e->autoclear && take\)", code) or not re.search(r"take \? event_take_atomic\(e\)", code):
        fail("event_peek takes an auto-clear event's signal without HOS_MW_TAKE")
    if not (0 <= wait.find("mw_take_read();") < wait.find("AcquireSRWLockExclusive(&mw_lock)")):
        fail("wait_any reads HOS_MW_TAKE (mw_take_read) after it takes mw_lock, or not at all")

    compiler = shutil.which(args.cc)
    if not compiler:
        raise SystemExit("C compiler not found: " + args.cc)
    flags = subprocess.CREATE_NO_WINDOW if os.name == "nt" else 0
    with tempfile.TemporaryDirectory(prefix="mw-event-take-") as temporary:
        folder = Path(temporary)
        (folder / "fixture.c").write_text(fixture(source), encoding="utf-8")
        exe = folder / ("fixture.exe" if os.name == "nt" else "fixture")
        built = subprocess.run([compiler, "-std=gnu17", "-O1", "-w", str(folder / "fixture.c"), "-o", str(exe)],
                               capture_output=True, text=True, timeout=180)
        if built.returncode:
            print(built.stdout + built.stderr)
            fail("the fixture did not build")
        base = {k: v for k, v in os.environ.items() if not k.startswith("HOS_")}
        for take in ("", "1"):
            for atomic in ("", "1"):
                env = dict(base)
                if take:
                    env["HOS_MW_TAKE"] = take
                if atomic:
                    env["HOS_EVENT_ATOMIC"] = atomic
                mode = "HOS_MW_TAKE=%s HOS_EVENT_ATOMIC=%s" % (take or "unset", atomic or "unset")
                result = subprocess.run([str(exe)], env=env, capture_output=True, text=True, timeout=60, creationflags=flags)
                print(mode + ":", result.stdout.strip())
                if result.returncode:
                    fail(mode)
    print("PASS: WaitAny and TryWaitAny leave an event's signal set (nn::async's Await finds it again after the scheduler's "
          "WaitAny; TryWaitEvent takes it); HOS_MW_TAKE=1 takes it as before; with and without HOS_EVENT_ATOMIC")


if __name__ == "__main__":
    main()
