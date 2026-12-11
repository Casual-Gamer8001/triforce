/* Events and the object table of host/nn_os_sync.c on real threads (tests/test_sync_stress.py builds and runs this).

   The driver copies nn_os_sync.c beside a hos.h of its own (the stand-ins below fill it in) and this file includes the
   copy, so every function is the file's own: the events' two ways (HOS_EVENT_ATOMIC=1, and off: the default here), the
   object table packed or not (HOS_OBJ_PACK=1, off by default), multi-wait (WaitAny leaving an auto-clear event's signal set,
   as Horizon's, and HOS_MW_TAKE=1, which takes it). The driver adds probe points (stress_point) and makes the
   mutations it checks are caught. The guest's virtual cores are played by hos_cv_sleep: woken, a thread lets the lock go
   and yields now and then before it takes it back, as the real one waits for a core; a sleep now and then times out at
   once (a spurious wake). Windows' own SRW locks and condition variables; host/posix's futex ones on Linux.

   sync_stress_test <case> [seconds]: switch, reinit, ac, mc, table. Prints PASS or FAIL lines; exit 0 only when all pass;
   a hang is reported by the watchdog (exit 1) with the state it saw. */
#include <pthread.h>
#include <sched.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

/* (every wake of a condition variable counted: one woken, all woken) */
static volatile long wakes_one, wakes_all;
static void stress_wake1(CONDITION_VARIABLE *cv) { __atomic_add_fetch(&wakes_one, 1, __ATOMIC_RELAXED); WakeConditionVariable(cv); }
static void stress_wake_all(CONDITION_VARIABLE *cv) { __atomic_add_fetch(&wakes_all, 1, __ATOMIC_RELAXED); WakeAllConditionVariable(cv); }
#define WakeConditionVariable(cv) stress_wake1(cv)
#define WakeAllConditionVariable(cv) stress_wake_all(cv)

#include "nn_os_sync.c"

/* ---- stand-ins for the rest of the runtime ----------------------------------------------------------------------- */
struct HosThread { char name[24]; int serial; };
static _Thread_local HosThread *me;
static _Thread_local uint32_t rng_state;
static volatile long log_lines, log_atomic_on, log_atomic_off;
static pthread_mutex_t log_mu = PTHREAD_MUTEX_INITIALIZER;
volatile int hos_chain_on;
volatile LONG64 hos_present_count;

