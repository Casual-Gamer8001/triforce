"""Events and the object table on real threads (host/nn_os_sync.c, tests/sync_stress_test.c), both ways of each switch:
HOS_EVENT_ATOMIC=1 (off unless set: an event's state one atomic word, a signal waking only the sleepers counted in) and
HOS_OBJ_PACK=1 (off unless set: the table's slots and keys side by side); WaitAny leaving an auto-clear event's signal set
(as Horizon's) and HOS_MW_TAKE=1 (taken). (The AMD fixes package made both switches the default; here they stay off.)

The whole of nn_os_sync.c is compiled with the fixture, beside a hos.h of this test's (its stand-ins are in the fixture),
with probe points that count and jitter, and the table starting at 64 slots so it grows under the readers. The cases:
  switch  what each switch's values read as (unset, empty, 0, 1, 00: HOS_EVENT_ATOMIC on for a number not 0,
          HOS_OBJ_PACK for anything but 0)
  reinit  an event initialized again while a thread sleeps on it, then signaled, or initialized set: the sleeper wakes.
          With HOS_EVENT_ATOMIC=1, a reused object's sleeper count was zeroed and the signal woke nobody: a hang
  ac      auto-clear events signaled one signal at a time by 4 threads (4 ways in), taken by 8 waiters (untimed, timed,
          try) and 2 WaitAny threads: every signal taken exactly once, none slept through, the counts back to 0
  mc      a manual-clear event's signal wakes all 6 waiters, 300 rounds
  table   140,000 objects made by 2 threads while 4 readers find the ones made, lock-free and locked; then the layout
Then mutations, each its own build, each of which must be caught: the sleeper count zeroed on reuse, no wake for an event
initialized set, the packed table probed at stride 1 (caught packed, unseen unpacked: the packing ran), and the auto-clear
take as a store (a double take; up to 3 tries, the one case left to chance).

python -I -B tests/test_sync_stress.py [--cc gcc] [--seconds S] [--no-mutations]
"""
import argparse
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile

RUN_ALL_ARGS = ["--cc", "gcc"]

ROOT = Path(__file__).resolve().parents[1]

HOS_H = r"""/* (tests/test_sync_stress.py: what nn_os_sync.c uses of host/hos.h; tests/sync_stress_test.c defines the functions) */
#pragma once
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
typedef struct Ctx { uint64_t x[32]; } Ctx;
#define HLE(sym) void imp_##sym(Ctx *c)
#define ARG(n) (c->x[n])
#define RET(v) (c->x[0] = (uint64_t)(v))
#define G64(a) (*(uint64_t *)(uintptr_t)(a))
static inline void *hos_guest_range(uint64_t a, uint64_t n) { (void)n; return (void *)(uintptr_t)a; }
void hos_log(const char *fmt, ...);
void hos_fatal(Ctx *c, const char *fmt, ...);
typedef struct HosThread HosThread;
HosThread *hos_self(void);
Ctx *hos_ctx(void);
const char *hos_thread_name(HosThread *t);
int hos_thread_serial(HosThread *t);
uint64_t hos_thread_id(HosThread *t);
unsigned long hos_thread_host_id(HosThread *t);
uint64_t hos_thread_lr_now(HosThread *t);
uint64_t hos_thread_fiber_now(HosThread *t);
const void *hos_thread_sleep_cv(HosThread *t);
uint64_t hos_fiber_of_ctx(const Ctx *c);
void hos_thread_snapshot(const char *why);
void hos_wait_note(const char *what, uint64_t key);
void hos_thread_name_copy(HosThread *t, char *out, size_t cap);
void hos_vcore_checkpoint(void);
enum { HOS_CHAIN_WAIT = 1, HOS_CHAIN_WOKE, HOS_CHAIN_SIGNAL, HOS_CHAIN_SLEEP, HOS_CHAIN_AWAKE, HOS_CHAIN_PRESENT };
extern volatile int hos_chain_on;
void hos_chain_note(int kind, uint64_t key, uint64_t lr);
#define HOS_CHAIN(kind, key) do { if (__builtin_expect(hos_chain_on, 0)) hos_chain_note((kind), (key), 0); } while (0)
int hos_vcore_asked(void);
int hos_cv_sleep(void *cv, void *srw_lock, unsigned ms);
void hos_sleep_ns(int64_t ns);
int64_t hos_now_ns(void);
void stress_point(int p);
"""

