"""The sound stop queue's adder runs under the queue's own lock: the crash entering adult Lost Woods (host/oot_sound_queue.c,
host/nn_os_sync.c hos_guest_mutex_lock, nx2/oot_patches.py patch_sound_stop_queue).

A module of the sound manager keeps a queue of sounds to stop under its nn::os mutex (+0x30): the queue's update (f_83330fc0)
and its other users lock it, the adder (f_833316a0) appends to it with no lock. On another thread during the update, the
update read a null node (guest 0, its return 0x83331040 on the guest backtrace). The adder is now wrapped, and the host runs
it with the module's mutex held. Three parts, each checked:

- The host's lock of a guest mutex (hos_guest_mutex_lock / hos_guest_mutex_unlock, cut from host/nn_os_sync.c with the real
  mutex functions, mutex_take to mutex_unlock, in a single-threaded harness whose holder lets go from inside a sleep): free,
  it takes the mutex and says it did not wait; recursive for its own thread (a second lock counts 2, one unlock leaves it
  held); while another thread holds it through the game's LockMutex (mutex_lock), it sleeps until that thread's unlock and
  then says it waited; while the host's lock holds it, the game's LockMutex sleeps until the host's unlock; a mutex reserved
  for a woken waiter with no owner is not "owned by another thread"; HOS_MUTEX_WATCH's "locked (host)" and "unlock (host)"
  name the guest return address. Broken variants must fail: a host lock that does not wait for the owner, and one that says
  it did not wait.
- The wrapper (host/oot_sound_queue.c as it is, over stand-ins of the host's lock): the adder runs between the lock and the
  unlock of the module's +0x30 mutex (held while it runs; the unlock's address is the lock's, whatever the adder leaves in
  x0); a null module runs it alone; an add that waited is counted after the unlock and logged at the 1st, 10th, 100th wait
  with the adds, the waits and the longest wait from one snapshot; HOS_SOUND_QUEUE_LOCK=0, off, no or false (any case,
  blanks around) runs the adder alone and says so once; unset, empty, 1 or anything else: the lock.
- The patch: f_833316a0's body kept beside its entry as sound_stop_add_game, the entry calling the host with it, the host's
  function declared; a lift patched again is left as it is; the registers as locals too; a body that is not this adder
  (a lock of its own, another return address) or a file without it is left as it is; apply makes it in the supported build's
  lift only and counts it.

    python -I -B tests/test_sound_queue_lock.py [--cc clang]
"""
import argparse
import inspect
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

RUN_ALL_ARGS = ["--cc", "clang"]

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "nx2"))
import oot_patches  # noqa: E402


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