static uint32_t rnd(void) {
    if (!rng_state) rng_state = (uint32_t)(uintptr_t)&rng_state * 2654435761u | 1;
    rng_state ^= rng_state << 13, rng_state ^= rng_state >> 17, rng_state ^= rng_state << 5;
    return rng_state;
}
HosThread *hos_self(void) { return me; }
Ctx *hos_ctx(void) { return NULL; }
const char *hos_thread_name(HosThread *t) { return t ? t->name : "host"; }
int hos_thread_serial(HosThread *t) { return t ? t->serial : 0; }
/* ((Triforce, 12-06) the stall reports' and the mutex reports' calls (12-05): only hos_wait_note is reached here) */
uint64_t hos_thread_id(HosThread *t) { return t ? (uint64_t)t->serial : 0; }
unsigned long hos_thread_host_id(HosThread *t) { (void)t; return 0; }
uint64_t hos_thread_lr_now(HosThread *t) { (void)t; return 0; }
uint64_t hos_thread_fiber_now(HosThread *t) { (void)t; return 0; }
const void *hos_thread_sleep_cv(HosThread *t) { (void)t; return NULL; }
uint64_t hos_fiber_of_ctx(const Ctx *c) { (void)c; return 0; }
void hos_thread_snapshot(const char *why) { (void)why; }
void hos_wait_note(const char *what, uint64_t key) { (void)what, (void)key; }
void hos_thread_name_copy(HosThread *t, char *out, size_t cap) { snprintf(out, cap, "%s", hos_thread_name(t)); }
void hos_chain_note(int kind, uint64_t key, uint64_t lr) { (void)kind, (void)key, (void)lr; }
int hos_ft_on(void) { return 0; }
double hos_ft_ms(void) { return 0; }
int64_t hos_now_ns(void) {
#ifdef _WIN32
    static LARGE_INTEGER f;
    LARGE_INTEGER t;
    if (!f.QuadPart) QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t);
    return (int64_t)((double)t.QuadPart * 1e9 / (double)f.QuadPart);
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000000 + ts.tv_nsec;
#endif
}
static void ms_sleep(unsigned ms) {
#ifdef _WIN32
    Sleep(ms);
#else
    struct timespec ts = {ms / 1000, (long)(ms % 1000) * 1000000};
    nanosleep(&ts, NULL);
#endif
}
void hos_sleep_ns(int64_t ns) { if (ns > 0) ms_sleep((unsigned)((ns + 999999) / 1000000)); }
void hos_log(const char *fmt, ...) {
    char line[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    pthread_mutex_lock(&log_mu);
    printf("LOG: %s\n", line);
    fflush(stdout);
    pthread_mutex_unlock(&log_mu);
    __atomic_add_fetch(&log_lines, 1, __ATOMIC_RELAXED);
    if (strstr(line, "events set, taken and cleared without their lock")) __atomic_add_fetch(&log_atomic_on, 1, __ATOMIC_RELAXED);
    if (strstr(line, "events under their lock")) __atomic_add_fetch(&log_atomic_off, 1, __ATOMIC_RELAXED);
}
void hos_fatal(Ctx *c, const char *fmt, ...) {
    (void)c;
    va_list ap;
    va_start(ap, fmt);
    printf("FAIL: hos_fatal: ");
    vprintf(fmt, ap);
    va_end(ap);
    printf("\n");
    fflush(stdout);
    _Exit(3);
}

static int jitter_on = 1;
static void jitter(void) {
    if (!jitter_on) return;
    const uint32_t r = rnd();
    if ((r & 31) == 0) sched_yield();
    else if ((r & 7) == 0)
        for (volatile uint32_t i = 0, n = (r >> 8) & 1023; i < n; i++) {}
}
static volatile long points[8];
void stress_point(int p) { __atomic_add_fetch(&points[p], 1, __ATOMIC_RELAXED); jitter(); }
void hos_vcore_checkpoint(void) { if (me && (rnd() & 31) == 0) sched_yield(); }
int hos_vcore_asked(void) { return me && (rnd() & 7) == 0; }
static volatile long sleeps;
static int spurious_on = 1;
/* (the real one: woken, a guest thread waits for a virtual core with the lock let go, then takes it again; the time
   between is when a sleeper counted in is not asleep) */
int hos_cv_sleep(void *cv, void *lk, unsigned ms) {
    __atomic_add_fetch(&sleeps, 1, __ATOMIC_RELAXED);
    if (spurious_on && (rnd() & 63) == 0) ms = 0;
    const BOOL r = SleepConditionVariableSRW((PCONDITION_VARIABLE)cv, (PSRWLOCK)lk, ms, 0);
    if (me && (rnd() & 7) == 0) {
        ReleaseSRWLockExclusive((PSRWLOCK)lk);
        sched_yield();
        AcquireSRWLockExclusive((PSRWLOCK)lk);
    }
    return r;
}

/* ---- the harness ------------------------------------------------------------------------------------------------- */
static int failed;
static void fail(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    pthread_mutex_lock(&log_mu);
    printf("FAIL: ");
    vprintf(fmt, ap);
    printf("\n");
    fflush(stdout);
    pthread_mutex_unlock(&log_mu);
    va_end(ap);
    __atomic_store_n(&failed, 1, __ATOMIC_SEQ_CST);
}
static void stop_now(const char *fmt, ...) {   /* (a hang: the threads cannot be joined) */
    va_list ap;
    va_start(ap, fmt);
    printf("FAIL: ");
    vprintf(fmt, ap);
    printf("\n");
    fflush(stdout);
    va_end(ap);
    _Exit(1);
}
static void *watchdog(void *arg) {
    ms_sleep((unsigned)(uintptr_t)arg);
    stop_now("watchdog: the case did not end in %u ms", (unsigned)(uintptr_t)arg);
    return NULL;
}
static HosThread threads[64];
static void become(int i, const char *what) {
    snprintf(threads[i].name, sizeof threads[i].name, "%s %d", what, i);
    threads[i].serial = i & 1;
    me = &threads[i];
    rng_state = 0x9E3779B9u * (uint32_t)(i + 1) | 1;
}
static uint64_t key_of(int i) { return 0x1000000000ull + (uint64_t)i * 0x40; }   /* (heap-like guest addresses) */
static int atomic_mode(void) { return (int)__atomic_load_n(&event_atomic_on, __ATOMIC_RELAXED) == 1; }
static int wait_for(volatile long *v, long want, int ms) {   /* *v == want within ms */
    const int64_t end = hos_now_ns() + (int64_t)ms * 1000000;
    while (__atomic_load_n(v, __ATOMIC_SEQ_CST) != want)
        if (hos_now_ns() > end) return 0;
        else sched_yield();
    return 1;
}

/* switch: what the switches read as (the driver sets them) */
static void case_switch(void) {
    event_init(key_of(1), 0, 1);
    printf("MODE event_atomic=%d stride=%llu\n", atomic_mode(), (unsigned long long)tstride);
}

/* reinit: an event initialized again while a thread sleeps on it, then signaled (or initialized set): the sleeper wakes */
static volatile long ri_in, ri_out;
static uint64_t ri_key;
static void *ri_waiter(void *arg) {
    become(1, "waiter");
    (void)arg;
    __atomic_store_n(&ri_in, 1, __ATOMIC_SEQ_CST);
    event_wait(obj(ri_key, K_EVENT), 0, 0);
    __atomic_store_n(&ri_out, 1, __ATOMIC_SEQ_CST);
    return NULL;
}
static void case_reinit(int rounds) {
    spurious_on = 0;   /* (a spurious wake would let the sleeper find a lost signal by itself) */
    become(0, "main");
    for (int r = 0; r < rounds; r++) {
        const int set_by_init = r & 1, autoclear = (r >> 1) & 1;
        ri_key = key_of(100 + (r & 7));
        event_init(ri_key, 0, autoclear);
        Obj *e = obj(ri_key, K_EVENT);
        ri_in = ri_out = 0;
        pthread_t t;
        pthread_create(&t, NULL, ri_waiter, NULL);
        wait_for(&ri_in, 1, 2000);
        /* (asleep: counted in, then its lock free, which it holds from counting in to its sleep; the locked way counts
           nobody: a moment, then the lock) */
        if (atomic_mode()) {
            const int64_t end = hos_now_ns() + 2000000000;
            while (!__atomic_load_n(&e->mwait, __ATOMIC_SEQ_CST))
                if (hos_now_ns() > end) stop_now("reinit: the waiter never counted itself in");
                else sched_yield();
        } else {
            ms_sleep(2);
        }
        AcquireSRWLockExclusive(&e->lk);
        ReleaseSRWLockExclusive(&e->lk);
        event_init(ri_key, set_by_init, autoclear);   /* (initialized again: the same object, obj_lookup) */
        if (!set_by_init) event_signal(obj(ri_key, K_EVENT));
        if (!wait_for(&ri_out, 1, 2000))
            stop_now("reinit round %d (%s, %s): the sleeper slept through %s (mwait %d, signaled %d)", r,
                     autoclear ? "auto-clear" : "manual", atomic_mode() ? "atomic" : "locked",
                     set_by_init ? "an initialization as set" : "a signal after an initialization", e->mwait, e->signaled);
        pthread_join(t, NULL);
        if (e->mwait) fail("reinit round %d: mwait %d after the sleeper left", r, e->mwait);
    }
    printf("reinit: %d rounds, sleeps %ld\n", rounds, sleeps);
}

/* ac: auto-clear events, each signal taken exactly once. credit[e] 1: no signal out; a signaler takes the credit (1 -> 0)
   and signals; whoever takes the signal gives it back: a second take of one signal finds it 1 */
enum { AC_EVENTS = 8, AC_SIGNALERS = 4, AC_WAITERS = 8, AC_ANY = 2, AC_MW_EVENTS = 2 };
static volatile long credit[AC_EVENTS], signals[AC_EVENTS], takes[AC_EVENTS], inwait[AC_EVENTS], ac_stop;
static volatile long any_takes;
static const uint64_t AC_MW = 0x2000000000ull, AC_STOP_EVENT = 0x2000001000ull;
static void took(int e, const char *how) {
    if (__atomic_fetch_add(&credit[e], 1, __ATOMIC_SEQ_CST) != 0) fail("ac: event %d's signal taken twice (%s)", e, how);
    __atomic_add_fetch(&takes[e], 1, __ATOMIC_SEQ_CST);
}
static void signal_once(int e) {
    const uint32_t how = rnd() % 4;
    Ctx c = {{key_of(e)}};
    if (how == 0) event_signal(obj(key_of(e), K_EVENT));
    else if (how == 1) imp__ZN2nn2os11SignalEventEPNS0_9EventTypeE(&c);
    else if (how == 2) hos_event_signal(key_of(e));
    else hos_system_event_signal_held(key_of(e));
}
static void *ac_signaler(void *arg) {
    become((int)(intptr_t)arg, "signaler");
    while (!__atomic_load_n(&ac_stop, __ATOMIC_SEQ_CST)) {
        const int e = (int)(rnd() % AC_EVENTS);
        long one = 1;
        if (__atomic_compare_exchange_n(&credit[e], &one, 0, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) {
            if (__atomic_load_n(&obj(key_of(e), K_EVENT)->signaled, __ATOMIC_SEQ_CST))
                fail("ac: event %d set with no signal out", e);
            signal_once(e);
            __atomic_add_fetch(&signals[e], 1, __ATOMIC_SEQ_CST);
        } else {
            hos_vcore_checkpoint();
            jitter();
        }
    }
    return NULL;
}
static volatile long ac_waiters_in;
static void *ac_waiter(void *arg) {
    become((int)(intptr_t)arg, "waiter");
    while (!__atomic_load_n(&ac_stop, __ATOMIC_SEQ_CST)) {
        const int e = AC_MW_EVENTS + (int)(rnd() % (AC_EVENTS - AC_MW_EVENTS));
        const uint32_t how = rnd() % 8;
        __atomic_add_fetch(&inwait[e], 1, __ATOMIC_SEQ_CST);
        int got;
        if (how < 3) got = (event_wait(obj(key_of(e), K_EVENT), 0, 0), 1);   /* (untimed: the drain ends it) */
        else if (how < 6) got = event_wait(obj(key_of(e), K_EVENT), (int64_t)(1 + rnd() % 2000) * 1000, 0);
        else got = event_wait(obj(key_of(e), K_EVENT), 0, 1);
        if (got) took(e, how < 3 ? "wait" : how < 6 ? "timed wait" : "try wait");
        __atomic_sub_fetch(&inwait[e], 1, __ATOMIC_SEQ_CST);
    }
    __atomic_sub_fetch(&ac_waiters_in, 1, __ATOMIC_SEQ_CST);
    return NULL;
}
static void *ac_any(void *arg) {   /* (WaitAny over the first AC_MW_EVENTS events and a manual stop event) */
    become((int)(intptr_t)arg, "waitany");
    for (;;) {
        Ctx c = {{AC_MW, (uint64_t)(1 + rnd() % 3) * 1000000}};
        const uint64_t h = rnd() & 1 ? (imp__ZN2nn2os12TimedWaitAnyEPNS0_13MultiWaitTypeENS_8TimeSpanE(&c), c.x[0])
                                     : (imp__ZN2nn2os7WaitAnyEPNS0_13MultiWaitTypeE(&c), c.x[0]);
        if (h == AC_STOP_EVENT + 0x100) return NULL;
        /* ((Triforce, 12-06) WaitAny leaves an auto-clear event's signal set, as Horizon's, unless HOS_MW_TAKE=1: then the
           game's own TryWaitEvent after it takes it, if a waiter did not first) */
        const int takes_it = __atomic_load_n(&mw_take_on, __ATOMIC_RELAXED) == 1;
        for (int e = 0; e < AC_MW_EVENTS; e++)
            if (h == key_of(e) + 0x100000 && (takes_it || event_wait(obj(key_of(e), K_EVENT), 0, 1))) {
                took(e, takes_it ? "WaitAny" : "WaitAny, then a try wait");
                __atomic_add_fetch(&any_takes, 1, __ATOMIC_RELAXED);
            }
    }
}
static void case_ac(double seconds) {
    become(0, "main");
    Ctx c = {{AC_MW}};
    imp__ZN2nn2os19InitializeMultiWaitEPNS0_13MultiWaitTypeE(&c);
    for (int e = 0; e < AC_EVENTS; e++) {
        Ctx ce = {{key_of(e), 0, 1}};
        if (e & 1) imp__ZN2nn2os15InitializeEventEPNS0_9EventTypeEbNS0_14EventClearModeE(&ce);
        else imp__ZN2nn2os20InitializeLightEventEPNS0_14LightEventTypeEbNS0_14EventClearModeE(&ce);
        credit[e] = 1;
        if (e < AC_MW_EVENTS) {   /* (its holder, linked into the multi-wait) */
            Ctx ch = {{key_of(e) + 0x100000, key_of(e)}};
            imp__ZN2nn2os25InitializeMultiWaitHolderEPNS0_19MultiWaitHolderTypeEPNS0_9EventTypeE(&ch);
            Ctx cl = {{AC_MW, key_of(e) + 0x100000}};
            imp__ZN2nn2os19LinkMultiWaitHolderEPNS0_13MultiWaitTypeEPNS0_19MultiWaitHolderTypeE(&cl);
        }
    }
    event_init(AC_STOP_EVENT, 0, 0);
    Ctx ch = {{AC_STOP_EVENT + 0x100, AC_STOP_EVENT}};
    imp__ZN2nn2os25InitializeMultiWaitHolderEPNS0_19MultiWaitHolderTypeEPNS0_9EventTypeE(&ch);
    Ctx cl = {{AC_MW, AC_STOP_EVENT + 0x100}};
    imp__ZN2nn2os19LinkMultiWaitHolderEPNS0_13MultiWaitTypeEPNS0_19MultiWaitHolderTypeE(&cl);

    pthread_t t[AC_SIGNALERS + AC_WAITERS + AC_ANY];
    int n = 0;
    for (int i = 0; i < AC_SIGNALERS; i++) pthread_create(&t[n++], NULL, ac_signaler, (void *)(intptr_t)(1 + i));
    ac_waiters_in = AC_WAITERS;
    for (int i = 0; i < AC_WAITERS; i++) pthread_create(&t[n++], NULL, ac_waiter, (void *)(intptr_t)(10 + i));
    for (int i = 0; i < AC_ANY; i++) pthread_create(&t[n++], NULL, ac_any, (void *)(intptr_t)(30 + i));
    ms_sleep((unsigned)(seconds * 1000));
    __atomic_store_n(&ac_stop, 1, __ATOMIC_SEQ_CST);
    for (int i = 0; i < AC_SIGNALERS; i++) pthread_join(t[i], NULL);
    /* (the drain: a waiter still in an untimed wait gets single signals until every waiter has left, each taken within 2 s
       while one waits) */
    const int64_t end = hos_now_ns() + 10000000000LL;
    while (__atomic_load_n(&ac_waiters_in, __ATOMIC_SEQ_CST)) {
        if (hos_now_ns() > end) stop_now("ac: %ld waiters still in after 10 s of single signals", ac_waiters_in);
        for (int e = AC_MW_EVENTS; e < AC_EVENTS; e++) {
            long one = 1;
            if (!__atomic_load_n(&inwait[e], __ATOMIC_SEQ_CST) ||
                !__atomic_compare_exchange_n(&credit[e], &one, 0, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST))
                continue;
            signal_once(e);
            __atomic_add_fetch(&signals[e], 1, __ATOMIC_SEQ_CST);
            if (!wait_for(&credit[e], 1, 2000) && __atomic_load_n(&inwait[e], __ATOMIC_SEQ_CST))
                stop_now("ac: event %d: a waiter slept 2 s past a signal (mwait %d, signaled %d)", e,
                         obj(key_of(e), K_EVENT)->mwait, obj(key_of(e), K_EVENT)->signaled);
        }
        sched_yield();
    }
    for (int i = AC_SIGNALERS; i < AC_SIGNALERS + AC_WAITERS; i++) pthread_join(t[i], NULL);
    event_signal(obj(AC_STOP_EVENT, K_EVENT));
    for (int i = AC_SIGNALERS + AC_WAITERS; i < n; i++) pthread_join(t[i], NULL);
    /* (a signal a timed wait left behind: still set, taken here) */
    long all_signals = 0, all_takes = 0;
    for (int e = 0; e < AC_EVENTS; e++) {
        if (event_wait(obj(key_of(e), K_EVENT), 0, 1)) took(e, "the end's try wait");
        if (event_wait(obj(key_of(e), K_EVENT), 0, 1)) fail("ac: event %d set after its one signal was taken", e);
        if (signals[e] != takes[e]) fail("ac: event %d: %ld signals, %ld taken", e, signals[e], takes[e]);
        if (obj(key_of(e), K_EVENT)->mwait) fail("ac: event %d: mwait %d with nobody waiting", e, obj(key_of(e), K_EVENT)->mwait);
        all_signals += signals[e], all_takes += takes[e];
    }
    if (mw_waiting) fail("ac: mw_waiting %ld with no WaitAny", (long)mw_waiting);
    if (atomic_mode() && points[1]) fail("ac: %ld signals found their event set with no signal out", points[1]);
    printf("ac: %ld signals, %ld taken (%ld by WaitAny), sleeps %ld, wakes one %ld, all %ld, counted in %ld\n", all_signals,
           all_takes, any_takes, sleeps, wakes_one, wakes_all, points[2]);
    if (all_takes < 2000) fail("ac: only %ld signals taken: the case did not run", all_takes);
    if (sleeps < 200) fail("ac: only %ld sleeps: the sleep path did not run", sleeps);
    if (atomic_mode() && (points[2] < 200 || !wakes_one)) fail("ac: the counted sleep or its single wake did not run");
}

/* mc: a manual-clear event's signal wakes every waiter, every round */
enum { MC_WAITERS = 6 };
static volatile long mc_round, mc_in, mc_done[MC_WAITERS];
static int mc_rounds;
static void *mc_waiter(void *arg) {
    const int i = (int)(intptr_t)arg;
    become(40 + i, "mc waiter");
    for (int r = 1; r <= mc_rounds; r++) {
        while (__atomic_load_n(&mc_round, __ATOMIC_SEQ_CST) < r) sched_yield();
        __atomic_add_fetch(&mc_in, 1, __ATOMIC_SEQ_CST);
        if (rnd() & 1) event_wait(obj(key_of(200), K_EVENT), 0, 0);
        else while (!event_wait(obj(key_of(200), K_EVENT), (int64_t)(1 + rnd() % 3) * 1000000, 0)) {}
        __atomic_sub_fetch(&mc_in, 1, __ATOMIC_SEQ_CST);
        __atomic_store_n(&mc_done[i], r, __ATOMIC_SEQ_CST);
    }
    return NULL;
}
static void case_mc(int rounds) {
    become(0, "main");
    mc_rounds = rounds;
    event_init(key_of(200), 0, 0);
    pthread_t t[MC_WAITERS];
    for (int i = 0; i < MC_WAITERS; i++) pthread_create(&t[i], NULL, mc_waiter, (void *)(intptr_t)i);
    for (int r = 1; r <= rounds; r++) {
        event_clear(obj(key_of(200), K_EVENT));
        __atomic_store_n(&mc_round, r, __ATOMIC_SEQ_CST);
        if (!wait_for(&mc_in, MC_WAITERS, 2000)) stop_now("mc round %d: the waiters did not come in", r);
        if (rnd() & 1) ms_sleep(1);   /* (asleep, some of them) */
        if (rnd() & 1) event_signal(obj(key_of(200), K_EVENT));
        else hos_system_event_signal(key_of(200));
        for (int i = 0; i < MC_WAITERS; i++)
            if (!wait_for(&mc_done[i], r, 2000))
                stop_now("mc round %d: waiter %d slept 2 s past the signal (mwait %d, signaled %d)", r, i,
                         obj(key_of(200), K_EVENT)->mwait, obj(key_of(200), K_EVENT)->signaled);
        if (!event_wait(obj(key_of(200), K_EVENT), 0, 1)) fail("mc round %d: the manual-clear event not set after its signal", r);
    }
    for (int i = 0; i < MC_WAITERS; i++) pthread_join(t[i], NULL);
    printf("mc: %d rounds, sleeps %ld, wakes one %ld, all %ld\n", rounds, sleeps, wakes_one, wakes_all);
    if (obj(key_of(200), K_EVENT)->mwait) fail("mc: mwait %d with nobody waiting", obj(key_of(200), K_EVENT)->mwait);
}

/* table: objects made while the table grows; readers find each published one, lock-free and locked */
enum { TB_MAKERS = 2, TB_READERS = 4, TB_PER_MAKER = 70000 };
static uint64_t tb_keys[TB_MAKERS][TB_PER_MAKER];
static Obj *tb_objs[TB_MAKERS][TB_PER_MAKER];
static volatile long tb_count[TB_MAKERS], tb_stop, tb_reads, tb_tables;
static uint64_t tb_key(int m, int i) { return 0x3000000000ull + ((uint64_t)i * TB_MAKERS + (uint64_t)m) * 0x38; }
static void *tb_maker(void *arg) {
    const int m = (int)(intptr_t)arg;
    become(50 + m, "maker");
    for (int i = 0; i < TB_PER_MAKER; i++) {
        const uint64_t k = tb_key(m, i);
        const uint32_t kind = rnd() % 3;
        if (kind == 0) event_init(k, 0, 1);
        else if (kind == 1) sema_init(k, 0, 4);
        Obj *o = obj(k, kind == 0 ? K_EVENT : kind == 1 ? K_SEMA : K_MUTEX);
        tb_keys[m][i] = k;
        tb_objs[m][i] = o;
        __atomic_store_n(&tb_count[m], i + 1, __ATOMIC_RELEASE);
        if ((i & 255) == 0) {   /* (a volatile key initialized and finalized again: tombstones and their reuse) */
            const uint64_t v = 0x3800000000ull + (uint64_t)(rnd() % 64) * 0x80;
            event_init(v, 0, 0);
            drop(v);
        }
    }
    return NULL;
}
static void *tb_reader(void *arg) {
    become((int)(intptr_t)arg, "reader");
    const Table *last = NULL;
    while (!__atomic_load_n(&tb_stop, __ATOMIC_SEQ_CST)) {
        const int m = (int)(rnd() % TB_MAKERS);
        const long n = __atomic_load_n(&tb_count[m], __ATOMIC_ACQUIRE);
        if (!n) continue;
        const int i = (int)(rnd() % (uint32_t)n);
        Obj *want = tb_objs[m][i];
        const int kind = __atomic_load_n(&want->kind, __ATOMIC_ACQUIRE);
        Obj *got;
        switch (rnd() % 3) {
        case 0: got = find_unlocked(tb_keys[m][i], kind); break;
        case 1: got = obj_nockpt(tb_keys[m][i], kind); break;
        default: got = obj(tb_keys[m][i], kind); break;
        }
        if (got != want) fail("table: key %#llx (kind %d) found as %p, made as %p", (unsigned long long)tb_keys[m][i], kind,
                              (void *)got, (void *)want);
        const Table *now = __atomic_load_n(&live, __ATOMIC_ACQUIRE);
        if (now != last) last = now, __atomic_add_fetch(&tb_tables, 1, __ATOMIC_RELAXED);
        __atomic_add_fetch(&tb_reads, 1, __ATOMIC_RELAXED);
    }
    return NULL;
}
static void case_table(void) {
    become(0, "main");
    pthread_t mk[TB_MAKERS], rd[TB_READERS];
    for (int m = 0; m < TB_MAKERS; m++) pthread_create(&mk[m], NULL, tb_maker, (void *)(intptr_t)m);
    for (int r = 0; r < TB_READERS; r++) pthread_create(&rd[r], NULL, tb_reader, (void *)(intptr_t)(60 + r));
    for (int m = 0; m < TB_MAKERS; m++) pthread_join(mk[m], NULL);
    __atomic_store_n(&tb_stop, 1, __ATOMIC_SEQ_CST);
    for (int r = 0; r < TB_READERS; r++) pthread_join(rd[r], NULL);
    /* (the layout's own rules, on one thread) */
    uint64_t n = 0;
    for (uint64_t i = 0; i < cap; i++) {
        Obj *o = table[i * tstride];
        if (!o) continue;
        n++;
        if (table_keys[i * tstride] != o->key) fail("table: slot %llu's key %#llx beside an object of %#llx", (unsigned long long)i,
                                                    (unsigned long long)table_keys[i * tstride], (unsigned long long)o->key);
    }
    if (n != used) fail("table: %llu slots used, counted %llu", (unsigned long long)n, (unsigned long long)used);
    if (2 * used > cap) fail("table: %llu used of %llu", (unsigned long long)used, (unsigned long long)cap);
    if (!live || live->cap != cap || live->stride != tstride || live->slot != table || table_keys_of(live) != table_keys)
        fail("table: the published table is not the table");
    for (int m = 0; m < TB_MAKERS; m++)
        for (int i = 0; i < TB_PER_MAKER; i++) {
            Obj *o = tb_objs[m][i];
            if (find_locked(tb_keys[m][i]) != o || find_unlocked(tb_keys[m][i], o->kind) != o) {
                fail("table: key %#llx not found after the run", (unsigned long long)tb_keys[m][i]);
                m = TB_MAKERS;
                break;
            }
        }
    printf("table: stride %llu, cap %llu, used %llu, %ld reads, %ld tables seen\n", (unsigned long long)tstride,
           (unsigned long long)cap, (unsigned long long)used, tb_reads, tb_tables);
    if (tb_tables < 3 * TB_READERS)   /* (the driver's build starts the table at 64 slots: 13 growths to 2^19) */
        fail("table: the readers saw %ld tables: the table did not grow under them", tb_tables);
}

int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IOLBF, 0);
    if (argc < 2) return 2;
    const double seconds = argc > 2 ? atof(argv[2]) : 1.5;   /* (ac's traffic; the others' rounds are fixed) */
    pthread_t dog;
    pthread_create(&dog, NULL, watchdog, (void *)(uintptr_t)(unsigned)(seconds * 1000 + 60000));
    if (!strcmp(argv[1], "switch")) case_switch();
    else if (!strcmp(argv[1], "reinit")) case_reinit(200);
    else if (!strcmp(argv[1], "ac")) case_ac(seconds);
    else if (!strcmp(argv[1], "mc")) case_mc(300);
    else if (!strcmp(argv[1], "table")) case_table();
    else return 2;
    if (strcmp(argv[1], "switch")) {
        const long want_on = atomic_mode(), lines = want_on ? log_atomic_on : log_atomic_off;
        if (lines != 1) fail("the HOS_EVENT_ATOMIC line logged %ld times (once wanted)", lines);
        printf("MODE event_atomic=%d stride=%llu\n", atomic_mode(), (unsigned long long)tstride);
    }
    puts(failed ? "FAILED" : "PASS");
    fflush(stdout);
    _Exit(failed);
}