# (probe points: each anchor once in the source; 1 a signal finding its event set, 2 a sleeper counted in, 3 between an
# auto-clear take's look and its compare-and-swap, 4 between a signal's set and its look for sleepers)
PROBES = (
    ("if (__atomic_exchange_n(&e->signaled, 1, __ATOMIC_SEQ_CST)) return;",
     "if (__atomic_exchange_n(&e->signaled, 1, __ATOMIC_SEQ_CST)) { stress_point(1); return; }"),
    ("__atomic_add_fetch(&e->mwait, 1, __ATOMIC_SEQ_CST);", "__atomic_add_fetch(&e->mwait, 1, __ATOMIC_SEQ_CST); stress_point(2);"),
    ("    if (!e->autoclear) return 1;\n    return InterlockedCompareExchange(",
     "    if (!e->autoclear) return 1;\n    stress_point(3);\n    return InterlockedCompareExchange("),
    ("        if (__atomic_load_n(&e->mwait, __ATOMIC_SEQ_CST)) {",
     "        stress_point(4);\n        if (__atomic_load_n(&e->mwait, __ATOMIC_SEQ_CST)) {"),
    ("uint64_t ncap = cap ? cap * 2 : 1 << 16;", "uint64_t ncap = cap ? cap * 2 : 1 << 6;"),   # (the small table)
)

KEEP = ("        memset(&o->owner, 0, offsetof(Obj, mwait) - offsetof(Obj, owner));\n"
        "        memset((char *)o + offsetof(Obj, mwait) + sizeof o->mwait, 0, sizeof *o - offsetof(Obj, mwait) - sizeof o->mwait);\n")
# (name, anchor, replacement, runs: (case, env, must fail))
MUTATIONS = (
    ("the sleeper count zeroed when an object is reused", KEEP, "        memset(&o->owner, 0, sizeof *o - offsetof(Obj, owner));\n",
     (("reinit", {"HOS_EVENT_ATOMIC": "1"}, True),)),
    ("no wake for an event initialized set", "    if (signaled && (!atomic || __atomic_load_n(&e->mwait, __ATOMIC_SEQ_CST))) {",
     "    if (0 && atomic) {", (("reinit", {"HOS_EVENT_ATOMIC": "1"}, True), ("reinit", {}, True))),
    ("the packed table probed at stride 1", "Obj *o = __atomic_load_n(&t->slot[i * t->stride], __ATOMIC_ACQUIRE);",
     "Obj *o = __atomic_load_n(&t->slot[i], __ATOMIC_ACQUIRE);", (("table", {"HOS_OBJ_PACK": "1"}, True), ("table", {}, False))),
    ("the auto-clear take as a store", "return InterlockedCompareExchange((volatile LONG *)&e->signaled, 0, 1) == 1;",
     "return __atomic_store_n(&e->signaled, 0, __ATOMIC_SEQ_CST), 1;", (("ac", {"HOS_EVENT_ATOMIC": "1"}, True),)),
)

QUIET = {"HOS_SPIN_US": "0"}   # (no spin before a sleep: the sleeps, and the wakes, are what is tested)
ON = {"HOS_EVENT_ATOMIC": "1"}
RUNS = (
    ("reinit", ON, "1"), ("reinit", {}, "0"),
    ("ac", ON, "1"), ("ac", {}, "0"), ("ac", dict(ON, HOS_NO_OBJ_CACHE="1"), "1"),
    ("ac", dict(ON, HOS_SPIN_US=None), "1"), ("ac", dict(ON, HOS_OBJ_PACK="1", HOS_MW_WAKE="all"), "1"),
    ("ac", dict(ON, HOS_MW_TAKE="1"), "1"), ("ac", {"HOS_MW_TAKE": "1"}, "0"),
    ("mc", ON, "1"), ("mc", {}, "0"),
    ("table", {"HOS_OBJ_PACK": "1"}, "0"), ("table", {}, "0"),
)
SWITCHES = (   # (env, event_atomic, stride)
    ({}, 0, 1), ({"HOS_EVENT_ATOMIC": "0"}, 0, 1), ({"HOS_EVENT_ATOMIC": "1"}, 1, 1), ({"HOS_EVENT_ATOMIC": ""}, 0, 1),
    ({"HOS_OBJ_PACK": "0"}, 0, 1), ({"HOS_OBJ_PACK": "1"}, 0, 2), ({"HOS_OBJ_PACK": ""}, 0, 1), ({"HOS_OBJ_PACK": "00"}, 0, 2),
    ({"HOS_EVENT_ATOMIC": "1", "HOS_OBJ_PACK": "1"}, 1, 2),
)