# ---- the host's lock of a guest mutex, against the real mutex code ------------------------------------------------------
LOCK_HARNESS = r"""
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
static uint64_t hos_fiber_of_ctx(const Ctx *c) { (void)c; return 0; }
static void hos_thread_snapshot(const char *why) { (void)why; }
static char logged[16][512];
static int nlogged;
static void hos_log(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    if (nlogged < 16) vsnprintf(logged[nlogged], sizeof logged[0], fmt, ap);
    nlogged++;
    va_end(ap);
}
static int64_t now_ns = 1000000000;
static int64_t hos_now_ns(void) { return now_ns; }
enum { HOS_CHAIN_WAIT = 1, HOS_CHAIN_WOKE, HOS_CHAIN_SIGNAL };
#define HOS_CHAIN(kind, key) ((void)(kind), (void)(key))
static volatile int hos_chain_on;
static void hos_chain_note(int kind, uint64_t key, uint64_t lr) { (void)kind, (void)key, (void)lr; }
static CONDITION_VARIABLE mw_cv;
@KINDS@
static void hos_wait_note(const char *what, uint64_t key) { (void)what, (void)key; }
typedef struct Obj {
    uint64_t key; int kind; SRWLOCK lk; CONDITION_VARIABLE cv; HosThread *owner; int count, mwait;
    uint64_t take_lr, relock_lr; const Ctx *take_ctx; int reserved, spin_misses, spin_waits;
    int cv_waiting, cv_owed, cv_mixed, cv_in; struct Obj *cv_mutex, *cv_owed_mutex[8];
} Obj;
static int sleeps;
static void (*on_sleep)(void);
static int hos_cv_sleep(void *cv, void *lk, unsigned ms) {
    (void)cv, (void)lk;
    if (!locks_held) { puts("FAIL: a mutex sleep without m->lk"); exit(1); }
    now_ns += (int64_t)ms * 1000000;
    if (++sleeps > 20) { puts("FAIL: a mutex wait never ended"); exit(1); }
    if (on_sleep) on_sleep();
    return 0;
}
static void spin_until_free(Obj *o) { (void)o; }
@OBJ_SLEEP@
@FUNCTIONS@
static uint64_t watch_addr;
static char watch_lines[8][160];
static int nwatch;
static int watched(uint64_t m) { return m && m == watch_addr; }
static void watch_log(const char *what, uint64_t m, uint64_t cv, Ctx *c, Obj *o) {
    (void)cv;
    if (nwatch < 8) snprintf(watch_lines[nwatch], sizeof watch_lines[0], "%s %#llx lr %#llx count %d", what,
                             (unsigned long long)m, (unsigned long long)(c ? c->x[30] : 0), o ? o->count : -1);
    nwatch++;
}
static Obj mo;
static int lookups;
static Obj *obj(uint64_t key, int kind) {
    lookups++;
    if (key != 0x2030 || kind != K_MUTEX) { puts("FAIL: the host's lock looked up another object"); exit(1); }
    return &mo;
}
@HOSTLOCK@
static int bad;
static void check(int ok, const char *what) { if (!ok) { printf("FAIL: %s\n", what); bad = 1; } }
static Ctx at(uint64_t lr) { Ctx c; memset(&c, 0, sizeof c); c.x[30] = lr; return c; }
static HosThread adder = {"ModuleSystemWorker4", 0x70, 7000, 0, 0, 0}, update = {"SoundThread", 0x71, 7100, 0, 0, 0};
static Ctx adder_ctx, update_ctx;
static int released;
static void update_lets_go(void) {   /* (the game's update unlocks from inside the adder's sleep) */
    if (released) return;
    HosThread *was = self_;
    self_ = &update;
    mutex_unlock(&mo, 0x2030, &update_ctx);
    self_ = was;
    released = 1;
}
static void adder_lets_go(void) {   /* (the host's unlock from inside the update's sleep) */
    if (released) return;
    HosThread *was = self_;
    self_ = &adder;
    hos_guest_mutex_unlock(&adder_ctx, 0x2030);
    self_ = was;
    released = 1;
}
static void owed_taken(void) {   /* (the woken waiter the mutex was reserved for takes it and lets it go) */
    if (released) return;
    __atomic_sub_fetch(&mo.reserved, 1, __ATOMIC_SEQ_CST);
    released = 1;
}
int main(void) {
    mo.key = 0x2030, mo.kind = K_MUTEX;
    /* free: taken, no wait */
    self_ = &adder;
    adder_ctx = at(0x83376fb4);
    check(hos_guest_mutex_lock(&adder_ctx, 0x2030) == 0, "a free mutex: the lock says it did not wait");
    check(mo.owner == &adder && mo.count == 1 && mo.take_lr == 0x83376fb4 && mo.take_ctx == &adder_ctx,
          "a free mutex: the host's lock holds it, its take noted as LockMutex's is");
    check(lookups == 1, "the lock looks its object up once (the lookup's checkpoint, as LockMutex's)");
    /* recursive for its own thread */
    Ctx again = at(0x83376fc0);
    check(hos_guest_mutex_lock(&again, 0x2030) == 0 && mo.count == 2 && mo.relock_lr == 0x83376fc0,
          "a second lock by the same thread counts 2 and says it did not wait");
    hos_guest_mutex_unlock(&adder_ctx, 0x2030);
    check(mo.owner == &adder && mo.count == 1, "one unlock of two leaves it held");
    hos_guest_mutex_unlock(&adder_ctx, 0x2030);
    check(!mo.owner && mo.count == 0, "the last unlock lets it go");
    check(sleeps == 0, "no sleep for a free mutex");
    /* the game's update holds it (LockMutex): the host's lock sleeps until its unlock, and says it waited */
    self_ = &update;
    update_ctx = at(0x83330ff8);
    mutex_lock(&mo, 0x2030, &update_ctx);
    self_ = &adder, released = 0, sleeps = 0, on_sleep = update_lets_go;
    const int said = hos_guest_mutex_lock(&adder_ctx, 0x2030);
    on_sleep = NULL;
    check(released, "the host's lock waited for the update's unlock");
    check(sleeps >= 1, "the host's lock slept on the mutex");
    check(said == 1, "a lock that found the mutex owned by another thread says it waited");
    check(mo.owner == &adder && mo.count == 1 && mo.take_lr == 0x83376fb4, "the host's lock has it after the update's unlock");
    /* the host's lock holds it: the game's LockMutex sleeps until the host's unlock */
    self_ = &update, released = 0, sleeps = 0, on_sleep = adder_lets_go;
    mutex_lock(&mo, 0x2030, &update_ctx);
    on_sleep = NULL;
    check(released && sleeps >= 1, "the game's LockMutex waited for the host's unlock");
    check(mo.owner == &update && mo.count == 1, "the game's update has it after the host's unlock");
    mutex_unlock(&mo, 0x2030, &update_ctx);
    check(!mo.owner, "free again");
    /* reserved for a woken waiter, no owner: not owned by another thread */
    mo.reserved = 1;
    self_ = &adder, released = 0, sleeps = 0, on_sleep = owed_taken;
    check(hos_guest_mutex_lock(&adder_ctx, 0x2030) == 0, "a mutex reserved for a woken waiter, with no owner, is not "
                                                         "said to be owned by another thread");
    on_sleep = NULL;
    check(mo.owner == &adder && mo.reserved == 0, "the host's lock takes it once the owed waiter is done");
    hos_guest_mutex_unlock(&adder_ctx, 0x2030);
    /* HOS_MUTEX_WATCH */
    watch_addr = 0x2030, nwatch = 0;
    hos_guest_mutex_lock(&adder_ctx, 0x2030);
    hos_guest_mutex_unlock(&adder_ctx, 0x2030);
    check(nwatch == 2 && !strcmp(watch_lines[0], "locked (host) 0x2030 lr 0x83376fb4 count 1")
          && !strcmp(watch_lines[1], "unlock (host) 0x2030 lr 0x83376fb4 count 1"),
          "HOS_MUTEX_WATCH: the host's lock and unlock, with the guest return address");
    if (nwatch == 2) printf("  %s\n  %s\n", watch_lines[0], watch_lines[1]);
    if (locks_held) { printf("FAIL: %d locks left held\n", locks_held); bad = 1; }
    puts(bad ? "FAILED" : "ok");
    return bad;
}
"""
# (broken variants of the host's lock, each must fail: (what, the text it replaces, its replacement))
LOCK_MUTATIONS = (("a host lock that does not wait for the owner", "        else mutex_lock(m, guest, c);\n",
                   "        else { m->owner = self; mutex_took(m, c); }\n"),
                  ("a host lock that says it did not wait", "    return seen != NULL;\n", "    return 0;\n"))


