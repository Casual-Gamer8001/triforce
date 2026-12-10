/* (Triforce, 12-08) The sound stop queue's adder runs under the queue's own lock: the crash entering adult Lost Woods.

   A module of the sound manager keeps a queue of sounds to stop: the count of nodes queued (+0x128), the queue's room (+0x12c),
   the array of queued nodes (+0x130) and a list of free nodes (+0x138), under the module's nn::os mutex (+0x30). Its update
   (f_83330fc0 on the music manager's +0x2f8, through the manager's vt+0x38 f_83376460, from the sound job's module loop, on a
   worker thread or the main thread) locks the mutex, stops each queued sound (f_83331480), puts the nodes back on the free list
   and empties the queue; the module's other users (f_833315a0, f_83331770, f_83331f10) lock it too. The adder, f_833316a0 (a
   sound to stop, from an actor's teardown: f_83376f60 tail-calls it on the same manager's +0x2f8), takes a node off the free
   list, writes it and appends it with no lock at all. Run on another thread while the update walks the queue or rebuilds the
   free list, the update reads a node the adder has not written yet (null: an access violation at guest 0 with the update's
   return 0x83331040 on top of the guest backtrace, entering adult Lost Woods, on every vendor's cards and at a cap of 60), or
   the free list loses a node and the adder takes a null one (a write at guest 0 after 0x833316e8). A missing lock in the game's
   own code: the console's scheduler rarely runs the two at once, six host threads do.

   nx2/oot_patches.py patch_sound_stop_queue wraps f_833316a0 (the supported build's lift): its entry calls
   hos_oot_sound_stop_add with the game's body, which runs the whole adder (its immediate stop through f_83331480 included, as
   the update calls that under the lock too) with the module's mutex held, taken and given back as the game's LockMutex and
   UnlockMutex do (host/nn_os_sync.c hos_guest_mutex_lock: recursive for its thread, so an adder reached from inside the update
   cannot block itself). x0 is the module; a null one runs the adder alone, as the game would.

   An add whose lock found the mutex owned by another thread (the update, or another user of the queue, running at that moment)
   is the overlap the game's adder ran into unguarded: those are counted with the longest wait, and the log says so at the 1st,
   10th, 100th ... of them ("sound queue: ..."), from one snapshot of the counts, after the mutex is given back.

   HOS_SOUND_QUEUE_LOCK=0 (or off, no, false; read once): the adder runs with no lock, as the game shipped, and the log says so.
   tests/test_sound_queue_lock.py */
#include "hos.h"
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdlib.h>
#include <string.h>

#define SOUND_QUEUE_MUTEX 0x30   /* (the module's nn::os mutex, which the update and the module's other users hold) */

static int sound_queue_switch_off(const char *v) {   /* 0, off, no or false (any case, blanks around): off; unset or empty: on */
    if (!v) return 0;
    while (*v == ' ' || *v == '\t') v++;
    size_t n = strlen(v);
    while (n && (v[n - 1] == ' ' || v[n - 1] == '\t' || v[n - 1] == '\r' || v[n - 1] == '\n')) n--;
    if (n == 0 || n > 5) return 0;
    char low[6];
    for (size_t i = 0; i < n; i++) low[i] = (char)(v[i] >= 'A' && v[i] <= 'Z' ? v[i] + 32 : v[i]);
    low[n] = 0;
    return !strcmp(low, "0") || !strcmp(low, "off") || !strcmp(low, "no") || !strcmp(low, "false");
}

static int sound_queue_lock_on(void) {   /* HOS_SOUND_QUEUE_LOCK, read once */
    static int mode = -1;
    int m = __atomic_load_n(&mode, __ATOMIC_ACQUIRE);
    if (m < 0) {
        int want = sound_queue_switch_off(getenv("HOS_SOUND_QUEUE_LOCK")) ? 0 : 1, none = -1;
        if (__atomic_compare_exchange_n(&mode, &none, want, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE) && !want)
            hos_log("sound queue: HOS_SOUND_QUEUE_LOCK=0: the stop queue's adder runs with no lock, as shipped");
        m = __atomic_load_n(&mode, __ATOMIC_ACQUIRE);
    }
    return m == 1;
}

/* the locked adds so far, under stats_lock: the log line gives one snapshot of all three */
static SRWLOCK stats_lock = SRWLOCK_INIT;
static long long stats_adds, stats_waits, stats_longest_us;

static int power_of_ten(long long n) {   /* 1, 10, 100 ... */
    while (n >= 10 && n % 10 == 0) n /= 10;
    return n == 1;
}

void hos_oot_sound_stop_add(Ctx *c, A64Fn add) {
    const uint64_t module = c->x[0];
    if (!module || !sound_queue_lock_on()) {
        add(c);
        return;
    }
    const uint64_t mutex = module + SOUND_QUEUE_MUTEX;
    const int64_t t0 = hos_now_ns();
    const int waited = hos_guest_mutex_lock(c, mutex);
    const int64_t wait_ns = hos_now_ns() - t0;
    add(c);
    hos_guest_mutex_unlock(c, mutex);
    /* (counted and logged after the unlock: nothing of it inside the queue's critical section; the line is written from a
       snapshot, after the counters' own lock is given back) */
    long long adds, waits = 0, longest = 0;
    int log = 0;
    AcquireSRWLockExclusive(&stats_lock);
    adds = ++stats_adds;
    if (waited) {
        const long long us = wait_ns > 0 ? wait_ns / 1000 : 0;
        waits = ++stats_waits;
        if (us > stats_longest_us) stats_longest_us = us;
        longest = stats_longest_us;
        log = power_of_ten(waits);
    }
    ReleaseSRWLockExclusive(&stats_lock);
    if (log)
        hos_log("sound queue: the stop queue's adder found its lock owned by another thread %lld times in %lld adds, the "
                "longest wait %lld us (the queue's update or another user running then): it waited, where the game's own "
                "adder ran on (the Lost Woods crash)", waits, adds, longest);
}