def block(source, marker):
    start = source.index(marker)
    end = source.index("{", start) + 1
    depth = 1
    while depth:
        depth += (source[end] == "{") - (source[end] == "}")
        end += 1
    return source[start:end]


def fail(message):
    raise SystemExit("FAIL: " + message)


def replace_once(text, old, new, what):
    if text.count(old) != 1:
        fail("%s: its anchor is in the source %d times, not once: update the test (%r)" % (what, text.count(old), old[:70]))
    return text.replace(old, new, 1)


def source_rules(source):
    bad = []
    signal = block(source, "static void event_signal(Obj *e) {")
    a, b = (signal.find("__atomic_exchange_n(&e->signaled, 1, __ATOMIC_SEQ_CST)"),
            signal.find("__atomic_load_n(&e->mwait, __ATOMIC_SEQ_CST)"))
    if a < 0 or b < 0 or a > b:
        bad.append("event_signal: not the set, then the look for sleepers, both sequentially consistent")
    wait = block(source, "static int event_wait_atomic(")
    a, b = wait.find("__atomic_add_fetch(&e->mwait, 1, __ATOMIC_SEQ_CST)"), wait.find("while (!(got = event_take_atomic(e)))")
    if a < 0 or b < 0 or a > b:
        bad.append("event_wait_atomic: not counted in (sequentially consistent), then the look again")
    take = block(source, "static int event_take_atomic(Obj *e) {")
    if "__atomic_load_n(&e->signaled, __ATOMIC_SEQ_CST)" not in take:
        bad.append("event_take_atomic: its look is not sequentially consistent")
    any_ = block(source, "static uint64_t wait_any(")
    a, b = any_.find("(void)event_atomic();"), any_.find("AcquireSRWLockExclusive(&mw_lock);")
    if a < 0 or b < 0 or a > b:
        bad.append("wait_any: the switch not read before mw_lock (the scan's event_peek reads it as it stands)")
    insert = block(source, "static void insert_locked(Obj *o) {")
    if "free(" in insert:
        bad.append("insert_locked: a table freed (lock-free readers may still read it)")
    unlocked = block(source, "static Obj *find_unlocked(uint64_t key, int kind) {")
    if re.search(r"(?<!->)(?<!\.)\b(tstride|table|table_keys|cap)\b", re.sub(r"/\*.*?\*/", " ", unlocked, flags=re.S)):
        bad.append("find_unlocked: reads the table's globals, not the published table's own")
    docs = (ROOT / "docs/development.md").read_text(encoding="utf-8")
    for row in ("| `HOS_EVENT_ATOMIC=1` |", "| `HOS_OBJ_PACK=1` |"):
        if row not in docs:
            bad.append("docs/development.md: no row " + row)
    return bad


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cc", default="gcc")
    parser.add_argument("--source", type=Path, default=ROOT / "host/nn_os_sync.c")
    parser.add_argument("--seconds", type=float, default=1.5, help="the ac case's traffic")
    parser.add_argument("--no-mutations", action="store_true")
    args = parser.parse_args()
    source = args.source.read_text(encoding="utf-8")
    bad = source_rules(source)
    if bad:
        fail("; ".join(bad))
    probed = source
    for old, new in PROBES:
        probed = replace_once(probed, old, new, "a probe point")

    compiler = shutil.which(args.cc)
    if not compiler:
        raise SystemExit("C compiler not found: " + args.cc)
    env = {k: v for k, v in os.environ.items() if not k.startswith(("HOS_", "STRESS_"))}
    flags = 0
    if os.name == "nt":
        flags = subprocess.CREATE_NO_WINDOW | subprocess.BELOW_NORMAL_PRIORITY_CLASS
        for name in ("INCLUDE", "LIB", "LIBPATH"):
            env.pop(name, None)
        windows = Path(os.environ["SystemRoot"])
        env["PATH"] = os.pathsep.join(map(str, (Path(compiler).resolve().parent, windows / "System32", windows)))

    with tempfile.TemporaryDirectory(prefix="sync-stress-") as temporary:
        folder = Path(temporary)

        def build(name, text):
            inc = folder / name
            inc.mkdir()
            (inc / "hos.h").write_text(HOS_H, encoding="utf-8", newline="\n")
            (inc / "nn_os_sync.c").write_text(text, encoding="utf-8", newline="\n")
            exe = inc / ("sync_stress.exe" if os.name == "nt" else "sync_stress")
            command = [compiler, "-std=gnu11", "-O2", "-w", "-pthread", "-I", str(inc)]
            sources = [str(ROOT / "tests/sync_stress_test.c")]
            if os.name != "nt":
                command += ["-I", str(ROOT / "host/posix"), "-D_GNU_SOURCE"]
                sources.append(str(ROOT / "host/posix/win32_posix.c"))
            built = subprocess.run(command + sources + ["-o", str(exe)] + ([] if os.name == "nt" else ["-lpthread", "-lm", "-ldl"]),
                                   env=env, creationflags=flags, capture_output=True, text=True, timeout=300)
            if built.returncode:
                print(built.stdout + built.stderr)
                fail("the fixture did not build (%s)" % name)
            return exe

        def run(exe, case, extra, seconds=None):
            case_env = dict(env, **QUIET)
            for k, v in extra.items():
                if v is None:
                    case_env.pop(k, None)
                else:
                    case_env[k] = v
            argv = [str(exe), case] + ([str(seconds)] if seconds else [])
            try:
                done = subprocess.run(argv, env=case_env, creationflags=flags, capture_output=True, text=True, encoding="utf-8",
                                      errors="replace", timeout=180)
            except subprocess.TimeoutExpired:
                return 1, "no end in 180 s (the fixture's watchdog did not fire either)"
            return done.returncode, done.stdout + done.stderr

        def mode_of(out):
            m = re.search(r"^MODE event_atomic=(\d) stride=(\d+)$", out, re.M)
            return (int(m.group(1)), int(m.group(2))) if m else None

        exe = build("default", probed)
        problems = []
        for extra, atomic, stride in SWITCHES:
            rc, out = run(exe, "switch", extra)
            if rc or mode_of(out) != (atomic, stride):
                problems.append("switch %s: read as %s, not event_atomic=%d stride=%d" % (extra or "unset", mode_of(out), atomic, stride))
        print("switch: %d settings read as meant" % len(SWITCHES) if not problems else "switch: " + "; ".join(problems))
        for case, extra, atomic in RUNS:
            rc, out = run(exe, case, extra, args.seconds if case == "ac" else None)
            mode = mode_of(out)
            name = "%s %s" % (case, " ".join("%s=%s" % kv for kv in extra.items()) or "(defaults)")
            summary = [line for line in out.splitlines() if line.startswith(case + ":")]
            print("%s: %s" % (name, summary[-1] if summary else out.strip()[-300:]))
            if rc or "\nPASS" not in "\n" + out:
                problems.append(name + ": " + ("; ".join(l for l in out.splitlines() if l.startswith("FAIL")) or "exit %d" % rc))
            elif not mode or mode[0] != int(atomic):
                problems.append("%s: ran with event_atomic=%s, not %s" % (name, mode and mode[0], atomic))
        if problems:
            fail("\n  ".join([""] + problems))

        if not args.no_mutations:
            for i, (what, old, new, runs) in enumerate(MUTATIONS):
                exe = build("mutation%d" % i, replace_once(probed, old, new, "mutation '%s'" % what))
                for case, extra, must_fail in runs:
                    tries = 3 if case == "ac" else 1
                    caught = False
                    for _ in range(tries):
                        rc, out = run(exe, case, extra, 2.0 if case == "ac" else None)
                        caught = rc != 0 or "\nPASS" not in "\n" + out
                        if caught:
                            break
                    name = "%s, %s %s" % (what, case, " ".join("%s=%s" % kv for kv in extra.items()) or "(defaults)")
                    if must_fail and not caught:
                        fail("the stress missed " + name)
                    if not must_fail and caught:
                        fail("%s failed where it should not (%s)" % (name, "; ".join(l for l in out.splitlines() if l.startswith("FAIL"))))
                    print("mutation: %s: %s" % (name, "caught" if caught else "passes, as it should"))
    print("PASS: events signaled once are taken once and no sleeper sleeps through a signal, a re-initialization or a manual "
          "clear's broadcast, with HOS_EVENT_ATOMIC on and off (WaitAny leaving the signal set, and taking it); the object "
          "table grows under lock-free readers packed and not; "
          "the switches read as meant; each mutation caught")


if __name__ == "__main__":
    main()