def lock_fixture(source):
    start = source.index("static int mutex_take(Obj *m, HosThread *self) {")
    end = source.index("/* a condition variable's wait: the mutex given back whatever its count; the count it had */")
    part = source[start:end]
    host = (block(source, "int hos_guest_mutex_lock(Ctx *c, uint64_t guest) {") + "\n"
            + block(source, "void hos_guest_mutex_unlock(Ctx *c, uint64_t guest) {") + "\n")
    kinds = re.search(r"enum \{ K_MUTEX = 1[^}]*\};", source).group(0)
    obj_sleep = source[source.index("static const char *const kind_names[]"):source.index("/* Wait on o->cv until")]
    return (LOCK_HARNESS.replace("@KINDS@", kinds).replace("@OBJ_SLEEP@", obj_sleep).replace("@FUNCTIONS@", part)
            .replace("@HOSTLOCK@", host))


# ---- the wrapper, host/oot_sound_queue.c as it is ------------------------------------------------------------------------
WRAP_HOS_H = r"""#pragma once
#include <stdint.h>
typedef struct { uint64_t x[32]; } Ctx;
typedef void (*A64Fn)(Ctx *);
void hos_log(const char *fmt, ...);
int64_t hos_now_ns(void);
int hos_guest_mutex_lock(Ctx *c, uint64_t guest);
void hos_guest_mutex_unlock(Ctx *c, uint64_t guest);
"""
WRAP_WINDOWS_H = r"""#pragma once
typedef struct { int held; } SRWLOCK;
#define SRWLOCK_INIT {0}
static inline void AcquireSRWLockExclusive(SRWLOCK *l) { l->held++; }
static inline void ReleaseSRWLockExclusive(SRWLOCK *l) { l->held--; }
"""
WRAP_FIXTURE = r"""#include "hos.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
void hos_oot_sound_stop_add(Ctx *c, A64Fn add);
static char trace[4096];
static void note(const char *fmt, ...) {
    char one[256];
    va_list a;
    va_start(a, fmt), vsnprintf(one, sizeof one, fmt, a), va_end(a);
    if (strlen(trace) + strlen(one) + 2 < sizeof trace) strcat(trace, one), strcat(trace, ";");
}
static char logs[32][512];
static int nlogs;
void hos_log(const char *fmt, ...) {
    va_list a;
    va_start(a, fmt);
    if (nlogs < 32) vsnprintf(logs[nlogs], sizeof logs[0], fmt, a);
    va_end(a);
    nlogs++;
    note("log");
}
static int64_t now_ns = 5000000000;
int64_t hos_now_ns(void) { return now_ns; }
static int held, waits_next;
static int64_t wait_next_ns;
int hos_guest_mutex_lock(Ctx *c, uint64_t guest) {
    note("lock %#llx lr %#llx", (unsigned long long)guest, (unsigned long long)c->x[30]);
    held++;
    now_ns += wait_next_ns;
    return waits_next;
}
void hos_guest_mutex_unlock(Ctx *c, uint64_t guest) {
    (void)c;
    note("unlock %#llx", (unsigned long long)guest);
    held--;
}
static void game_adder(Ctx *c) {   /* (the adder: returns its bool in x0, as the game's) */
    note(held ? "body (held)" : "body");
    c->x[0] = 1;
}
static int fails;
#define CHECK(x) do { if (!(x)) { printf("FAIL line %d: %s\n  trace: %s\n", __LINE__, #x, trace); fails++; } } while (0)
static void add(uint64_t module) {
    Ctx c;
    memset(&c, 0, sizeof c);
    c.x[0] = module, c.x[30] = 0x83376fb4;
    trace[0] = 0;
    hos_oot_sound_stop_add(&c, game_adder);
}
int main(int argc, char **argv) {
    const int locked = argc > 1 && !strcmp(argv[1], "locked");
    add(0x10000000);
    if (locked) {
        CHECK(!strcmp(trace, "lock 0x10000030 lr 0x83376fb4;body (held);unlock 0x10000030;"));
    } else {
        CHECK(!strcmp(trace, "log;body;") || !strcmp(trace, "body;"));
        CHECK(nlogs == 1 && strstr(logs[0], "sound queue: HOS_SOUND_QUEUE_LOCK=0: the stop queue's adder runs with no lock"));
        add(0x10000000);
        CHECK(!strcmp(trace, "body;"));
        CHECK(nlogs == 1);   /* (said once) */
        puts(fails ? "FAILED" : "ok (no lock)");
        return fails != 0;
    }
    CHECK(nlogs == 0);   /* (an add that did not wait logs nothing) */
    add(0);
    CHECK(!strcmp(trace, "body;"));   /* (a null module: the adder alone) */
    /* an add that waited 5 us: counted after the unlock, the 1st wait logged with the adds so far */
    waits_next = 1, wait_next_ns = 5000;
    add(0x10000000);
    CHECK(!strcmp(trace, "lock 0x10000030 lr 0x83376fb4;body (held);unlock 0x10000030;log;"));
    CHECK(nlogs == 1 && strstr(logs[0], "found its lock owned by another thread 1 times in 2 adds, the longest wait 5 us"));
    /* waits of 700 us and 30 us, then up to the 10th: one line at the 10th, with the longest */
    wait_next_ns = 700000;
    add(0x10000000);
    wait_next_ns = 30000;
    for (int i = 3; i <= 9; i++) add(0x10000000);
    CHECK(nlogs == 1);
    waits_next = 0;
    add(0x10000000);   /* (an add that did not wait: counted, not logged) */
    CHECK(nlogs == 1);
    waits_next = 1;
    add(0x10000000);
    CHECK(nlogs == 2 && strstr(logs[1], "10 times in 12 adds, the longest wait 700 us"));
    for (int i = 11; i <= 99; i++) add(0x10000000);
    CHECK(nlogs == 2);
    add(0x10000000);
    CHECK(nlogs == 3 && strstr(logs[2], "100 times in 102 adds"));
    CHECK(held == 0);
    if (nlogs >= 2) printf("  %s\n", logs[1]);
    puts(fails ? "FAILED" : "ok (locked)");
    return fails != 0;
}
"""


# ---- the patch -------------------------------------------------------------------------------------------------------------
LIFTED_ADDER = r"""void f_833316a0(Ctx *__restrict A64_NOESC c) {
    uint8_t fn_ = c->n, fz_ = c->z, fc_ = c->c, fv_ = c->v;
    { uint64_t _b=c->x[31]; int64_t _o=-48; recomp_stp64_sp(c,(_b+_o),c->x[29],c->x[30]); c->x[31]=_b+_o; }
if (c->x[1] == 0) { goto L_8333173c; }
    c->x[8]=recomp_load64(c,c->x[0] + 0);
    c->x[9]=recomp_load64(c,c->x[9] + 32);
{ uint64_t _t = c->x[9]; c->x[30] = 0x833316e8ULL; A64_ICALL(c, _t); }
if (((c->x[0] >> 0) & 1)) { goto L_83331750; }
    c->x[8]=recomp_load32(c,c->x[21] + 296);
    c->x[9]=recomp_load32(c,c->x[21] + 300);
    c->x[8]=recomp_load64(c,c->x[21] + 312);
if (c->x[8] == 0) { goto L_8333170c; }
    c->x[9]=recomp_load64(c,c->x[8] + 0);
    recomp_store64(c,c->x[21] + 312,c->x[9]);
L_8333170c:;
    c->x[10]=recomp_load64(c,c->x[21] + 304);
    recomp_store64(c,(c->x[10] + ((c->x[9]) << 3)),c->x[8]);
    recomp_store32(c,c->x[21] + 296,c->x[8]);
L_8333173c:;
    c->x[0] = 0x1ULL;
return;
L_83331750:;
c->n = fn_; c->z = fz_; c->c = fc_; c->v = fv_; TAILCALL(f_83331480);
}
"""
LIFTED = ('#include "a64.h"\nvoid f_833316a0(Ctx *A64_NOESC);\n\n'
          "void f_833315a0(Ctx *__restrict A64_NOESC c) {\n    c->x[30] = 0x833315c8ULL; f_851047f0(c);\n}\n"
          + LIFTED_ADDER + "void f_83331770(Ctx *__restrict A64_NOESC c) {\n    c->x[0] = 0;\n}\n")


def check_patch():
    out, n = oot_patches.patch_sound_stop_queue(LIFTED)
    if n != 1 or out == LIFTED:
        fail("the adder was not wrapped")
    entry = out[out.index(oot_patches.SOUND_STOP_HEAD):out.index(oot_patches.SOUND_STOP_BODY_HEAD)]
    if oot_patches.SOUND_STOP_CALL not in entry or "recomp_" in entry:
        fail("the adder's entry does not call the host with its body alone:\n" + entry)
    body = out[out.index(oot_patches.SOUND_STOP_BODY_HEAD):out.index("void f_83331770(")]
    if body != LIFTED_ADDER.replace(oot_patches.SOUND_STOP_HEAD, oot_patches.SOUND_STOP_BODY_HEAD, 1):
        fail("the adder's body is not kept as it was, beside its entry")
    if out.count(oot_patches.SOUND_STOP_DECL) != 1 or not out.startswith('#include "a64.h"\n' + oot_patches.SOUND_STOP_DECL):
        fail("the host's function is not declared once, after a64.h")
    if "void f_833315a0(Ctx *__restrict A64_NOESC c) {\n    c->x[30] = 0x833315c8ULL; f_851047f0(c);\n}\n" not in out:
        fail("another function was changed")
    if oot_patches.patch_sound_stop_queue(out) != (out, 1):
        fail("a lift patched again is changed again")
    local = LIFTED.replace("c->x[21] + ", "x21_ + ")
    lout, ln = oot_patches.patch_sound_stop_queue(local)
    if ln != 1 or oot_patches.SOUND_STOP_CALL not in lout:
        fail("the adder with its registers as locals is not wrapped")
    for what, other in (("a lock of its own", LIFTED.replace("    c->x[8]=recomp_load64(c,c->x[0] + 0);\n",
                                                             "c->x[30] = 0x833316b0ULL; f_851047f0(c);\n", 1)),
                        ("another return address", LIFTED.replace("0x833316e8ULL", "0x833316ecULL")),
                        ("no tail call of the immediate stop", LIFTED.replace("TAILCALL(f_83331480);", "return;")),
                        ("no free list", LIFTED.replace(" + 312", " + 316"))):
        if oot_patches.patch_sound_stop_queue(other) != (other, 0):
            fail("a body with %s (another game version) was wrapped" % what)
    none = LIFTED.replace(LIFTED_ADDER, "")
    if oot_patches.patch_sound_stop_queue(none) != (none, 0):
        fail("a file without the adder was changed")
    apply = inspect.getsource(oot_patches.apply)
    if 'done["sound stop queue lock"] = 0' not in apply or "stop, n = patch_sound_stop_queue(out)" not in apply:
        fail("apply does not make and count the wrap")
    guarded = apply[apply.index("stop, n = patch_sound_stop_queue(out)") - 200:apply.index("stop, n = patch_sound_stop_queue(out)")]
    if "if protect_hearts:" not in guarded:
        fail("the wrap is made in lifts other than the supported build's")
    if "hos_oot_sound_stop_add(Ctx *c, A64Fn add)" not in (ROOT / "host" / "oot_sound_queue.c").read_text(encoding="utf-8"):
        fail("host/oot_sound_queue.c has no hos_oot_sound_stop_add as the patch declares it")
    print("PASS: the patch wraps f_833316a0 once (registers or locals), keeps its body beside its entry, declares the host's "
          "function; a lift patched again, another version's body and a file without it are left as they are; the supported "
          "build only")


def build(cc, folder, name, sources, extra=()):
    exe = folder / (name + (".exe" if os.name == "nt" else ""))
    built = subprocess.run([cc, "-std=gnu11", "-O1", "-Wall", "-Wextra", "-Wno-unused-function", "-Wno-unused-parameter",
                            *extra, *[str(s) for s in sources], "-o", str(exe)], capture_output=True, text=True, timeout=180)
    return exe, built


def run(exe, env=None, args=()):
    flags = subprocess.CREATE_NO_WINDOW if os.name == "nt" else 0
    return subprocess.run([str(exe), *args], env=env, capture_output=True, text=True, timeout=60, creationflags=flags)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cc", default="clang")
    args = parser.parse_args()
    check_patch()
    cc = shutil.which(args.cc)
    if not cc:
        raise SystemExit("C compiler not found: " + args.cc)
    source = (ROOT / "host" / "nn_os_sync.c").read_text(encoding="utf-8")
    base = {k: v for k, v in os.environ.items() if not k.startswith("HOS_")}
    with tempfile.TemporaryDirectory(prefix="sound-queue-") as temporary:
        folder = Path(temporary)
        try:
            fixture = lock_fixture(source)
        except (ValueError, AttributeError) as e:
            fail("a text this test reads in host/nn_os_sync.c is not there (%s)" % e)
        (folder / "lock.c").write_text(fixture, encoding="utf-8")
        exe, built = build(cc, folder, "lock", [folder / "lock.c"], ("-w",))
        if built.returncode:
            print(built.stdout + built.stderr)
            fail("the host lock's fixture did not build")
        result = run(exe, base)
        print("host lock:", result.stdout.strip())
        if result.returncode:
            fail("the host's lock of a guest mutex")
        for what, old, new in LOCK_MUTATIONS:
            if fixture.count(old) != 1:
                fail("the broken variant '%s' finds no place: %r" % (what, old))
            (folder / "mut.c").write_text(fixture.replace(old, new, 1), encoding="utf-8")
            mexe, mbuilt = build(cc, folder, "mut", [folder / "mut.c"], ("-w",))
            if mbuilt.returncode:
                print(mbuilt.stdout + mbuilt.stderr)
                fail("the broken variant '%s' did not build" % what)
            mres = run(mexe, base)
            if not mres.returncode:
                fail("the broken variant '%s' passed" % what)
            print("broken variant caught: %s (%s)" % (what, mres.stdout.strip().splitlines()[0]))
        (folder / "hos.h").write_text(WRAP_HOS_H, encoding="utf-8")
        (folder / "windows.h").write_text(WRAP_WINDOWS_H, encoding="utf-8")
        (folder / "wrap.c").write_text(WRAP_FIXTURE, encoding="utf-8")
        (folder / "oot_sound_queue.c").write_text((ROOT / "host" / "oot_sound_queue.c").read_text(encoding="utf-8"),
                                                  encoding="utf-8")
        wexe, wbuilt = build(cc, folder, "wrap", [folder / "wrap.c", folder / "oot_sound_queue.c"],
                             ("-Werror", "-I", str(folder)))
        if wbuilt.returncode:
            print(wbuilt.stdout + wbuilt.stderr)
            fail("the wrapper's fixture did not build")
        for value, locked in ((None, True), ("", True), ("1", True), ("yes", True), ("on", True), ("0", False),
                              ("off", False), ("FALSE", False), (" no \t", False), ("00", True), ("offline", True)):
            env = dict(base)
            if value is not None:
                env["HOS_SOUND_QUEUE_LOCK"] = value
            r = run(wexe, env, ("locked" if locked else "unlocked",))
            label = "HOS_SOUND_QUEUE_LOCK=%r" % value if value is not None else "HOS_SOUND_QUEUE_LOCK unset"
            print("%s: %s" % (label, r.stdout.strip().splitlines()[-1] if r.stdout.strip() else ""))
            if r.returncode:
                print(r.stdout + r.stderr)
                fail(label)
    print("PASS: the host's lock of a guest mutex waits for the game's LockMutex and the game's for it, is recursive, says "
          "when it waited (two broken variants caught); the adder runs with the module's +0x30 mutex held, a waited add is "
          "counted after the unlock and logged at 1, 10, 100; HOS_SOUND_QUEUE_LOCK=0/off/no/false runs it alone, said once")


if __name__ == "__main__":
    main()
