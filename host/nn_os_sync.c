/* nn::os synchronization: mutexes, condition variables, events (light, normal, system, timer), semaphores,
   message queues, reader/writer locks, multi-wait.

   Every guest object is a host monitor (SRW lock + condition variable + state) found by the guest address of its
   nn::os struct; the guest struct itself is left alone. An object the game never initialized (nn::os has static
   initializers) is created on first use. Mutexes are always recursive: relocking a non-recursive nn::os mutex
   would be a game bug on hardware anyway. */
#include "hos.h"
#include <stdio.h>   /* ((Triforce, 12-05) snprintf: the mutex reports */
#include <stdlib.h>
#include <stddef.h>
#include <string.h>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

enum { K_MUTEX = 1, K_COND, K_EVENT, K_SEMA, K_QUEUE, K_RWLOCK, K_MULTIWAIT, K_HOLDER, K_TIMER };

typedef struct Obj {
    uint64_t key;
    int kind;
    SRWLOCK lk;
    CONDITION_VARIABLE cv;
    /* mutex / rwlock */
    HosThread *owner;
    int count, readers;
    int mwait;   /* mutex (and an event with HOS_EVENT_ATOMIC): threads asleep on it (or about to be): unlock wakes only then */
    /* ((Triforce, 12-05) mutex, for its 10 s report and the unlock-by-another-thread note: the guest lr of the lock that took
       it (count 0 -> 1) and of the last lock again by its holder, and the context that took it (a guest fiber's or the
       thread's own). Plain stores by the taker, read without a lock by a report) */
    uint64_t take_lr, relock_lr;
    const Ctx *take_ctx;
    /* event / timer */
    int signaled, autoclear;
    int64_t due_ns, period_ns;
    /* semaphore */
    int sem, sem_max;
    /* queue */
    uint64_t *q;
    int qcap, qhead, qlen;
    /* condvar */
    uint64_t gen;
    /* (EvilOOT) Horizon's handoff: mutex: condition variable waiters a signal has woken that the mutex is owed to;
       condvar: its waiters, those a signal has given the mutex to and not yet out, the mutex they wait with
       (cv_mixed: waiters with more than one: no handoff) */
    int reserved;
    int cv_waiting, cv_owed, cv_mixed;
    int cv_in;   /* ((Triforce, 11-24) the waiters in under cv->lk (cv_enter); cv_waiting counts them from before the lock) */
    struct Obj *cv_mutex, *cv_owed_mutex[8];
    /* multi-wait holder: its event; multi-wait: linked holders */
    uint64_t event;
    struct Obj **links;
    int nlinks, caplinks;
    struct Obj *mw;    /* holder -> the multi-wait it is linked to */
    int spin_misses, spin_waits;
    int64_t sig_ns;      /* (HOS_WAKE_LAT: when it was last signaled / sent to) */
    struct Obj *spare;   /* (on the spare list: see spares) */
} Obj;

static int wake_lat_on(void);   /* (HOS_WAKE_LAT, below) */

/* ---- the object table: open addressing on the guest address --------------------------------------------- */
static SRWLOCK table_lock = SRWLOCK_INIT;
static Obj **table;
static uint64_t *table_keys;   /* each slot's object's key, beside it: a probe compares keys without visiting objects */
static uint64_t cap, used;
/* TICK-062 A4/B7, HOS_OBJ_PACK=1 (off unless set): the slot pointer and its key side by side (stride 2: {Obj *, key} pairs,
   16 bytes) instead of the pointer array and then the key array (stride 1): a probe touches one cache line, not two, before
   the object itself. The same values at the same slot numbers, so every lookup answers as before. ((Triforce, 12-06, from the
   AMD fixes package) exactly 0, or empty, is off: until then any value turned it on, 0 too.
   The package's lab tour (RTX 5090, with HOS_EVENT_ATOMIC) put the two on at 221.8 fps against 220.6, 0.1% lows 89.6
   against 84.9: not the default here yet) */
static uint64_t tstride = 1;
typedef struct Table {   /* (stride 1: the slots, then the keys, cap of each; stride 2: cap pairs) */
    uint64_t cap, stride;
    Obj *slot[];
} Table;
static uint64_t *table_keys_of(const Table *t) {
    return t->stride == 2 ? (uint64_t *)(void *)t->slot + 1 : (uint64_t *)(void *)(t->slot + t->cap);
}
static Table *live;

static uint64_t slot_of(uint64_t key, uint64_t c) { return (key * 0x9E3779B97F4A7C15ULL >> 20) & (c - 1); }

static Obj *find_locked(uint64_t key) {
    if (!table) return NULL;
    for (uint64_t i = slot_of(key, cap);; i = (i + 1) & (cap - 1)) {
        if (!table[i * tstride]) return NULL;
        if (table_keys[i * tstride] == key && table[i * tstride]->kind) return table[i * tstride];
    }
}

/* An object finalized (or initialized again) is a tombstone (kind 0). The same address initialized again reuses it in
   place (obj): the game initializes and finalizes ~25 short-lived mutexes and events a frame, and a new object each
   time leaked 13 MB a minute in the browser build. A tombstone whose slot another address takes (or that a rehash
   drops) is freed 30 s later, unless it still links or is linked by a multi-wait (links, mw): freeing one still
   linked (after 10 s, 2026-10-16) hung most boots. */
static Obj **graves;
static int64_t *grave_times;
static size_t grave_head, grave_count, grave_cap;

/* Objects are not given back to the heap: a freed one goes to this list (under table_lock) and a new object takes it,
   so a pointer obj()'s per-thread caches hold always points to an object, which they check by its key and kind. (A
   global count of frees that invalidated every cache missed nearly always: the game's ~25 short-lived objects a frame
   are freed 30 s later, each its own invalidation.) */
static Obj *spares;

static void bury_locked(Obj *o) {
    static int keep = -1;
    if (keep < 0) keep = getenv("HOS_KEEP_DEAD_OBJECTS") != NULL;
    if (keep) return;
    const int64_t now = hos_now_ns();
    while (grave_count && now - grave_times[grave_head] > 30000000000LL) {
        Obj *d = graves[grave_head];
        grave_head = (grave_head + 1) % grave_cap;
        grave_count--;
        if (!d->kind && !d->mw && !d->nlinks) {
            free(d->q);
            free(d->links);
            d->q = NULL;
            d->links = NULL;
            d->spare = spares;
            spares = d;
        }
    }
    if (grave_count == grave_cap) {
        const size_t ncap = grave_cap ? grave_cap * 2 : 1024;
        Obj **ng = (Obj **)malloc(ncap * sizeof *ng);
        int64_t *nt = (int64_t *)malloc(ncap * sizeof *nt);
        if (!ng || !nt) {
            free(ng);
            free(nt);
            return;
        }
        for (size_t i = 0; i < grave_count; i++) {
            ng[i] = graves[(grave_head + i) % grave_cap];
            nt[i] = grave_times[(grave_head + i) % grave_cap];
        }
        free(graves);
        free(grave_times);
        graves = ng;
        grave_times = nt;
        grave_cap = ncap;
        grave_head = 0;
    }
    graves[(grave_head + grave_count) % grave_cap] = o;
    grave_times[(grave_head + grave_count) % grave_cap] = now;
    grave_count++;
}

/* the tombstone of this address, if it still has its slot */
static Obj *find_dead_locked(uint64_t key) {
    if (!table) return NULL;
    for (uint64_t i = slot_of(key, cap);; i = (i + 1) & (cap - 1)) {
        if (!table[i * tstride]) return NULL;
        if (table_keys[i * tstride] == key && !table[i * tstride]->kind) return table[i * tstride];
    }
}

/* ((Triforce) HOS_SYNC_TABLE_COMPACT: on unless set to 0) Half the slots used, live objects and tombstones alike, with under a
   quarter of them live: the table is rehashed where it is, at its size. An object made and finalized at a new address
   leaves a tombstone, and doubling at every half-full table (=0, as before) grew it without end for objects made and
   finalized at ever-new addresses: the table, and the old tables kept for find_unlocked's readers. In place, a lookup
   without the lock reads a slot emptied or refilled meanwhile: an object is never freed (bury_locked keeps it for reuse)
   and find_unlocked checks its key and kind, so it either finds its object or misses, and the locked lookup answers a
   miss. (Under table_lock) */
static uint64_t table_grown, table_compacted;
static int compact_on(void) {
    static int on = -1;
    if (on < 0) on = !getenv("HOS_SYNC_TABLE_COMPACT") || atoi(getenv("HOS_SYNC_TABLE_COMPACT")) != 0;
    return on;
}
static int compact_locked(void) {   /* 1: the tombstones buried and the live objects put back, the size kept */
    uint64_t live_n = 0;
    for (uint64_t i = 0; i < cap; i++) live_n += table[i * tstride] && table[i * tstride]->kind;
    if (live_n * 4 >= cap) return 0;
    Obj **keep = (Obj **)malloc((live_n ? live_n : 1) * sizeof *keep);
    if (!keep) return 0;
    uint64_t n = 0;
    for (uint64_t i = 0; i < cap; i++) {
        Obj *t = table[i * tstride];
        if (!t) continue;
        if (t->kind && n < live_n) keep[n++] = t;
        else if (!t->kind) bury_locked(t);
        __atomic_store_n(&table[i * tstride], (Obj *)NULL, __ATOMIC_RELEASE);
    }
    for (uint64_t k = 0; k < n; k++) {
        uint64_t i = slot_of(keep[k]->key, cap);
        while (table[i * tstride]) i = (i + 1) & (cap - 1);
        __atomic_store_n(&table_keys[i * tstride], keep[k]->key, __ATOMIC_RELAXED);   /* (before the object: see find_unlocked) */
        __atomic_store_n(&table[i * tstride], keep[k], __ATOMIC_RELEASE);
    }
    free(keep);
    used = n;
    const uint64_t times = ++table_compacted;
    if (times <= 4 || times % 64 == 0)   /* (a long session's log shows whether the path is taken, and how often) */
        hos_log("sync: the objects' table compacted at %llu slots, %llu objects live (%llu compactions, %llu growths so far)",
                (unsigned long long)cap, (unsigned long long)n, (unsigned long long)times, (unsigned long long)table_grown);
    return 1;
}

static void insert_locked(Obj *o) {
    if (table && used * 2 >= cap && compact_on()) compact_locked();
    if (!table || used * 2 >= cap) {
        uint64_t ncap = cap ? cap * 2 : 1 << 16;
        if (!cap) {
            const char *e = getenv("HOS_OBJ_PACK");
            /* ((Triforce, 12-06) exactly 0, or empty: off, as unset. No call here: insert_locked is reached from WaitAny's
               scan under mw_lock (tests/test_multiwait_wake.py allows no atoi) */
            tstride = e && e[0] && !(e[0] == '0' && !e[1]) ? 2 : 1;
        }
        const uint64_t ns = tstride;
        Table *t = (Table *)calloc(1, sizeof(Table) + ncap * (sizeof(Obj *) + sizeof(uint64_t)));
        Obj **nt = t->slot;
        t->cap = ncap;
        t->stride = ns;
        uint64_t *nk = table_keys_of(t);
        for (uint64_t i = 0; i < cap; i++)
            if (table[i * tstride] && table[i * tstride]->kind) {
                uint64_t j = slot_of(table[i * tstride]->key, ncap);
                while (nt[j * ns]) j = (j + 1) & (ncap - 1);
                nt[j * ns] = table[i * tstride];
                nk[j * ns] = table[i * tstride]->key;
            } else if (table[i * tstride]) {
                bury_locked(table[i * tstride]);
            }
        table = nt;
        table_keys = nk;
        cap = ncap;
        used = 0;
        for (uint64_t i = 0; i < cap; i++) used += table[i * tstride] != NULL;
        table_grown++;
        __atomic_store_n(&live, t, __ATOMIC_RELEASE);
    }
    uint64_t i = slot_of(o->key, cap);
    while (table[i * tstride] && table[i * tstride]->kind) i = (i + 1) & (cap - 1);
    if (!table[i * tstride]) used++;
    else bury_locked(table[i * tstride]);   /* (a tombstone of another address) */
    __atomic_store_n(&table_keys[i * tstride], o->key, __ATOMIC_RELAXED);   /* (before the object: see find_unlocked) */
    __atomic_store_n(&table[i * tstride], o, __ATOMIC_RELEASE);
}

static Obj *find_unlocked(uint64_t key, int kind) {
    const Table *t = __atomic_load_n(&live, __ATOMIC_ACQUIRE);
    if (!t) return NULL;
    const uint64_t *keys = table_keys_of(t);
    for (uint64_t i = slot_of(key, t->cap), n = 0; n < t->cap; i = (i + 1) & (t->cap - 1), n++) {
        Obj *o = __atomic_load_n(&t->slot[i * t->stride], __ATOMIC_ACQUIRE);
        if (!o) return NULL;
        /* (the key beside the slot first; a slot changing meanwhile gives a miss, and the locked lookup answers) */
        if (__atomic_load_n(&keys[i * t->stride], __ATOMIC_RELAXED) == key && o->key == key &&
            __atomic_load_n(&o->kind, __ATOMIC_ACQUIRE) == kind)
            return o;
    }
    return NULL;
}

static Obj *obj_lookup(uint64_t key, int kind);
/* Every nn::os call looks its object up by the guest address (~1.6% of the game threads' time at the castle: a probe
   of the shared table and a cache miss on a scattered object). Game threads use a few objects over and over: a small
   direct-mapped cache per thread answers those. An entry holds while its object is still that address's and of the
   kind asked for (objects are reused, never freed: spares). HOS_NO_OBJ_CACHE=1: off.

   (Triforce) The direct-mapped cache still missed at every step of a walk over many objects at a fixed stride: the game's
   record pass under the graphics front end (f_80364080) locks and unlocks some 4,000 per-slot mutexes 0x80 apart, and the
   multiply-shift index folds such keys onto few entries (3,541 of 4,000 missed a pass with 4,096 entries). So by default
   the cache is 16,384 entries, four ways to a 64-byte set, the set picked by murmur3's finalizer, the oldest way replaced
   (a stale way of the same key in place); a hit is checked by key and kind as before. The table is allocated at a
   thread's first lookup (256 KB, kept for the thread's life); without memory, the shared table answers. Each thread counts
   its lookups and misses; after 65,536 lookups a miss asks obj (never obj_nockpt, which runs under host locks) to add them
   up, and every 10 s the log says "sync: object cache". HOS_OBJ_CACHE=<n>: n entries (256 to 65,536, a power of two);
   0: the direct-mapped 4,096 entries, as before. */
typedef struct { uint64_t key; Obj *o; } ObjWay;
enum { OBJ_CACHE_WAYS = 4, OBJ_CACHE_DEFAULT = 16384, OBJ_CACHE_DUE = 65536 };
static _Thread_local uint32_t obj_cache_lookups, obj_cache_missed;
static _Thread_local int obj_cache_due;
/* HOS_OBJ_CACHE: unset, empty or not a number 16,384; 0 the direct-mapped cache; else 256 to 65,536, down to a power of two */
static int obj_cache_entries(void) {
    static int n = -1;
    if (n < 0) {
        const char *e = getenv("HOS_OBJ_CACHE");
        long v = -1;
        if (e && *e) {
            v = 0;
            for (const char *p = e; *p; p++) {
                if (*p < '0' || *p > '9') { v = -1; break; }
                if (v < 1000000) v = v * 10 + (*p - '0');
            }
        }
        int r = OBJ_CACHE_DEFAULT;
        if (v == 0) r = 0;
        else if (v > 0) {
            if (v > 65536) v = 65536;
            r = 256;
            while ((long)r * 2 <= v) r *= 2;
        }
        n = r;
    }
    return n;
}
/* The four-way cache (above); entries: obj_cache_entries's, not 0 */
static Obj *obj_lookup_cached(uint64_t key, int kind, int entries) {
    static _Thread_local ObjWay *ways;
    static _Thread_local int no_memory;
    if (!ways) {
        if (no_memory) return obj_lookup(key, kind);
        char *raw = (char *)calloc((size_t)entries + OBJ_CACHE_WAYS, sizeof(ObjWay));   /* (one set more: aligned to 64 bytes) */
        if (!raw) {
            no_memory = 1;
            return obj_lookup(key, kind);
        }
        ways = (ObjWay *)(((uintptr_t)raw + 63) & ~(uintptr_t)63);
    }
    uint64_t h = key;   /* (murmur3's 64-bit finalizer) */
    h ^= h >> 33;
    h *= 0xff51afd7ed558ccdULL;
    h ^= h >> 33;
    h *= 0xc4ceb9fe1a85ec53ULL;
    h ^= h >> 33;
    ObjWay *set = ways + (h & (uint64_t)(entries / OBJ_CACHE_WAYS - 1)) * OBJ_CACHE_WAYS;
    obj_cache_lookups++;
    for (int w = 0; w < OBJ_CACHE_WAYS; w++) {
        Obj *o = set[w].o;
        if (set[w].key == key && o && __atomic_load_n(&o->key, __ATOMIC_RELAXED) == key &&
            __atomic_load_n(&o->kind, __ATOMIC_ACQUIRE) == kind)
            return o;
    }
    obj_cache_missed++;
    if (obj_cache_lookups >= OBJ_CACHE_DUE) obj_cache_due = 1;
    Obj *o = obj_lookup(key, kind);
    int w = 0;
    while (w < OBJ_CACHE_WAYS && set[w].key != key) w++;
    if (w == OBJ_CACHE_WAYS) {   /* (the oldest way, the last, goes; the newest is the first) */
        memmove(set + 1, set, (OBJ_CACHE_WAYS - 1) * sizeof *set);
        w = 0;
    }
    set[w].key = key, set[w].o = o;
    return o;
}
/* (obj, outside every host lock) this thread's counts into the process's; every 10 s the log line */
static void obj_cache_flush(void) {
    static uint64_t lookups, missed;
    static int64_t said;
    obj_cache_due = 0;
    __atomic_fetch_add(&lookups, obj_cache_lookups, __ATOMIC_RELAXED);
    __atomic_fetch_add(&missed, obj_cache_missed, __ATOMIC_RELAXED);
    obj_cache_lookups = obj_cache_missed = 0;
    const int64_t now = hos_now_ns();
    int64_t was = __atomic_load_n(&said, __ATOMIC_RELAXED);
    if (!was) {
        __atomic_compare_exchange_n(&said, &was, now, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED);
        return;
    }
    if (now - was < 10000000000LL || !__atomic_compare_exchange_n(&said, &was, now, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED))
        return;
    const uint64_t l = __atomic_exchange_n(&lookups, 0, __ATOMIC_RELAXED), m = __atomic_exchange_n(&missed, 0, __ATOMIC_RELAXED);
    hos_log("sync: object cache (%d entries, %d ways a set; HOS_OBJ_CACHE): %llu lookups, %llu missed (%.2f %%) in %.0f s",
            obj_cache_entries(), OBJ_CACHE_WAYS, (unsigned long long)l, (unsigned long long)m, l ? 100.0 * m / l : 0.0,
            (now - was) / 1e9);
}
static Obj *obj_nockpt(uint64_t key, int kind);
static Obj *obj(uint64_t key, int kind) {
    hos_vcore_checkpoint();   /* (virtual cores: every nn::os call, where a better waiter takes the core) */
    if (obj_cache_due) obj_cache_flush();
    return obj_nockpt(key, kind);
}
/* obj without the checkpoint, for lookups under a host lock: a checkpoint there can give the core up and wait for one
   while the lock is held, and a thread that holds a core can then block on that lock (wait_any's scan under mw_lock vs
   poke_multiwait: a stall until the 250 ms vcore escape) */
static Obj *obj_nockpt(uint64_t key, int kind) {
    /* (hookshot: 128 still missed: obj_lookup was the busiest leaf in dense Kokiri, 3.2% of all samples, 4.3% of the instants when one
       thread alone ran; each actor has its own mutexes) */
    static _Thread_local struct { uint64_t key; Obj *o; } cache[4096];   /* ((Triforce, 11-21) 4096, was 1024: obj_lookup still 1.9% of the game threads */
    static int off = -1;
    if (off < 0) off = getenv("HOS_NO_OBJ_CACHE") != NULL;
    if (!off) {
        const int entries = obj_cache_entries();
        if (entries) return obj_lookup_cached(key, kind, entries);
        const unsigned i = (unsigned)((key * 0x9E3779B97F4A7C15ULL) >> 52);   /* (12 bits: 4096 entries) */
        Obj *o = cache[i].o;
        if (cache[i].key == key && o && __atomic_load_n(&o->key, __ATOMIC_RELAXED) == key &&
            __atomic_load_n(&o->kind, __ATOMIC_ACQUIRE) == kind)
            return o;
        o = obj_lookup(key, kind);
        cache[i].key = key, cache[i].o = o;
        return o;
    }
    return obj_lookup(key, kind);
}

static Obj *obj_lookup(uint64_t key, int kind) {
    static int locked_reads = -1;
    if (locked_reads < 0) locked_reads = getenv("HOS_SYNC_TABLE_LOCK") != NULL;
    Obj *o;
    if (!locked_reads) {
        if ((o = find_unlocked(key, kind))) return o;
    } else {
        AcquireSRWLockShared(&table_lock);
        o = find_locked(key);
        ReleaseSRWLockShared(&table_lock);
        if (o && o->kind == kind) return o;
    }
    AcquireSRWLockExclusive(&table_lock);
    o = find_locked(key);
    if (o && o->kind != kind) { __atomic_store_n(&o->kind, 0, __ATOMIC_RELEASE); o = NULL; }   /* memory reused for another kind of object */
    if (!o && (o = find_dead_locked(key))) {
        /* the same address initialized again (an object on a stack, every frame): its own tombstone, as new (the
           lock and condition variable stay as they are: nothing holds them now). ((Triforce, 12-04) All but mwait: a
           thread still asleep on it (a game that initializes an event again while one waits) counts itself out on its
           way out; zeroed, the next signal or unlock read no sleeper and woke none, and the sleeper slept for good) */
        free(o->q);
        free(o->links);
        memset(&o->owner, 0, offsetof(Obj, mwait) - offsetof(Obj, owner));
        memset((char *)o + offsetof(Obj, mwait) + sizeof o->mwait, 0, sizeof *o - offsetof(Obj, mwait) - sizeof o->mwait);
        __atomic_store_n(&o->kind, kind, __ATOMIC_RELEASE);
    }
    if (!o) {
        if ((o = spares)) {   /* (its old address's caches see the new key: see spares) */
            spares = o->spare;
            memset(&o->owner, 0, sizeof *o - offsetof(Obj, owner));
            __atomic_store_n(&o->kind, 0, __ATOMIC_RELAXED);
        } else {
            o = (Obj *)calloc(1, sizeof *o);
        }
        InitializeSRWLock(&o->lk);
        InitializeConditionVariable(&o->cv);
        __atomic_store_n(&o->key, key, __ATOMIC_RELAXED);
        __atomic_store_n(&o->kind, kind, __ATOMIC_RELEASE);
        insert_locked(o);
    }
    ReleaseSRWLockExclusive(&table_lock);
    return o;
}

static Obj *fresh(uint64_t key, int kind) {
    AcquireSRWLockExclusive(&table_lock);
    Obj *o = find_locked(key);
    if (o) __atomic_store_n(&o->kind, 0, __ATOMIC_RELEASE);   /* re-initialized: forget the old one */
    ReleaseSRWLockExclusive(&table_lock);
    return obj(key, kind);
}

static void drop(uint64_t key) {
    AcquireSRWLockExclusive(&table_lock);
    Obj *o = find_locked(key);
    if (o) __atomic_store_n(&o->kind, 0, __ATOMIC_RELEASE);   /* tombstone (see bury_locked) */
    ReleaseSRWLockExclusive(&table_lock);
}

/* ((Triforce, 12-05) A sleep on an object's condition variable (o->lk held), with what the thread waits on noted for the stall
   reports (hos_wait_note, hos_thread_snapshot): the object's kind and guest address. A black screen at the start (v0.9.2)
   left no line that named what the loading threads waited on */
static const char *const kind_names[] = {"an object", "a mutex", "a condition variable", "an event", "a semaphore",
                                         "a message queue", "a reader/writer lock", "a multi-wait", "a multi-wait holder",
                                         "a timer event"};
static int obj_sleep(Obj *o, unsigned ms) {
    const int k = o->kind;
    hos_wait_note(kind_names[k > 0 && k <= K_TIMER ? k : 0], o->key);
    const int r = hos_cv_sleep(&o->cv, &o->lk, ms);
    hos_wait_note(NULL, 0);
    return r;
}
/* Wait on o->cv until `deadline` (ns, 0 = forever). Returns 0 on timeout. */
static int wait_until(Obj *o, int64_t deadline) {
    if (!deadline) return obj_sleep(o, INFINITE), 1;
    int64_t left = deadline - hos_now_ns();
    if (left <= 0) return 0;
    const uint64_t ms = ((uint64_t)left + 999999) / 1000000;   /* ((Triforce) a timeout past 49 days: not INFINITE, not cut short */
    obj_sleep(o, ms >= INFINITE ? INFINITE - 1 : (DWORD)ms);
    return 1;
}

/* ---- multi-wait wake-ups: any event change pokes waiting WaitAny calls --------------------------------- */
static SRWLOCK mw_lock = SRWLOCK_INIT;
static CONDITION_VARIABLE mw_cv = CONDITION_VARIABLE_INIT;
static volatile LONG mw_waiting;
const void *hos_sync_waitany_cv(void) { return &mw_cv; }   /* ((Triforce, 12-05) for hos_thread_snapshot */
/* The guest addresses linked holders watch (events, timers, semaphores, queues), each with how many holders watch it.
   Kept by address under mw_lock, not on the Obj: objects are re-initialized and their memory reused by address (fresh,
   the tombstone path in obj_lookup) while holders still link them, and Link/Unlink never look the target up. */
typedef struct { uint64_t key; int n; } MwWatched;
static MwWatched *mw_watched;
static int mw_nwatched, mw_capwatched;
static int mw_watch_incomplete;   /* failed registration: keep old global wakes for this process */
static int mw_watched_at_locked(uint64_t key) {
    for (int i = 0; i < mw_nwatched; i++)
        if (mw_watched[i].key == key) return i;
    return -1;
}
/* ((Triforce) HOS_EVENT_ATOMIC=1, off unless set: an event's state is one atomic word, set, taken and cleared without its
   lock, and a signal wakes only sleepers counted in (mwait), one where one sleeps; a change pokes the multi-waits only when
   the object's bucket of the watched keys below is not empty, without taking mw_lock. Measured elsewhere as part of a
   series for the Market's frame stalls: workers waited on the event's lock and a virtual core behind every signal; on the
   AMD fixes package's lab tour (NVIDIA, with HOS_OBJ_PACK, 12-04) +0.5% average fps, 0.1% lows 84.9 -> 89.6. Read once;
   ((Triforce, 12-06) the line at the first event says which, once) */
static volatile LONG event_atomic_on = -1;   /* (-1 until read: event_atomic; WaitAny's scan reads it as it stands, event_peek) */
static int event_atomic(void) {
    LONG v = __atomic_load_n(&event_atomic_on, __ATOMIC_RELAXED);
    if (v < 0) {
        const char *e = getenv("HOS_EVENT_ATOMIC");
        v = e && *e && atoi(e) != 0;
        LONG unread = -1;   /* (two threads at once: the same answer, one line) */
        if (__atomic_compare_exchange_n(&event_atomic_on, &unread, v, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED))
            hos_log(v ? "sync: events set, taken and cleared without their lock (HOS_EVENT_ATOMIC=1)"
                      : "sync: events under their lock (HOS_EVENT_ATOMIC=1: without it)");
    }
    return (int)v;
}
/* (HOS_EVENT_ATOMIC) a key's watchers counted by bucket, for poke_multiwait's look without mw_lock: 0 in its bucket, no
   multi-wait links it. Written under mw_lock, once a key is first watched and once it is no longer */
static unsigned mw_watch_buckets[256];
static unsigned mw_watch_bucket(uint64_t key) { return (unsigned)((key * 0x9E3779B97F4A7C15ULL) >> 56); }
static void mw_watch_add_locked(uint64_t key) {
    const int i = mw_watched_at_locked(key);
    if (i >= 0) { mw_watched[i].n++; return; }
    if (mw_nwatched == mw_capwatched) {
        MwWatched *w = (MwWatched *)realloc(mw_watched, (mw_capwatched ? mw_capwatched * 2 : 16) * sizeof *w);
        if (!w) { __atomic_store_n(&mw_watch_incomplete, 1, __ATOMIC_SEQ_CST); return; }
        mw_watched = w;
        mw_capwatched = mw_capwatched ? mw_capwatched * 2 : 16;
    }
    mw_watched[mw_nwatched].key = key, mw_watched[mw_nwatched].n = 1;
    mw_nwatched++;
    __atomic_add_fetch(&mw_watch_buckets[mw_watch_bucket(key)], 1, __ATOMIC_SEQ_CST);
}
static void mw_watch_remove_locked(uint64_t key) {
    const int i = mw_watched_at_locked(key);
    if (i >= 0 && --mw_watched[i].n <= 0) {
        mw_watched[i] = mw_watched[--mw_nwatched];
        __atomic_sub_fetch(&mw_watch_buckets[mw_watch_bucket(key)], 1, __ATOMIC_SEQ_CST);
    }
}
/* o: the object that changed. Only an object some holder links into a multi-wait can make a WaitAny ready, so the
   others no longer wake every WaitAny: each event, semaphore or queue change anywhere woke them all, and OoT's three
   nn.npln threads (offline: their own events never set) woke ~8,500 times a second each to sleep again, 57% of the game's
   context switches. The check is under mw_lock, as Link and WaitAny's scan are: a link before it is seen here, one after
   it is followed by a scan that sees the stored state. HOS_MW_WAKE=all: every change, as before */
static void poke_multiwait(Obj *o) {
    static int all = -1;
    if (all < 0) all = getenv("HOS_MW_WAKE") && !strcmp(getenv("HOS_MW_WAKE"), "all");
    if (!__atomic_load_n(&mw_waiting, __ATOMIC_SEQ_CST)) return;
    if (!all && o && event_atomic() && !__atomic_load_n(&mw_watch_incomplete, __ATOMIC_SEQ_CST) &&
        !__atomic_load_n(&mw_watch_buckets[mw_watch_bucket(o->key)], __ATOMIC_SEQ_CST))
        return;   /* (HOS_EVENT_ATOMIC: no multi-wait links a key of its bucket) */
    AcquireSRWLockExclusive(&mw_lock);
    const int wake = all || mw_watch_incomplete || !o || mw_watched_at_locked(o->key) >= 0;
    ReleaseSRWLockExclusive(&mw_lock);
    if (wake) WakeAllConditionVariable(&mw_cv);
}

#if (defined(__x86_64__) || defined(_M_X64)) && !defined(__EMSCRIPTEN__)
#include <emmintrin.h>
static int64_t spin_ns(void) {
    static int64_t ns = -1;
    if (ns < 0) {
        const char *e = getenv("HOS_SPIN_US");
        ns = (e ? atoll(e) : 40) * 1000;   /* ((Triforce, 11-21) 40 us, was 20: a spin now gives its core to a waiter that asks
                                              (hos_vcore_asked), so a longer one blocks nobody. Lab A/B 79.7 -> 80.4, every round) */
    }
    /* ((Triforce) HOS_SPIN_OTHER_US=<us>, off unless set: the threads the frame does not wait on (hos_thread_serial: not the
       game thread nor the presentation thread) spin that long at most, the frame's serial threads HOS_SPIN_US. A sleeper runs
       again ~7-8 us after its signal, so a much longer spin mostly burns its thread's time: elsewhere 5 us for the job workers
       and the actor executors cut the process's CPU a frame 3.3 % at the same fps (16 threads), and cost 1.6 % fps with 6.
       Off here: the 40 us above was measured with the core given up during the spin) */
    static int64_t other = -2;
    if (other == -2) {
        const char *o = getenv("HOS_SPIN_OTHER_US");
        other = o && *o ? atoll(o) * 1000 : -1;
        if (other > ns) other = ns;
    }
    if (other >= 0) {
        HosThread *self = hos_self();
        if (!self || !hos_thread_serial(self)) return other;
    }
    return ns;
}
/* HOS_SPIN_ALWAYS, read at the first spin: spin_adaptive is -1 until then. Threads spinning for the first time at once:
   one reads it under spin_adaptive_lock, the others wait there for its value; after that, one atomic load per spin. (It
   was a function's plain static, read and written by every thread that spun for the first time: a data race, though all
   stored the same value) */
static int spin_adaptive = -1;
static SRWLOCK spin_adaptive_lock = SRWLOCK_INIT;
static int spin_begin(Obj *o, int *misses) {
    if (spin_ns() <= 0) return 0;
    int adaptive = __atomic_load_n(&spin_adaptive, __ATOMIC_RELAXED);
    if (adaptive < 0) {
        AcquireSRWLockExclusive(&spin_adaptive_lock);
        adaptive = __atomic_load_n(&spin_adaptive, __ATOMIC_RELAXED);
        if (adaptive < 0) {
            adaptive = getenv("HOS_SPIN_ALWAYS") == NULL;
            __atomic_store_n(&spin_adaptive, adaptive, __ATOMIC_RELAXED);
        }
        ReleaseSRWLockExclusive(&spin_adaptive_lock);
    }
    *misses = __atomic_load_n(&o->spin_misses, __ATOMIC_RELAXED);
    return !(adaptive && *misses >= 4 && (__atomic_add_fetch(&o->spin_waits, 1, __ATOMIC_RELAXED) & 31));
}
static void spin_end(Obj *o, int misses, int ok) {
    if (ok) __atomic_store_n(&o->spin_misses, 0, __ATOMIC_RELAXED);
    else if (misses < 4) __atomic_store_n(&o->spin_misses, misses + 1, __ATOMIC_RELAXED);
}
static void spin_until_set(Obj *o, volatile int *flag) {
    int misses;
    if (*flag > 0 || !spin_begin(o, &misses)) return;
    const int64_t end = hos_now_ns() + spin_ns();
    for (;;) {
        for (int i = 0; i < 16; i++) {
            if (*flag > 0) {
                spin_end(o, misses, 1);
                return;
            }
            _mm_pause();
        }
        if (hos_now_ns() >= end) {
            spin_end(o, misses, 0);
            return;
        }
        if (hos_vcore_asked()) return;   /* ((Triforce, 11-21) a waiter wants this core: to the sleep, which gives it up */
    }
}
static void spin_until_free(Obj *o) {
    int misses;
    if (!__atomic_load_n(&o->owner, __ATOMIC_RELAXED) || !spin_begin(o, &misses)) return;
    const int64_t end = hos_now_ns() + spin_ns();
    for (;;) {
        for (int i = 0; i < 16; i++) {
            if (!__atomic_load_n(&o->owner, __ATOMIC_RELAXED)) {
                spin_end(o, misses, 1);
                return;
            }
            _mm_pause();
        }
        if (hos_now_ns() >= end) {
            spin_end(o, misses, 0);
            return;
        }
        if (hos_vcore_asked()) return;   /* ((Triforce, 11-21) a waiter wants this core: to the sleep, which gives it up */
    }
}
#else
static void spin_until_set(Obj *o, volatile int *flag) { (void)o; (void)flag; }
static void spin_until_free(Obj *o) { (void)o; }
#endif

/* ---- mutex ----------------------------------------------------------------------------------------------- */
/* Mutexes: the owner is taken with one compare-and-swap and given back with one exchange; the SRW lock and condition
   variable are only for threads that must sleep (mwait counts them, and unlock wakes only then). The engine locks
   mutexes all the time (its job queues lock one per item); an uncontended lock and unlock were two SRW lock pairs and
   a wake. No wake-up is lost: a sleeper raises mwait, then tries the CAS, under m->lk; an unlocker exchanges the owner,
   then reads mwait (both sequentially consistent): either it sees the sleeper and takes m->lk (held until the sleeper
   sleeps) to wake it, or the sleeper's CAS sees the mutex free. */
/* (EvilOOT, 11-07) Horizon hands a mutex to its waiters: a condition variable's signal makes the woken thread one of
   the mutex's waiters in the kernel, and the unlock gives the mutex to it. Here any thread could take it first: the
   movie player's thread signalled its decoder to stop, unlocked, locked again before the decoder had the mutex, and
   joined it holding the mutex: a freeze after Load about one start in four. A signal now reserves the mutex for the
   thread it wakes (reserved): others cannot take it until that thread has. */
static int mutex_take(Obj *m, HosThread *self) {
    if (__atomic_load_n(&m->reserved, __ATOMIC_SEQ_CST) > 0) return 0;   /* (owed to a woken waiter) */
    HosThread *none = NULL;
    return __atomic_compare_exchange_n(&m->owner, &none, self, 0, __ATOMIC_SEQ_CST, __ATOMIC_RELAXED);
}
static int mutex_take_owed(Obj *m, HosThread *self) {   /* (the woken waiter the mutex is reserved for) */
    HosThread *none = NULL;
    if (!__atomic_compare_exchange_n(&m->owner, &none, self, 0, __ATOMIC_SEQ_CST, __ATOMIC_RELAXED)) return 0;
    __atomic_sub_fetch(&m->reserved, 1, __ATOMIC_SEQ_CST);
    return 1;
}
static void mutex_give(Obj *m) {   /* (the owner's count already 0) */
    __atomic_exchange_n(&m->owner, (HosThread *)NULL, __ATOMIC_SEQ_CST);
    if (__atomic_load_n(&m->mwait, __ATOMIC_SEQ_CST)) {
        HOS_CHAIN(HOS_CHAIN_SIGNAL, m->key);
        AcquireSRWLockExclusive(&m->lk);
        ReleaseSRWLockExclusive(&m->lk);
        /* (all of them while one is owed it: woken alone, another sleeper would fail its take and sleep again) */
        if (__atomic_load_n(&m->reserved, __ATOMIC_SEQ_CST) > 0) WakeAllConditionVariable(&m->cv);
        else WakeConditionVariable(&m->cv);
    }
}
/* ((Triforce, 12-05) a take (count 0 -> 1), noted for the reports below: the lock's guest lr and the context it ran in */
static void mutex_took(Obj *m, const Ctx *c) {
    m->count = 1;
    m->take_lr = c ? c->x[30] : 0;
    m->relock_lr = 0;
    m->take_ctx = c;
}
static void mutex_lock(Obj *m, uint64_t guest, Ctx *c);
/* the lock at the end of a condition variable wait: owed = the signal that woke it reserved the mutex for it */
static void mutex_lock_owed(Obj *m, uint64_t guest, int owed, Ctx *c) {
    if (!owed) { mutex_lock(m, guest, c); return; }   /* ((Triforce, 12-05) with the waiter's context: the 10 s report's lr */
    HosThread *self = hos_self();
    if (mutex_take_owed(m, self)) { mutex_took(m, c); return; }
    HOS_CHAIN(HOS_CHAIN_WAIT, m->key);
    AcquireSRWLockExclusive(&m->lk);
    __atomic_add_fetch(&m->mwait, 1, __ATOMIC_SEQ_CST);
    while (!mutex_take_owed(m, self)) obj_sleep(m, 2000);
    __atomic_sub_fetch(&m->mwait, 1, __ATOMIC_SEQ_CST);
    ReleaseSRWLockExclusive(&m->lk);
    HOS_CHAIN(HOS_CHAIN_WOKE, m->key);
    mutex_took(m, c);
}
static int handoff_on(void) {   /* HOS_NO_HANDOFF=1: the old way (any thread may take a mutex a signal's waiter is owed) */
    static int v = -1;
    if (v < 0) v = getenv("HOS_NO_HANDOFF") ? 0 : 1;
    return v;
}
/* ((Triforce, 11-24) a waiter counted in for SignalConditionVariable's early return, BEFORE it takes cv->lk (and while it
   still holds the guest mutex): a signal that reads 0 then came before this waiter started to wait. Counted in under
   cv->lk, in cv_enter, a signal made without the guest mutex could read 0 while the waiter held cv->lk between its
   generation read and the count, and return without the wake the full signal (which waits for cv->lk) gives that
   waiter. cv_leave counts it out. The handoff's own count is cv_in, kept under cv->lk: a waiter counted in here but
   not yet in is owed nothing (it reads the new generation and does not sleep), so no mutex is reserved for it */
static void cv_count_in(Obj *cv) {
    __atomic_add_fetch(&cv->cv_waiting, 1, __ATOMIC_SEQ_CST);
}
/* a waiter in: (cv->lk held) */
static void cv_enter(Obj *cv, Obj *m) {
    if (cv->cv_in && cv->cv_mutex != m) cv->cv_mixed = 1;
    if (!cv->cv_in) cv->cv_mixed = 0;
    cv->cv_mutex = m;
    cv->cv_in++;
}
/* a waiter out (cv->lk held): whether a signal reserved its mutex m for it. A reservation made on another mutex (a
   waiter with a different one came in after the signal) is given back: never left owed to nobody */
static int cv_leave(Obj *cv, Obj *m) {
    cv->cv_in--;
    __atomic_sub_fetch(&cv->cv_waiting, 1, __ATOMIC_SEQ_CST);   /* (counted in by cv_count_in) */
    if (cv->cv_owed <= 0) return 0;
    Obj *r = cv->cv_owed_mutex[--cv->cv_owed];
    if (r == m) return 1;
    __atomic_sub_fetch(&r->reserved, 1, __ATOMIC_SEQ_CST);
    return 0;
}
/* a signal (cv->lk held): the mutex reserved for the waiter it wakes */
static void cv_reserve(Obj *cv) {
    if (!handoff_on() || cv->cv_mixed || !cv->cv_mutex || cv->cv_in <= cv->cv_owed || cv->cv_owed >= 8) return;
    cv->cv_owed_mutex[cv->cv_owed++] = cv->cv_mutex;
    __atomic_add_fetch(&cv->cv_mutex->reserved, 1, __ATOMIC_SEQ_CST);
}
/* ((Triforce, 12-05) HOS_STALL_SNAPSHOT=0: a 10 s mutex report logs no snapshot of the threads (below) */
static int stall_snapshot_on(void) {
    static volatile LONG on = -1;
    LONG v = __atomic_load_n(&on, __ATOMIC_RELAXED);
    if (v < 0) {
        const char *e = getenv("HOS_STALL_SNAPSHOT");
        v = !(e && e[0] == '0');
        __atomic_store_n(&on, v, __ATOMIC_RELAXED);
    }
    return (int)v;
}
/* " in guest fiber 0x..." for a context that is a guest fiber's (hos_thread.c), "" for a thread's own */
static const char *fiber_note(char *out, size_t cap, uint64_t fiber) {
    if (fiber) snprintf(out, cap, " in guest fiber %#llx", (unsigned long long)fiber);
    else out[0] = 0;
    return out;
}
/* ((Triforce, 12-05) A wait for a mutex of over 10 s, once per wait (EvilOOT's line, with more). A player's black screen at the
   start (v0.9.2) had only "mutex 0x100ac110c8: nn.npln.Worker waiting 10 s; held by nn.npln.Worker (count 2, 1 waiting)":
   that is nn::async's ExecutionScheduler at rest, in good starts too (29 of the lab's logs have it): the pool's waiting worker
   holds its recursive lock twice (DequeueAndCall's lock and WaitForSignal's, sdk 0x8504aef0 and 0x8504aa10) while it sleeps in
   WaitAny for work, and the next worker waits for that lock. So the line says where both threads are (their guest lr, the
   guest fiber each runs), where the holder took the mutex and locked it again, and whether it sleeps in a WaitAny now: a
   holder parked there is a pool waiting for work, no hang by itself. The first report whose holder is not parked so logs
   every guest thread once (hos_thread_snapshot; HOS_STALL_SNAPSHOT=0: not). Called without m->lk */
static void mutex_report_wait(Obj *m, uint64_t guest, HosThread *self, const Ctx *c) {
    HosThread *h = __atomic_load_n(&m->owner, __ATOMIC_RELAXED);
    const int parked = h && hos_thread_sleep_cv(h) == (const void *)&mw_cv;
    char wf[48], tf[48], hf[48], holder[256];
    const uint64_t take_lr = m->take_lr, relock_lr = m->relock_lr;
    fiber_note(wf, sizeof wf, hos_fiber_of_ctx(c));
    fiber_note(tf, sizeof tf, hos_fiber_of_ctx(m->take_ctx));
    if (h) {
        const void *sleeping = hos_thread_sleep_cv(h);
        fiber_note(hf, sizeof hf, hos_thread_fiber_now(h));
        snprintf(holder, sizeof holder, "; it is at lr %#llx%s now, %s", (unsigned long long)hos_thread_lr_now(h), hf,
                 parked ? "asleep in a WaitAny (a worker pool waiting for work holds its lock so: "
                                                    "no hang by itself)"
                 : sleeping ? "asleep in a wait" : "running (or in a wait of another kind)");
    } else {
        holder[0] = 0;
    }
    hos_log("mutex %#llx (obj %p): %s waiting 10 s; held by %s (count %d, %d waiting). The waiter: thread id %#llx (host %lu), "
            "lr %#llx%s. The holder: thread id %#llx (host %lu), took it at lr %#llx%s, locked it again last at lr %#llx%s",
            (unsigned long long)guest, (void *)m, hos_thread_name(self), h ? hos_thread_name(h) : "nobody", m->count,
            (int)m->mwait, (unsigned long long)hos_thread_id(self), hos_thread_host_id(self),
            (unsigned long long)(c ? c->x[30] : 0), wf, (unsigned long long)(h ? hos_thread_id(h) : 0),
            h ? hos_thread_host_id(h) : 0ul, (unsigned long long)take_lr, tf, (unsigned long long)relock_lr, holder);
    static volatile LONG snapped;
    if (!parked && stall_snapshot_on() && !__atomic_load_n(&snapped, __ATOMIC_RELAXED) && InterlockedIncrement(&snapped) == 1)
        hos_thread_snapshot("at a mutex wait of 10 s whose holder is not parked in a WaitAny; HOS_STALL_SNAPSHOT=0: not logged");
}
static void mutex_lock(Obj *m, uint64_t guest, Ctx *c) {
    HosThread *self = hos_self();
    if (__atomic_load_n(&m->owner, __ATOMIC_RELAXED) == self) {
        m->count++;
        m->relock_lr = c ? c->x[30] : 0;   /* ((Triforce, 12-05) for the 10 s report) */
        return;
    }
    if (mutex_take(m, self)) { mutex_took(m, c); return; }
    spin_until_free(m);
    if (mutex_take(m, self)) { mutex_took(m, c); return; }
    /* HOS_MUTEX_TRACE=<ms> (diagnostic): waits longer than that are logged with the thread that held the mutex */
    static int trace_ms = -1;
    if (trace_ms < 0) { const char *e = getenv("HOS_MUTEX_TRACE"); trace_ms = e ? atoi(e) : 0; }
    HosThread *holder = __atomic_load_n(&m->owner, __ATOMIC_RELAXED);
    const int64_t t0 = trace_ms && holder ? hos_now_ns() : 0;
    const int chain = hos_chain_on;   /* ((Triforce) HOS_CHAIN: a wait that blocks) */
    if (chain) hos_chain_note(HOS_CHAIN_WAIT, m->key, c ? c->x[30] : 0);
    AcquireSRWLockExclusive(&m->lk);
    __atomic_add_fetch(&m->mwait, 1, __ATOMIC_SEQ_CST);
    {   /* (EvilOOT, 11-07: a wait of over 10 s says who holds the mutex, once per wait: the freeze after Load) */
        int64_t told_at = hos_now_ns() + 10000000000ll;
        while (!mutex_take(m, self)) {
            obj_sleep(m, 2000);
            if (told_at && hos_now_ns() > told_at) {
                told_at = 0;
                /* ((Triforce, 12-05) the report without the lock, still counted in mwait: an unlock meanwhile leaves the mutex
                   free for the take above, which looks again before any sleep, and the sleep has its 2 s timeout anyway) */
                ReleaseSRWLockExclusive(&m->lk);
                mutex_report_wait(m, guest, self, c);
                AcquireSRWLockExclusive(&m->lk);
            }
        }
    }
    __atomic_sub_fetch(&m->mwait, 1, __ATOMIC_SEQ_CST);
    ReleaseSRWLockExclusive(&m->lk);
    if (chain) hos_chain_note(HOS_CHAIN_WOKE, m->key, c ? c->x[30] : 0);
    mutex_took(m, c);
    if (t0) {
        const int64_t waited = hos_now_ns() - t0;
        static volatile LONG logged;
        if (waited > (int64_t)trace_ms * 1000000 && InterlockedIncrement(&logged) <= 60)
            hos_log("mutex %#llx: waited %.1f ms (lr %#llx); held by %s", (unsigned long long)guest, waited / 1e6,
                    (unsigned long long)(c ? c->x[30] : 0), hos_thread_name(holder));
    }
}

/* ((Triforce, 12-05) An unlock by a thread that does not hold the mutex is left out, as before; the first 8 are logged with
   where both were. Horizon's nn::os owns a mutex by the thread too, a guest fiber included (the tag is the running thread's
   handle at TLR+0x110, sdk 0x85108f60; a fiber has no identity of its own), but its UnlockMutex takes one off the count
   whoever calls (sdk 0x851048a0), and the last one from another thread stops the game (InternalCriticalSection::Leave,
   0x8510fee0). So a game does not do it on the console, and one seen here says a guest fiber that locked on one thread and
   unlocked on another, or a host bug: the line is for that */
static void mutex_unlock_foreign(Obj *m, uint64_t guest, HosThread *self, HosThread *h, const Ctx *c) {   /* (h: not NULL) */
    static volatile LONG logged;
    if (__atomic_load_n(&logged, __ATOMIC_RELAXED) >= 8 || InterlockedIncrement(&logged) > 8) return;   /* (no count past 8) */
    char wf[48], tf[48];
    hos_log("mutex %#llx: %s (lr %#llx%s) unlocks it while %s holds it (count %d, taken at lr %#llx%s): left held, as before "
            "(the console takes one off the count, and stops the game at the last)", (unsigned long long)guest,
            hos_thread_name(self), (unsigned long long)(c ? c->x[30] : 0), fiber_note(wf, sizeof wf, hos_fiber_of_ctx(c)),
            hos_thread_name(h), m->count, (unsigned long long)m->take_lr,
            fiber_note(tf, sizeof tf, hos_fiber_of_ctx(m->take_ctx)));
}
static int mutex_unlock(Obj *m, uint64_t guest, Ctx *c) {   /* returns the count it had */
    HosThread *self = hos_self(), *h = __atomic_load_n(&m->owner, __ATOMIC_RELAXED);
    if (h != self) {
        if (h) mutex_unlock_foreign(m, guest, self, h, c);
        return m->count;
    }
    const int had = m->count;
    if (--m->count == 0) mutex_give(m);
    return had;
}
/* a condition variable's wait: the mutex given back whatever its count; the count it had */
static int mutex_release_all(Obj *m) {
    const int count = m->count;
    m->count = 0;
    mutex_give(m);
    return count;
}

/* (EvilOOT, 11-07) HOS_MUTEX_WATCH=<guest address>: every operation on that mutex, and the signals of the condition
   variables waited on with it, logged with the thread and the caller (lr). The freeze after Load: MovieOperateThread
   holds 0x106a387d58 and joins VideoDecoderThread, which waits for it on its way out of a condition variable wait. */
static uint64_t watch_mutex(void) {
    static int looked;
    static uint64_t addr;
    if (!looked) { const char *e = getenv("HOS_MUTEX_WATCH"); addr = e ? strtoull(e, NULL, 16) : 0; looked = 1; }
    return addr;
}
static volatile uint64_t watch_cvs[8];
static void watch_log(const char *what, uint64_t m, uint64_t cv, Ctx *c, Obj *o) {
    HosThread *self = hos_self(), *own = o ? __atomic_load_n(&o->owner, __ATOMIC_RELAXED) : NULL;
    hos_log("watch %s: mutex %#llx cv %#llx by %s (lr %#llx); owner %s count %d", what, (unsigned long long)m,
            (unsigned long long)cv, self ? hos_thread_name(self) : "?", (unsigned long long)(c ? c->x[30] : 0),
            own ? hos_thread_name(own) : "none", o ? o->count : -1);
}
static int watched(uint64_t m) { return m && m == watch_mutex(); }
static int watched_cv(uint64_t cv) {
    if (!watch_mutex()) return 0;
    for (int i = 0; i < 8; i++) if (watch_cvs[i] == cv) return 1;
    return 0;
}

HLE(_ZN2nn2os15InitializeMutexEPNS0_9MutexTypeEbi) {
    fresh(ARG(0), K_MUTEX);
    if (watched(ARG(0))) watch_log("init", ARG(0), 0, c, NULL);
}
HLE(_ZN2nn2os13FinalizeMutexEPNS0_9MutexTypeE) {
    if (watched(ARG(0))) watch_log("finalize", ARG(0), 0, c, NULL);
    drop(ARG(0));
}
HLE(_ZN2nn2os9LockMutexEPNS0_9MutexTypeE) {
    Obj *m = obj(ARG(0), K_MUTEX);
    if (watched(ARG(0))) watch_log("lock", ARG(0), 0, c, m);
    mutex_lock(m, ARG(0), c);
    if (watched(ARG(0))) watch_log("locked", ARG(0), 0, c, m);
}
HLE(_ZN2nn2os11UnlockMutexEPNS0_9MutexTypeE) {
    Obj *m = obj(ARG(0), K_MUTEX);
    if (watched(ARG(0))) watch_log("unlock", ARG(0), 0, c, m);
    mutex_unlock(m, ARG(0), c);
}
HLE(_ZN2nn2os12TryLockMutexEPNS0_9MutexTypeE) {
    Obj *m = obj(ARG(0), K_MUTEX);
    HosThread *self = hos_self();
    if (__atomic_load_n(&m->owner, __ATOMIC_RELAXED) == self) { m->count++; m->relock_lr = c->x[30]; RET(1); return; }
    const int ok = mutex_take(m, self);
    if (ok) mutex_took(m, c);
    if (watched(ARG(0))) watch_log(ok ? "trylock ok" : "trylock failed", ARG(0), 0, c, m);
    RET(ok);
}
HLE(_ZN2nn2os28IsMutexLockedByCurrentThreadEPKNS0_9MutexTypeE) {
    RET(__atomic_load_n(&obj(ARG(0), K_MUTEX)->owner, __ATOMIC_RELAXED) == hos_self());
}
/* ((Triforce, 12-08) A guest nn::os mutex locked and unlocked from host code as the game's own LockMutex and UnlockMutex do
   it: the lookup's virtual-core checkpoint, recursive for the calling guest thread, the spin, the reservation for a woken
   waiter, the wait with its HOS_MUTEX_TRACE, HOS_CHAIN and 10 s report. For a game fix that runs game code under a lock the
   game forgot (host/oot_sound_queue.c: the sound stop queue's adder). c is the calling guest thread's context, whose x[30]
   (the guest return address there) names the place in those lines and in HOS_MUTEX_WATCH's ("locked (host)", "unlock
   (host)", once the mutex is held); guest is a mutex the game initialised. The lock answers 1 when its first attempt found
   the mutex owned by another thread (it then waited for it), 0 when it was free, reserved for a woken waiter with no owner,
   or this thread's own. tests/test_sound_queue_lock.py */
int hos_guest_mutex_lock(Ctx *c, uint64_t guest) {
    Obj *m = obj(guest, K_MUTEX);
    HosThread *self = hos_self(), *seen = NULL;
    if (__atomic_load_n(&m->owner, __ATOMIC_RELAXED) == self) {
        m->count++;
        m->relock_lr = c->x[30];
    } else {
        int took = 0;
        if (__atomic_load_n(&m->reserved, __ATOMIC_SEQ_CST) <= 0) {   /* (mutex_take's attempt, keeping the owner it found) */
            HosThread *none = NULL;
            took = __atomic_compare_exchange_n(&m->owner, &none, self, 0, __ATOMIC_SEQ_CST, __ATOMIC_RELAXED);
            if (!took) seen = none;
        }
        if (took) mutex_took(m, c);
        else mutex_lock(m, guest, c);
    }
    if (watched(guest)) watch_log("locked (host)", guest, 0, c, m);
    return seen != NULL;
}
void hos_guest_mutex_unlock(Ctx *c, uint64_t guest) {
    Obj *m = obj(guest, K_MUTEX);
    if (watched(guest)) watch_log("unlock (host)", guest, 0, c, m);
    mutex_unlock(m, guest, c);
}

/* ---- condition variable ---------------------------------------------------------------------------------- */
HLE(_ZN2nn2os27InitializeConditionVariableEPNS0_21ConditionVariableTypeE) { fresh(ARG(0), K_COND); }
HLE(_ZN2nn2os25FinalizeConditionVariableEPNS0_21ConditionVariableTypeE) { drop(ARG(0)); }
HLE(_ZN2nn2os23SignalConditionVariableEPNS0_21ConditionVariableTypeE) {
    Obj *cv = obj(ARG(0), K_COND);
    if (watched_cv(ARG(0))) watch_log("signal", watch_mutex(), ARG(0), c, NULL);
    /* TICK-062 B1, HOS_CV_SIGNAL_FAST=1: a signal with no waiter changes nothing a later wait can see, so it returns before
       taking cv->lk. No wake is lost: (1) a waiter registers (cv_count_in: cv_waiting++, seq_cst) BEFORE it takes cv->lk,
       reads cv->gen, releases the guest mutex (mutex_release_all) and sleeps. (2) A signal the guest orders after a wait's
       registration (it took the mutex the waiter released, or any release/acquire chain from it) reads cv_waiting with a
       seq_cst load after that, so it sees >= 1 and takes the slow path below, exactly as before. (3) A signal not ordered
       with the registration (no mutex, truly concurrent) may read 0: it is ordered before the count-in, and so before the
       waiter's read of gen, where the slow path loses it too (it bumps gen before the waiter reads gen, so the waiter
       sleeps on). ((Triforce, 11-24) the count-in was under cv->lk, after the read of gen: such a signal could read 0 while
       the waiter held cv->lk between the two, where the slow path waits for the lock and wakes that waiter.) (4) With no
       waiter the slow path only bumps gen (compared only as a delta by waiters that registered later) and cv_reserve (a no-op
       with cv_in <= cv_owed, owed being 0 with no waiter) and wakes nobody. The wake order of waiters is untouched. */
    static int fast = -1;
    if (fast < 0) fast = !(getenv("HOS_CV_SIGNAL_FAST") && atoi(getenv("HOS_CV_SIGNAL_FAST")) == 0);   /* ((Triforce) on by default since 11-21, lab +5.8%; =0: off */
    if (fast && !__atomic_load_n(&cv->cv_waiting, __ATOMIC_SEQ_CST)) return;
    HOS_CHAIN(HOS_CHAIN_SIGNAL, cv->key);
    AcquireSRWLockExclusive(&cv->lk);
    cv_reserve(cv);
    cv->gen++;
    /* ((Triforce) the one wake made under cv->lk: it goes to a waiter that was in before this signal. Made after the unlock,
       a waiter that came in meanwhile (it needs cv->lk to come in) could take it, find its generation unchanged and sleep
       again, while the waiter the signal was for, and the mutex reserved for it, slept on: the host's wake order is not the
       order of entry) */
    WakeConditionVariable(&cv->cv);
    ReleaseSRWLockExclusive(&cv->lk);
}
HLE(_ZN2nn2os21WaitConditionVariableEPNS0_21ConditionVariableTypeEPNS0_9MutexTypeE) {
    Obj *cv = obj(ARG(0), K_COND), *m = obj(ARG(1), K_MUTEX);
    const int w = watched(ARG(1));
    if (w) {
        int i = 0;
        while (i < 8 && watch_cvs[i] && watch_cvs[i] != ARG(0)) i++;
        if (i < 8) watch_cvs[i] = ARG(0);
        watch_log("cv wait", ARG(1), ARG(0), c, m);
    }
    cv_count_in(cv);
    AcquireSRWLockExclusive(&cv->lk);
    uint64_t gen = cv->gen;
    cv_enter(cv, m);
    /* release the guest mutex fully while holding the condvar's lock: a signal cannot slip in between */
    const int count = mutex_release_all(m);
    HOS_CHAIN(HOS_CHAIN_WAIT, cv->key);
    while (cv->gen == gen) obj_sleep(cv, INFINITE);
    const int owed = cv_leave(cv, m);
    ReleaseSRWLockExclusive(&cv->lk);
    HOS_CHAIN(HOS_CHAIN_WOKE, cv->key);
    if (w) watch_log(owed ? "cv woken, owed the mutex" : "cv woken", ARG(1), ARG(0), c, m);
    mutex_lock_owed(m, ARG(1), owed, c);
    m->count = count;
    if (w) watch_log("cv relocked", ARG(1), ARG(0), c, m);
}

/* ---- events (EventType, LightEventType, SystemEventType share this) ------------------------------------------ */
static void event_init(uint64_t key, int signaled, int clear_mode) {
    Obj *e = fresh(key, K_EVENT);
    e->autoclear = clear_mode == 1;   /* EventClearMode_AutoClear = 1, ManualClear = 0 */
    __atomic_store_n(&e->signaled, !!signaled, __ATOMIC_SEQ_CST);
    /* (event_atomic: the switch read here too, before any WaitAny can link the event.) ((Triforce, 12-04) initialized set
       while a thread still sleeps on it (initialized again while one waits: obj_lookup keeps the object): woken here, as a
       signal does; it slept on, and with HOS_EVENT_ATOMIC the next signal found the event set and woke nobody. With the
       switch on, only when a sleeper is counted in (mwait); the waits of the locked way are not counted) */
    const int atomic = event_atomic();
    if (signaled && (!atomic || __atomic_load_n(&e->mwait, __ATOMIC_SEQ_CST))) {
        AcquireSRWLockExclusive(&e->lk);
        WakeAllConditionVariable(&e->cv);
        ReleaseSRWLockExclusive(&e->lk);
    }
}
/* (HOS_EVENT_ATOMIC) set: taken (an auto-clear one cleared by the one compare-and-swap that wins it), for event_wait and
   WaitAny's scan alike; a manual one stays set until it is cleared */
static int event_take_atomic(Obj *e) {   /* (no call but atomics: WaitAny's scan reaches it under mw_lock) */
    if (!__atomic_load_n(&e->signaled, __ATOMIC_SEQ_CST)) return 0;
    if (!e->autoclear) return 1;
    return InterlockedCompareExchange((volatile LONG *)&e->signaled, 0, 1) == 1;
}
static void event_signal(Obj *e) {
    HOS_CHAIN(HOS_CHAIN_SIGNAL, e->key);
    if (event_atomic()) {   /* (HOS_EVENT_ATOMIC: set, then only the sleepers counted in woken, under the lock they sleep with) */
        if (wake_lat_on()) __atomic_store_n(&e->sig_ns, hos_now_ns(), __ATOMIC_RELAXED);
        if (__atomic_exchange_n(&e->signaled, 1, __ATOMIC_SEQ_CST)) return;   /* (set already: its waiters were told then) */
        if (__atomic_load_n(&e->mwait, __ATOMIC_SEQ_CST)) {
            /* (a sleeper counts itself in under lk, then looks again: taking lk here orders this wake after its sleep began. One
               sleeper: woken alone; several (they may be held to other virtual cores): all, and the compare-and-swap of an
               auto-clear event awards it to one) */
            AcquireSRWLockExclusive(&e->lk);
            if (__atomic_load_n(&e->mwait, __ATOMIC_RELAXED) == 1) WakeConditionVariable(&e->cv);
            else WakeAllConditionVariable(&e->cv);
            ReleaseSRWLockExclusive(&e->lk);
        }
        poke_multiwait(e);
        return;
    }
    AcquireSRWLockExclusive(&e->lk);
    e->signaled = 1;
    if (wake_lat_on()) e->sig_ns = hos_now_ns();
    ReleaseSRWLockExclusive(&e->lk);
    WakeAllConditionVariable(&e->cv);
    poke_multiwait(e);
}
static void event_clear(Obj *e) {
    if (event_atomic()) {
        __atomic_store_n(&e->signaled, 0, __ATOMIC_SEQ_CST);
        return;
    }
    AcquireSRWLockExclusive(&e->lk);
    e->signaled = 0;
    ReleaseSRWLockExclusive(&e->lk);
}

/* HOS_WAKE_LAT=1 (diagnostic): for event and message queue waits by thread, every 5 s: how many found it ready at once,
   after spinning, or after sleeping, and for the sleepers the time from the signal to running again (a hand-off's
   cost on the frame's chain of threads) */
static int wake_lat_on(void) {
    static int on = -1;
    if (on < 0) on = getenv("HOS_WAKE_LAT") != NULL;
    return on;
}
static void wake_lat_note(int how, int64_t lat_ns) {   /* how: 0 ready, 1 spun, 2 slept */
    static SRWLOCK lk = SRWLOCK_INIT;
    /* (the row keeps its own copy of the name for the report: the thread's HosThread may be freed before it, and its name
       with it; the pointer only tells the rows apart, and is never read) */
    static struct { const HosThread *thread; char name[48]; int64_t n[3], lat, max; } tab[32];
    static int64_t last;
    HosThread *thread = hos_self();
    AcquireSRWLockExclusive(&lk);
    int i = 0;
    while (i < 32 && tab[i].thread && tab[i].thread != thread) i++;
    if (i < 32) {
        if (!tab[i].thread) hos_thread_name_copy(thread, tab[i].name, sizeof tab[i].name);
        tab[i].thread = thread;
        tab[i].n[how]++;
        if (how == 2) {
            tab[i].lat += lat_ns;
            if (lat_ns > tab[i].max) tab[i].max = lat_ns;
        }
    }
    const int64_t now = hos_now_ns();
    if (now - last > 5000000000LL) {
        last = now;
        for (int k = 0; k < 32 && tab[k].thread; k++)
            if (tab[k].n[2] > 100)
                hos_log("wake: %s: %lld ready, %lld after spinning, %lld after sleeping (signal to running %.1f us average, "
                        "%.0f us longest)", tab[k].name, (long long)tab[k].n[0], (long long)tab[k].n[1],
                        (long long)tab[k].n[2], tab[k].lat / 1e3 / (double)tab[k].n[2], tab[k].max / 1e3);
        memset(tab, 0, sizeof tab);
    }
    ReleaseSRWLockExclusive(&lk);
}

static int event_take_atomic(Obj *e);
static int event_wait_atomic(Obj *e, int64_t timeout_ns, int try_only) {   /* (HOS_EVENT_ATOMIC: event_wait's other way) */
    if (event_take_atomic(e)) {
        if (!try_only && wake_lat_on()) wake_lat_note(0, 0);
        return 1;
    }
    if (try_only) return 0;
    const int64_t now = timeout_ns > 0 ? hos_now_ns() : 0;
    const int64_t deadline = timeout_ns > 0 ? (timeout_ns > INT64_MAX - now ? INT64_MAX : now + timeout_ns) : 0;
    spin_until_set(e, &e->signaled);
    int got = event_take_atomic(e), slept = 0;
    int64_t signaled_at = 0;
    if (!got) {
        AcquireSRWLockExclusive(&e->lk);
        __atomic_add_fetch(&e->mwait, 1, __ATOMIC_SEQ_CST);   /* (counted in, then looked at again: event_signal) */
        while (!(got = event_take_atomic(e))) {
            if (timeout_ns > 0) {
                if (!wait_until(e, deadline)) break;
            } else {
                obj_sleep(e, INFINITE);
            }
            slept = 1;
        }
        if (got && slept && wake_lat_on()) signaled_at = __atomic_load_n(&e->sig_ns, __ATOMIC_RELAXED);
        __atomic_sub_fetch(&e->mwait, 1, __ATOMIC_SEQ_CST);
        ReleaseSRWLockExclusive(&e->lk);
    }
    if (got && wake_lat_on()) wake_lat_note(slept ? 2 : 1, slept ? hos_now_ns() - signaled_at : 0);
    return got;
}
/* (Triforce, 11-26) Which stage limits the frame. OoT's frame is two stages that overlap: the game's update (main thread and
   its job threads) and the drawing (the Presentation Thread's submits, where the replay runs, and its present). They meet
   twice a frame: the Presentation Thread waits for the main thread's hand-over of the next frame (a message queue receive,
   lr 0x834a3084), and the main thread waits for the Presentation Thread's present (an event, lr 0x81207a6c). Whichever
   side waits is the faster one. Every 5 s: "stages: ..." with both waits a frame and which stage limits. A test of a change to
   one stage at a spot the other limits reads no gain (the drawing thread waited 2.7 ms a frame at the owner's spot, 11-26:
   the game's update limited it). HOS_STAGE_LOG=0: off */
static int stage_on(void) {
    static int on = -1;
    if (on < 0) { const char *e = getenv("HOS_STAGE_LOG"); on = !(e && e[0] == '0'); }
    return on;
}
static volatile LONG64 stage_ns[2], stage_t0, stage_p0;
static int stage_of(void) {
    if (!stage_on()) return -1;
    const Ctx *c = hos_ctx();
    if (!c) return -1;
    const int k = c->x[30] == 0x834a3084ULL ? 0 : c->x[30] == 0x81207a6cULL ? 1 : -1;
    if (k < 0) return -1;
    /* (the queue receive at 0x834a3084 is the game's own, its job threads wait there too: only the presenting thread's wait
       and the main thread's count; the thread's kind looked up once) */
    static _Thread_local int who = -1;   /* (0 the Presentation Thread, 1 the main thread, 2 another) */
    if (who < 0) {
        HosThread *self = hos_self();
        const char *n = self ? hos_thread_name(self) : NULL;
        who = n && !strcmp(n, "Presentation Thread") ? 0 : n && !strcmp(n, "sead::MainThread") ? 1 : 2;
    }
    return who == k ? k : -1;
}
static void stage_note(int k, int64_t ns) {
    extern volatile LONG64 hos_present_count;   /* display.c */
    InterlockedAdd64(&stage_ns[k], ns);
    const int64_t now = hos_now_ns(), t0 = stage_t0;
    if (!t0) { InterlockedCompareExchange64(&stage_t0, now, 0); stage_p0 = hos_present_count; return; }
    if (now - t0 < 5000000000LL || InterlockedCompareExchange64(&stage_t0, now, t0) != t0) return;
    const int64_t p = hos_present_count, frames = p - stage_p0;
    stage_p0 = p;
    const double draw_w = InterlockedExchange64(&stage_ns[0], 0) / 1e6, game_w = InterlockedExchange64(&stage_ns[1], 0) / 1e6;
    if (frames <= 0) return;
    const double dw = draw_w / (double)frames, gw = game_w / (double)frames, fms = (now - t0) / 1e6 / (double)frames;
    const char *lim = dw >= 0.5 && dw > gw ? "the game's update (its threads; the drawing thread waits for it)"
                    : gw >= 0.5 && gw > dw ? "the drawing (the replay and the present; the game waits for it)"
                    : "neither by more than 0.5 ms (close)";
    hos_log("stages (%lld frames, %.2f ms each): the drawing thread waited %.2f ms a frame for the game's hand-over, the game "
            "waited %.2f ms a frame for the present: the frame is limited by %s (HOS_STAGE_LOG=0: off)", (long long)frames,
            fms, dw, gw, lim);
}

static int event_wait_body(Obj *e, int64_t timeout_ns, int try_only);
static int event_wait(Obj *e, int64_t timeout_ns, int try_only) {
    const int k = try_only ? -1 : stage_of();
    if (k < 0) return event_wait_body(e, timeout_ns, try_only);
    const int64_t t0 = hos_now_ns();
    const int got = event_wait_body(e, timeout_ns, try_only);
    stage_note(k, hos_now_ns() - t0);
    return got;
}
static int event_wait_body(Obj *e, int64_t timeout_ns, int try_only) {
    if (event_atomic()) return event_wait_atomic(e, timeout_ns, try_only);
    int64_t deadline = timeout_ns > 0 ? hos_now_ns() + timeout_ns : 0;
    const int was_set = e->signaled > 0;
    const int chain = !try_only && !was_set && hos_chain_on;   /* ((Triforce) HOS_CHAIN) */
    if (chain) hos_chain_note(HOS_CHAIN_WAIT, e->key, 0);
    if (!try_only) spin_until_set(e, &e->signaled);
    int slept = 0;
    AcquireSRWLockExclusive(&e->lk);
    const int spun = !was_set && e->signaled;
    while (!e->signaled) {
        if (try_only || (timeout_ns > 0 && !wait_until(e, deadline))) break;
        if (timeout_ns <= 0) obj_sleep(e, INFINITE);
        slept = 1;
    }
    int got = e->signaled;
    if (got && !try_only && wake_lat_on()) wake_lat_note(slept ? 2 : spun ? 1 : 0, slept ? hos_now_ns() - e->sig_ns : 0);
    if (got && e->autoclear) e->signaled = 0;
    ReleaseSRWLockExclusive(&e->lk);
    if (chain) hos_chain_note(HOS_CHAIN_WOKE, e->key, 0);
    return got;
}

/* ((Triforce, 12-05) Whether WaitAny's scan takes an auto-clear event's signal. Horizon's does not: its holder of an event
   reads the flag under the event's lock and leaves it set (MultiWaitHolderOfEvent::IsSignaled, sdk 0x85108980; WaitAny,
   TryWaitAny and WaitAnyImpl clear nothing), and the TryWaitEvent or WaitEvent the game makes after takes it. Taken here,
   it was lost to code that looks at the event again. nn::async's Await(EventType*) (sdk 0x8504d2e0) is such: its task looks
   with TryWaitAny, parks, the scheduler's WaitAny sees the event set and resumes it, and the task looks again with
   TryWaitAny; with the signal taken by the scheduler's look it found the event clear and parked again, for good, its pool
   idle (ExecutionBlocker::IsBlocked's TryWaitAny took signals the same way). A start that set such an event before its task
   parked went on; one that set it after did not. HOS_MW_TAKE=1: taken, as before. Read at the first WaitAny, outside
   mw_lock (mw_take_read); the scan reads the word */
static volatile LONG mw_take_on = -1;
static void mw_take_read(void) {
    if (__atomic_load_n(&mw_take_on, __ATOMIC_RELAXED) >= 0) return;
    const char *e = getenv("HOS_MW_TAKE");
    const LONG v = e && *e && atoi(e) != 0;
    if (InterlockedCompareExchange(&mw_take_on, v, -1) == -1 && v)
        hos_log("sync: WaitAny takes an auto-clear event's signal (HOS_MW_TAKE=1, as before 12-05)");
}
/* event_wait(e, 0, 1) without its spin, sleep and wake-latency note: for WaitAny's scan, which holds mw_lock and
   may make no scheduling point (vcore checkpoint, yield, sleep) there. Set: 1, the signal left as it is (cleared when
   auto-clear only with HOS_MW_TAKE=1) */
static int event_peek(Obj *e) {
    const int take = __atomic_load_n(&mw_take_on, __ATOMIC_RELAXED) == 1;
    if (__atomic_load_n(&event_atomic_on, __ATOMIC_RELAXED) == 1)   /* (HOS_EVENT_ATOMIC, read at event_init) */
        return take ? event_take_atomic(e) : __atomic_load_n(&e->signaled, __ATOMIC_SEQ_CST) > 0;
    AcquireSRWLockExclusive(&e->lk);
    const int got = e->signaled;
    if (got && e->autoclear && take) e->signaled = 0;
    ReleaseSRWLockExclusive(&e->lk);
    return got;
}

/* SignalEvent from host code (any host thread): devices the OS layer emulates, the video decoder for one. */
void hos_event_signal(uint64_t guest_event) { event_signal(obj(guest_event, K_EVENT)); }

HLE(_ZN2nn2os15InitializeEventEPNS0_9EventTypeEbNS0_14EventClearModeE) { event_init(ARG(0), (int)(ARG(1) & 1), (int)ARG(2)); }
HLE(_ZN2nn2os13FinalizeEventEPNS0_9EventTypeE) { drop(ARG(0)); }
HLE(_ZN2nn2os11SignalEventEPNS0_9EventTypeE) { event_signal(obj(ARG(0), K_EVENT)); }
HLE(_ZN2nn2os10ClearEventEPNS0_9EventTypeE) { event_clear(obj(ARG(0), K_EVENT)); }

/* HOS_WAIT_LOG=1 (diagnostic): event waits by guest caller and thread every 5 s (count, total, longest), the
   longest first: what a thread blocks on */
static int logged_wait(Ctx *c, Obj *e, int64_t timeout_ns, int try_only, const char *what) {
    static int on = -1, long_waits = -1;
    if (on < 0) on = getenv("HOS_WAIT_LOG") != NULL;
    /* HOS_LONG_WAITS=1 (diagnostic): an untimed wait still blocked after 5 s is logged (thread, caller), then goes on:
       what a stuck game waits for */
    if (long_waits < 0) long_waits = getenv("HOS_LONG_WAITS") != NULL;
    if (long_waits && !try_only && timeout_ns == 0) {
        static int logged;
        if (event_wait(e, 5000000000LL, 0)) return 1;
        if (logged++ < 64) hos_log("wait: %s blocked 5 s on a %s event %#llx (lr %#llx)", hos_thread_name(hos_self()), what,
                (unsigned long long)e->key, (unsigned long long)c->x[30]);
        const int r = event_wait(e, 0, 0);
        if (logged < 64) hos_log("wait: %s's %s event %#llx came (lr %#llx)", hos_thread_name(hos_self()), what,
                (unsigned long long)e->key, (unsigned long long)c->x[30]);
        return r;
    }
    {   /* (Triforce, 11-14) HOS_FT: a wait that blocked 0.2 ms or more, with its caller, at its end (nvn_native.c hos_ft_on) */
        int hos_ft_on(void);
        double hos_ft_ms(void);
        if (!try_only && hos_ft_on()) {
            const int64_t f0 = hos_now_ns();
            const int r = event_wait(e, timeout_ns, try_only);
            const int64_t took = hos_now_ns() - f0;
            if (took >= 200000)
                hos_log("ft %.3f waited %.2f ms on %s event %#llx (lr %#llx)", hos_ft_ms(), took / 1e6, what, (unsigned long long)e->key,
                        (unsigned long long)c->x[30]);
            return r;
        }
    }
    if (!on || try_only) return event_wait(e, timeout_ns, try_only);
    const int64_t t0 = hos_now_ns();
    const int r = event_wait(e, timeout_ns, try_only);
    const int64_t took = hos_now_ns() - t0;
    static SRWLOCK lk = SRWLOCK_INIT;
    static struct { uint64_t lr; const char *thread, *what; int64_t n, total, max; } tab[128];
    static int64_t last;
    const char *thread = hos_thread_name(hos_self());
    AcquireSRWLockExclusive(&lk);
    int i = 0;
    while (i < 128 && tab[i].lr && !(tab[i].lr == c->x[30] && tab[i].thread == thread)) i++;
    if (i < 128) {
        tab[i].lr = c->x[30];
        tab[i].thread = thread;
        tab[i].what = what;
        tab[i].n++;
        tab[i].total += took;
        if (took > tab[i].max) tab[i].max = took;
    }
    const int64_t now = hos_now_ns();
    if (now - last > 5000000000LL) {
        last = now;
        for (int k = 0; k < 12; k++) {   /* the 12 longest totals */
            int best = -1;
            for (int j = 0; j < 128 && tab[j].lr; j++)
                if (tab[j].n && (best < 0 || tab[j].total > tab[best].total)) best = j;
            if (best < 0) break;
            hos_log("wait: %s %s lr %#llx: %lld waits, %.1f ms in all, longest %.2f ms", tab[best].thread ? tab[best].thread : "?",
                    tab[best].what, (unsigned long long)tab[best].lr, (long long)tab[best].n, tab[best].total / 1e6,
                    tab[best].max / 1e6);
            tab[best].n = 0;
        }
        memset(tab, 0, sizeof tab);
    }
    ReleaseSRWLockExclusive(&lk);
    return r;
}

HLE(_ZN2nn2os20InitializeLightEventEPNS0_14LightEventTypeEbNS0_14EventClearModeE) { event_init(ARG(0), (int)(ARG(1) & 1), (int)ARG(2)); }
HLE(_ZN2nn2os18FinalizeLightEventEPNS0_14LightEventTypeE) { drop(ARG(0)); }
/* HOS_WAIT_WHO=<thread name> (diagnostic): which threads (and guest callers) signal the light events that thread
   waits on, every 5 s: the other end of its waits */
static const char *who_thread;
static uint64_t who_keys[64];
static int nwho_keys;
static void who_note_wait(Ctx *c, uint64_t key) {   /* HOS_WAIT_WHO_LR=<hex>: only waits from that caller */
    static int on = -1;
    static uint64_t only_lr;
    if (on < 0) {
        who_thread = getenv("HOS_WAIT_WHO");
        on = who_thread != NULL;
        const char *l = getenv("HOS_WAIT_WHO_LR");
        only_lr = l ? strtoull(l, NULL, 16) : 0;
    }
    if (!on || strcmp(hos_thread_name(hos_self()), who_thread) || (only_lr && c->x[30] != only_lr)) return;
    for (int i = 0; i < nwho_keys; i++)
        if (who_keys[i] == key) return;
    static int next;
    if (nwho_keys < 64) who_keys[nwho_keys++] = key;
    else who_keys[next++ & 63] = key;
}
static void who_note_signal(Ctx *c, uint64_t key) {
    if (!who_thread) return;
    int hit = 0;
    for (int i = 0; i < nwho_keys && !hit; i++) hit = who_keys[i] == key;
    if (!hit) return;
    static SRWLOCK lk = SRWLOCK_INIT;
    static struct { uint64_t key, lr; const char *thread; int64_t n; } tab[64];
    static int64_t last;
    const char *thread = hos_thread_name(hos_self());
    AcquireSRWLockExclusive(&lk);
    int i = 0;
    while (i < 64 && tab[i].key && !(tab[i].key == key && tab[i].lr == c->x[30] && tab[i].thread == thread)) i++;
    if (i < 64) {
        tab[i].key = key, tab[i].lr = c->x[30], tab[i].thread = thread;
        tab[i].n++;
    }
    const int64_t now = hos_now_ns();
    if (now - last > 5000000000LL) {
        last = now;
        for (int k = 0; k < 64 && tab[k].key; k++)
            hos_log("who: %s's event %#llx signaled by %s (lr %#llx) %lld times", who_thread,
                    (unsigned long long)tab[k].key, tab[k].thread, (unsigned long long)tab[k].lr, (long long)tab[k].n);
        memset(tab, 0, sizeof tab);
    }
    ReleaseSRWLockExclusive(&lk);
}
HLE(_ZN2nn2os16SignalLightEventEPNS0_14LightEventTypeE) {
    who_note_signal(c, ARG(0));
    {   /* (Triforce, 11-14) HOS_FT: every light event signalled */
        int hos_ft_on(void);
        double hos_ft_ms(void);
        if (hos_ft_on()) hos_log("ft %.3f signal %#llx (lr %#llx)", hos_ft_ms(), (unsigned long long)ARG(0), (unsigned long long)c->x[30]);
    }
    event_signal(obj(ARG(0), K_EVENT));
}
HLE(_ZN2nn2os15ClearLightEventEPNS0_14LightEventTypeE) { event_clear(obj(ARG(0), K_EVENT)); }
/* HOS_PROFILE_GATE=<thread name part>:<lr hex> (diagnostic, with HOS_PROFILE): the profiler samples only while that
   thread waits on a light event from that caller (hos_prof.c): what the other threads run while it waits, the frame's
   critical path when it is the one the frame waits for */
volatile long hos_prof_gate;
static int prof_gate_match(Ctx *c) {
    static int on = -1;
    static char thread[64];
    static uint64_t lr;
    if (on < 0) {
        const char *e = getenv("HOS_PROFILE_GATE"), *colon = e ? strchr(e, ':') : NULL;
        on = colon && colon - e < (long)sizeof thread;
        if (on) {
            memcpy(thread, e, (size_t)(colon - e));
            thread[colon - e] = 0;
            lr = strtoull(colon + 1, NULL, 16);
        }
    }
    return on && c->x[30] == lr && strstr(hos_thread_name(hos_self()), thread) != NULL;
}
HLE(_ZN2nn2os14WaitLightEventEPNS0_14LightEventTypeE) {
    who_note_wait(c, ARG(0));
    const int gate = prof_gate_match(c);
    if (gate) __atomic_add_fetch(&hos_prof_gate, 1, __ATOMIC_SEQ_CST);
    logged_wait(c, obj(ARG(0), K_EVENT), 0, 0, "light");
    if (gate) __atomic_sub_fetch(&hos_prof_gate, 1, __ATOMIC_SEQ_CST);
}
HLE(_ZN2nn2os19TimedWaitLightEventEPNS0_14LightEventTypeENS_8TimeSpanE) {
    RET(event_wait(obj(ARG(0), K_EVENT), (int64_t)ARG(1) > 0 ? (int64_t)ARG(1) : 1, (int64_t)ARG(1) <= 0));
}

/* System events are created by other HLE APIs (vsync, audio device changes ...) with hos_system_event_init. */
void hos_system_event_init(uint64_t key, int autoclear) { event_init(key, 0, autoclear); }
void hos_system_event_signal(uint64_t key) { event_signal(obj(key, K_EVENT)); }
/* ((Triforce, 11-22, the performance audit's IO-34, after Source A's) A system event cleared, and set, by an HLE that
   holds a host lock of its own while it does (nn_video.c: the movie decoder's lock, so the event's state and the
   decoder's count change together). Looked up without the virtual-core checkpoint: one there can give the core up and
   wait for another with that lock held, while a thread that holds a core waits for the lock (see obj_nockpt) */
void hos_system_event_clear(uint64_t key) { event_clear(obj_nockpt(key, K_EVENT)); }
void hos_system_event_signal_held(uint64_t key) { event_signal(obj_nockpt(key, K_EVENT)); }
HLE(_ZN2nn2os18DestroySystemEventEPNS0_15SystemEventTypeE) { drop(ARG(0)); }
HLE(_ZN2nn2os16ClearSystemEventEPNS0_15SystemEventTypeE) { event_clear(obj(ARG(0), K_EVENT)); }
HLE(_ZN2nn2os15WaitSystemEventEPNS0_15SystemEventTypeE) { logged_wait(c, obj(ARG(0), K_EVENT), 0, 0, "system"); }
HLE(_ZN2nn2os18TryWaitSystemEventEPNS0_15SystemEventTypeE) { RET(event_wait(obj(ARG(0), K_EVENT), 0, 1)); }

/* ---- timer events ------------------------------------------------------------------------------------------ */
HLE(_ZN2nn2os20InitializeTimerEventEPNS0_14TimerEventTypeENS0_14EventClearModeE) {
    Obj *t = fresh(ARG(0), K_TIMER);
    t->autoclear = (int)ARG(1) == 1;
}
HLE(_ZN2nn2os18FinalizeTimerEventEPNS0_14TimerEventTypeE) { drop(ARG(0)); }
/* StartPeriodicTimerEvent(TimerEventType*, TimeSpan first, TimeSpan interval) */
HLE(_ZN2nn2os23StartPeriodicTimerEventEPNS0_14TimerEventTypeENS_8TimeSpanES3_) {
    Obj *t = obj(ARG(0), K_TIMER);
    AcquireSRWLockExclusive(&t->lk);
    t->due_ns = hos_now_ns() + (int64_t)ARG(1);
    t->period_ns = (int64_t)ARG(2);
    t->signaled = 0;
    ReleaseSRWLockExclusive(&t->lk);
    WakeAllConditionVariable(&t->cv);   /* (a first wait that beat this start sleeps on the cv) */
    poke_multiwait(t);
}
HLE(_ZN2nn2os14WaitTimerEventEPNS0_14TimerEventTypeE) {
    Obj *t = obj(ARG(0), K_TIMER);
    AcquireSRWLockExclusive(&t->lk);
    while (!t->due_ns) obj_sleep(t, INFINITE);   /* (the rumble thread can wait before the start, a pad connected at boot) */
    int64_t due = t->due_ns;
    ReleaseSRWLockExclusive(&t->lk);
    /* (chrispository, PR 55: a first wait before the start blocks until it, as on Horizon) */
    hos_sleep_ns(due - hos_now_ns());
    AcquireSRWLockExclusive(&t->lk);
    if (t->period_ns > 0) {
        int64_t now = hos_now_ns();
        while (t->due_ns <= now) t->due_ns += t->period_ns;   /* skip missed periods, as a hardware timer would */
    }
    ReleaseSRWLockExclusive(&t->lk);
}

/* ---- semaphores (normal and light) ------------------------------------------------------------------------ */
static void sema_init(uint64_t key, int initial, int max) {
    Obj *s = fresh(key, K_SEMA);
    s->sem = initial;
    s->sem_max = max;
}
static void sema_acquire(Obj *s) {
    const int chain = s->sem <= 0 && hos_chain_on;
    if (chain) hos_chain_note(HOS_CHAIN_WAIT, s->key, 0);
    spin_until_set(s, &s->sem);
    AcquireSRWLockExclusive(&s->lk);
    while (s->sem <= 0) obj_sleep(s, INFINITE);
    s->sem--;
    ReleaseSRWLockExclusive(&s->lk);
    if (chain) hos_chain_note(HOS_CHAIN_WOKE, s->key, 0);
}
static void sema_release(Obj *s, int n) {
    HOS_CHAIN(HOS_CHAIN_SIGNAL, s->key);
    AcquireSRWLockExclusive(&s->lk);
    s->sem += n;
    if (s->sem_max && s->sem > s->sem_max) s->sem = s->sem_max;
    ReleaseSRWLockExclusive(&s->lk);
    WakeAllConditionVariable(&s->cv);
    poke_multiwait(s);
}
HLE(_ZN2nn2os19InitializeSemaphoreEPNS0_13SemaphoreTypeEii) { sema_init(ARG(0), (int)ARG(1), (int)ARG(2)); }
HLE(_ZN2nn2os17FinalizeSemaphoreEPNS0_13SemaphoreTypeE) { drop(ARG(0)); }
HLE(_ZN2nn2os16AcquireSemaphoreEPNS0_13SemaphoreTypeE) { sema_acquire(obj(ARG(0), K_SEMA)); }
HLE(_ZN2nn2os16ReleaseSemaphoreEPNS0_13SemaphoreTypeEi) { sema_release(obj(ARG(0), K_SEMA), (int)ARG(1)); }
HLE(_ZN2nn2os24InitializeLightSemaphoreEPNS0_18LightSemaphoreTypeEii) { sema_init(ARG(0), (int)ARG(1), (int)ARG(2)); }
HLE(_ZN2nn2os22FinalizeLightSemaphoreEPNS0_18LightSemaphoreTypeE) { drop(ARG(0)); }
HLE(_ZN2nn2os21AcquireLightSemaphoreEPNS0_18LightSemaphoreTypeE) { sema_acquire(obj(ARG(0), K_SEMA)); }
HLE(_ZN2nn2os21ReleaseLightSemaphoreEPNS0_18LightSemaphoreTypeE) { sema_release(obj(ARG(0), K_SEMA), 1); }
/* (hookshot) the count overload, which OoT imports: left to the guest SDK it would bypass the host's state */
HLE(_ZN2nn2os21ReleaseLightSemaphoreEPNS0_18LightSemaphoreTypeEi) { sema_release(obj(ARG(0), K_SEMA), (int)ARG(1)); }

/* ---- message queues (normal and light): the guest's buffer size is the capacity ------------------------------ */
static void queue_init(uint64_t key, int capacity) {
    Obj *q = fresh(key, K_QUEUE);
    q->qcap = capacity > 0 ? capacity : 1;
    q->q = (uint64_t *)calloc(q->qcap, 8);
    if (!q->q) hos_fatal(NULL, "os: message queue of %d entries", q->qcap);   /* (hookshot: was written through NULL) */
}
/* (mkw-recomp) HOS_QUEUE_TRACE=1: the first 400 puts (thread, queue, value) */
static void queue_trace(Obj *q, uint64_t v, const char *what) {
    static int on = -1;
    static volatile LONG n;
    if (on < 0) on = getenv("HOS_QUEUE_TRACE") != NULL;
    if (on && InterlockedIncrement(&n) <= 400)
        hos_log("queue: %s %s %#llx value %#llx (len %d)", hos_thread_name(hos_self()), what, (unsigned long long)q->key,
                (unsigned long long)v, q->qlen);
}
/* mode: 0 send (back), 1 jam (front). try: do not block. Returns 1 if done. */
static int queue_put(Obj *q, uint64_t v, int jam, int try_only) {
    queue_trace(q, v, jam ? "jam" : "send");
    HOS_CHAIN(HOS_CHAIN_SIGNAL, q->key);
    {   /* (Triforce, 11-14) HOS_FT: every message sent, by its queue */
        int hos_ft_on(void);
        double hos_ft_ms(void);
        if (hos_ft_on()) hos_log("ft %.3f send queue %#llx value %#llx", hos_ft_ms(), (unsigned long long)q->key, (unsigned long long)v);
    }
    AcquireSRWLockExclusive(&q->lk);
    while (q->qlen == q->qcap) {
        if (try_only) { ReleaseSRWLockExclusive(&q->lk); return 0; }
        obj_sleep(q, INFINITE);
    }
    if (jam) {
        q->qhead = (q->qhead + q->qcap - 1) % q->qcap;
        q->q[q->qhead] = v;
    } else {
        q->q[(q->qhead + q->qlen) % q->qcap] = v;
    }
    q->qlen++;
    if (wake_lat_on()) q->sig_ns = hos_now_ns();
    ReleaseSRWLockExclusive(&q->lk);
    WakeAllConditionVariable(&q->cv);
    poke_multiwait(q);
    return 1;
}
/* take: remove it; timeout_ns: < 0 forever, 0 try, > 0 timed. Returns 1 if a value was read. */
static int queue_get_body(Obj *q, uint64_t *out, int take, int64_t timeout_ns);
static int queue_get(Obj *q, uint64_t *out, int take, int64_t timeout_ns) {   /* ((Triforce) the stage note: stage_of) */
    const int k = timeout_ns != 0 ? stage_of() : -1;
    if (k < 0) return queue_get_body(q, out, take, timeout_ns);
    const int64_t t0 = hos_now_ns();
    const int got = queue_get_body(q, out, take, timeout_ns);
    stage_note(k, hos_now_ns() - t0);
    return got;
}
static int queue_get_body(Obj *q, uint64_t *out, int take, int64_t timeout_ns) {
    int64_t deadline = timeout_ns > 0 ? hos_now_ns() + timeout_ns : 0;
    const int was_set = q->qlen > 0;
    const int chain = timeout_ns != 0 && !was_set && hos_chain_on;   /* ((Triforce) HOS_CHAIN) */
    if (chain) hos_chain_note(HOS_CHAIN_WAIT, q->key, 0);
    if (timeout_ns != 0) spin_until_set(q, &q->qlen);
    int slept = 0;
    AcquireSRWLockExclusive(&q->lk);
    const int spun = !was_set && q->qlen;
    while (!q->qlen) {
        if (timeout_ns == 0 || (timeout_ns > 0 && !wait_until(q, deadline))) {
            ReleaseSRWLockExclusive(&q->lk);
            if (chain) hos_chain_note(HOS_CHAIN_WOKE, q->key, 0);
            return 0;
        }
        if (timeout_ns < 0) obj_sleep(q, INFINITE);
        slept = 1;
    }
    if (timeout_ns != 0 && wake_lat_on()) wake_lat_note(slept ? 2 : spun ? 1 : 0, slept ? hos_now_ns() - q->sig_ns : 0);
    *out = q->q[q->qhead];
    if (take) {
        q->qhead = (q->qhead + 1) % q->qcap;
        q->qlen--;
    }
    ReleaseSRWLockExclusive(&q->lk);
    if (chain) hos_chain_note(HOS_CHAIN_WOKE, q->key, 0);
    if (take) {
        WakeAllConditionVariable(&q->cv);
        poke_multiwait(q);
    }
    return 1;
}

HLE(_ZN2nn2os22InitializeMessageQueueEPNS0_16MessageQueueTypeEPmm) { queue_init(ARG(0), (int)ARG(2)); }
HLE(_ZN2nn2os20FinalizeMessageQueueEPNS0_16MessageQueueTypeE) { drop(ARG(0)); }
HLE(_ZN2nn2os16SendMessageQueueEPNS0_16MessageQueueTypeEm) { queue_put(obj(ARG(0), K_QUEUE), ARG(1), 0, 0); }
HLE(_ZN2nn2os19ReceiveMessageQueueEPmPNS0_16MessageQueueTypeE) {
    uint64_t v;
    queue_get(obj(ARG(1), K_QUEUE), &v, 1, -1);
    G64(ARG(0)) = v;
}

HLE(_ZN2nn2os27InitializeLightMessageQueueEPNS0_21LightMessageQueueTypeEPmm) { queue_init(ARG(0), (int)ARG(2)); }
HLE(_ZN2nn2os25FinalizeLightMessageQueueEPNS0_21LightMessageQueueTypeE) { drop(ARG(0)); }
HLE(_ZN2nn2os21SendLightMessageQueueEPNS0_21LightMessageQueueTypeEm) { queue_put(obj(ARG(0), K_QUEUE), ARG(1), 0, 0); }
HLE(_ZN2nn2os24TrySendLightMessageQueueEPNS0_21LightMessageQueueTypeEm) { RET(queue_put(obj(ARG(0), K_QUEUE), ARG(1), 0, 1)); }
HLE(_ZN2nn2os20JamLightMessageQueueEPNS0_21LightMessageQueueTypeEm) { queue_put(obj(ARG(0), K_QUEUE), ARG(1), 1, 0); }
HLE(_ZN2nn2os23TryJamLightMessageQueueEPNS0_21LightMessageQueueTypeEm) { RET(queue_put(obj(ARG(0), K_QUEUE), ARG(1), 1, 1)); }
HLE(_ZN2nn2os24ReceiveLightMessageQueueEPmPNS0_21LightMessageQueueTypeE) {
    uint64_t v;
    queue_get(obj(ARG(1), K_QUEUE), &v, 1, -1);
    G64(ARG(0)) = v;
    {   /* (Triforce, 11-14) HOS_FT: a message taken (whose queue it is) */
        int hos_ft_on(void);
        double hos_ft_ms(void);
        if (hos_ft_on()) hos_log("ft %.3f got queue %#llx value %#llx", hos_ft_ms(), (unsigned long long)ARG(1), (unsigned long long)v);
    }
}
HLE(_ZN2nn2os27TryReceiveLightMessageQueueEPmPNS0_21LightMessageQueueTypeE) {
    uint64_t v;
    int ok = queue_get(obj(ARG(1), K_QUEUE), &v, 1, 0);
    if (ok) G64(ARG(0)) = v;
    RET(ok);
}
HLE(_ZN2nn2os24TryPeekLightMessageQueueEPmPKNS0_21LightMessageQueueTypeE) {
    uint64_t v;
    int ok = queue_get(obj(ARG(1), K_QUEUE), &v, 0, 0);
    if (ok) G64(ARG(0)) = v;
    RET(ok);
}
HLE(_ZN2nn2os26TimedPeekLightMessageQueueEPmPKNS0_21LightMessageQueueTypeENS_8TimeSpanE) {
    uint64_t v;
    int64_t t = (int64_t)ARG(2);
    int ok = queue_get(obj(ARG(1), K_QUEUE), &v, 0, t > 0 ? t : 0);
    if (ok) G64(ARG(0)) = v;
    RET(ok);
}

/* ---- reader/writer locks: the write owner may also take read locks and relock for write --------------------- */
static void rw_read(Obj *l) {
    HosThread *self = hos_self();
    AcquireSRWLockExclusive(&l->lk);
    while (l->owner && l->owner != self) obj_sleep(l, INFINITE);
    l->readers++;
    ReleaseSRWLockExclusive(&l->lk);
}
static int rw_try_read(Obj *l) {
    HosThread *self = hos_self();
    AcquireSRWLockExclusive(&l->lk);
    int ok = !l->owner || l->owner == self;
    if (ok) l->readers++;
    ReleaseSRWLockExclusive(&l->lk);
    return ok;
}
static void rw_unread(Obj *l) {
    AcquireSRWLockExclusive(&l->lk);
    if (l->readers > 0) l->readers--;
    ReleaseSRWLockExclusive(&l->lk);
    WakeAllConditionVariable(&l->cv);
}
static int rw_write(Obj *l, int try_only) {
    HosThread *self = hos_self();
    AcquireSRWLockExclusive(&l->lk);
    if (l->owner == self) { l->count++; ReleaseSRWLockExclusive(&l->lk); return 1; }
    while (l->owner || l->readers) {
        if (try_only) { ReleaseSRWLockExclusive(&l->lk); return 0; }
        obj_sleep(l, INFINITE);
    }
    l->owner = self;
    l->count = 1;
    ReleaseSRWLockExclusive(&l->lk);
    return 1;
}
static void rw_unwrite(Obj *l) {
    AcquireSRWLockExclusive(&l->lk);
    if (l->owner == hos_self() && --l->count == 0) l->owner = NULL;
    ReleaseSRWLockExclusive(&l->lk);
    WakeAllConditionVariable(&l->cv);
}
HLE(_ZN2nn2os26InitializeReaderWriterLockEPNS0_20ReaderWriterLockTypeE) { fresh(ARG(0), K_RWLOCK); }
HLE(_ZN2nn2os24FinalizeReaderWriterLockEPNS0_20ReaderWriterLockTypeE) { drop(ARG(0)); }
HLE(_ZN2nn2os15AcquireReadLockEPNS0_20ReaderWriterLockTypeE) { rw_read(obj(ARG(0), K_RWLOCK)); }
HLE(_ZN2nn2os18TryAcquireReadLockEPNS0_20ReaderWriterLockTypeE) { RET(rw_try_read(obj(ARG(0), K_RWLOCK))); }
HLE(_ZN2nn2os15ReleaseReadLockEPNS0_20ReaderWriterLockTypeE) { rw_unread(obj(ARG(0), K_RWLOCK)); }
HLE(_ZN2nn2os16AcquireWriteLockEPNS0_20ReaderWriterLockTypeE) { rw_write(obj(ARG(0), K_RWLOCK), 0); }
HLE(_ZN2nn2os19TryAcquireWriteLockEPNS0_20ReaderWriterLockTypeE) { RET(rw_write(obj(ARG(0), K_RWLOCK), 1)); }
HLE(_ZN2nn2os16ReleaseWriteLockEPNS0_20ReaderWriterLockTypeE) { rw_unwrite(obj(ARG(0), K_RWLOCK)); }
HLE(_ZN2nn2os30IsWriteLockHeldByCurrentThreadEPKNS0_20ReaderWriterLockTypeE) { RET(obj(ARG(0), K_RWLOCK)->owner == hos_self()); }

/* ---- multi-wait: holders over events, timers, threads, semaphores, queues; WaitAny returns the first ready one -- */
enum { H_EVENT, H_TIMER, H_THREAD, H_SEMA, H_QUEUE_NOT_EMPTY, H_QUEUE_NOT_FULL, H_NATIVE };
static void holder(Ctx *c, int what) {
    Obj *h = fresh(ARG(0), K_HOLDER);
    h->event = ARG(1);
    h->sem_max = what;   /* the kind of object watched (Obj fields reused: a holder has no semaphore) */
}
/* Ready now? ((Triforce, 12-05) An event's signal is left set, as Horizon's WaitAny leaves it (event_peek; HOS_MW_TAKE=1: an
   auto-clear one taken, as before). */
/* (under mw_lock: lookups without the vcore checkpoint, obj_nockpt) */
static int holder_ready(Obj *h) {
    switch (h->sem_max) {
    case H_EVENT: return event_peek(obj_nockpt(h->event, K_EVENT));
    case H_TIMER: { Obj *t = obj_nockpt(h->event, K_TIMER); return t->due_ns && hos_now_ns() >= t->due_ns; }
    case H_THREAD: return 0;   /* thread exit is not tracked as an object yet */
    case H_SEMA: { Obj *s = obj_nockpt(h->event, K_SEMA); return s->sem > 0; }
    case H_QUEUE_NOT_EMPTY: { Obj *q = obj_nockpt(h->event, K_QUEUE); return q->qlen > 0; }
    case H_QUEUE_NOT_FULL: { Obj *q = obj_nockpt(h->event, K_QUEUE); return q->qlen < q->qcap; }
    default: return 0;         /* native handles: never, without a kernel behind them */
    }
}
/* The guest address a holder watches, whose changes poke WaitAny (poke_multiwait); 0: threads and native handles, never
   ready. The address alone: no object lookup (Unlink runs at teardown, often after the object was finalized) */
static uint64_t holder_watch(const Obj *h) {
    return h->sem_max == H_THREAD || h->sem_max == H_NATIVE ? 0 : h->event;
}
HLE(_ZN2nn2os19InitializeMultiWaitEPNS0_13MultiWaitTypeE) { fresh(ARG(0), K_MULTIWAIT); }
HLE(_ZN2nn2os17FinalizeMultiWaitEPNS0_13MultiWaitTypeE) { drop(ARG(0)); }
HLE(_ZN2nn2os25InitializeMultiWaitHolderEPNS0_19MultiWaitHolderTypeEPNS0_9EventTypeE) { holder(c, H_EVENT); }
HLE(_ZN2nn2os25InitializeMultiWaitHolderEPNS0_19MultiWaitHolderTypeEPNS0_15SystemEventTypeE) { holder(c, H_EVENT); }
HLE(_ZN2nn2os25InitializeMultiWaitHolderEPNS0_19MultiWaitHolderTypeEPNS0_14TimerEventTypeE) { holder(c, H_TIMER); }
HLE(_ZN2nn2os25InitializeMultiWaitHolderEPNS0_19MultiWaitHolderTypeEPNS0_10ThreadTypeE) { holder(c, H_THREAD); }
HLE(_ZN2nn2os25InitializeMultiWaitHolderEPNS0_19MultiWaitHolderTypeEPNS0_13SemaphoreTypeE) { holder(c, H_SEMA); }
HLE(_ZN2nn2os25InitializeMultiWaitHolderEPNS0_19MultiWaitHolderTypeEPNS0_16MessageQueueTypeENS0_20MessageQueueWaitTypeE) {
    holder(c, (int)ARG(2) == 0 ? H_QUEUE_NOT_FULL : H_QUEUE_NOT_EMPTY);   /* MessageQueueWaitType: ForNotFull = 0 (assumed) */
}
HLE(_ZN2nn2os25InitializeMultiWaitHolderEPNS0_19MultiWaitHolderTypeEj) { holder(c, H_NATIVE); }
HLE(_ZN2nn2os26SetMultiWaitHolderUserDataEPNS0_19MultiWaitHolderTypeEm) { obj(ARG(0), K_HOLDER)->period_ns = (int64_t)ARG(1); }
HLE(_ZN2nn2os26GetMultiWaitHolderUserDataEPKNS0_19MultiWaitHolderTypeE) { RET(obj(ARG(0), K_HOLDER)->period_ns); }
HLE(_ZN2nn2os23FinalizeMultiWaitHolderEPNS0_19MultiWaitHolderTypeE) { drop(ARG(0)); }
HLE(_ZN2nn2os19LinkMultiWaitHolderEPNS0_13MultiWaitTypeEPNS0_19MultiWaitHolderTypeE) {
    Obj *mw = obj(ARG(0), K_MULTIWAIT), *h = obj(ARG(1), K_HOLDER);
    AcquireSRWLockExclusive(&mw_lock);
    if (mw->nlinks == mw->caplinks) {
        mw->caplinks = mw->caplinks ? mw->caplinks * 2 : 8;
        mw->links = (Obj **)realloc(mw->links, mw->caplinks * sizeof *mw->links);
    }
    mw->links[mw->nlinks++] = h;
    h->mw = mw;
    if (holder_watch(h)) mw_watch_add_locked(holder_watch(h));
    ReleaseSRWLockExclusive(&mw_lock);
}
HLE(_ZN2nn2os21UnlinkMultiWaitHolderEPNS0_19MultiWaitHolderTypeE) {
    Obj *h = obj(ARG(0), K_HOLDER), *mw = h->mw;
    AcquireSRWLockExclusive(&mw_lock);
    if (mw) {
        for (int i = 0; i < mw->nlinks; i++)
            if (mw->links[i] == h) { mw->links[i] = mw->links[--mw->nlinks]; break; }
        if (holder_watch(h)) mw_watch_remove_locked(holder_watch(h));
    }
    h->mw = NULL;
    ReleaseSRWLockExclusive(&mw_lock);
}
/* WaitAny / TimedWaitAny / TryWaitAny -> the first ready holder, or 0. timeout_ns: < 0 forever, 0 try.
   Events signaled through event_signal poke mw_cv; everything else is re-checked every 5 ms. */
static uint64_t wait_any(uint64_t multiwait, int64_t timeout_ns) {
    Obj *mw = obj(multiwait, K_MULTIWAIT);
    mw_take_read();   /* ((Triforce, 12-05) HOS_MW_TAKE, before mw_lock: its log line */
    int64_t deadline = timeout_ns > 0 ? hos_now_ns() + timeout_ns : 0;
    const int chain = timeout_ns != 0 && hos_chain_on;   /* ((Triforce) HOS_CHAIN; outside mw_lock) */
    if (chain) hos_chain_note(HOS_CHAIN_WAIT, multiwait, 0);
    if (timeout_ns) hos_wait_note("a multi-wait (WaitAny)", multiwait);   /* ((Triforce, 12-05) the stall reports; outside mw_lock */
    (void)event_atomic();   /* ((Triforce, 12-04) the switch read before the scan, which reads it as it stands (event_peek): a
                               WaitAny before the process's first event call took the locked way while signals took the other */
    AcquireSRWLockExclusive(&mw_lock);
    InterlockedIncrement(&mw_waiting);
    uint64_t found = 0, found_watch = 0;
    for (;;) {
        int64_t wake = deadline ? deadline : INT64_MAX;
        for (int i = 0; i < mw->nlinks && !found; i++) {
            if (holder_ready(mw->links[i])) found = mw->links[i]->key, found_watch = holder_watch(mw->links[i]);
            else if (mw->links[i]->sem_max == H_TIMER) {
                const int64_t due = obj_nockpt(mw->links[i]->event, K_TIMER)->due_ns;
                if (due && due < wake) wake = due;
            }
        }
        if (found) break;
        const int64_t now = hos_now_ns();
        if (timeout_ns == 0 || (timeout_ns > 0 && now >= deadline)) break;
        const int64_t left = wake - now;
        hos_cv_sleep(&mw_cv, &mw_lock, left < 1000000 ? 1 : left < 5000000 ? (DWORD)((left + 999999) / 1000000) : 5);
    }
    InterlockedDecrement(&mw_waiting);
    ReleaseSRWLockExclusive(&mw_lock);
    if (timeout_ns) hos_wait_note(NULL, 0);
    if (chain) hos_chain_note(HOS_CHAIN_WOKE, found_watch ? found_watch : multiwait, 0);   /* (the object that ended it) */
    return found;
}
HLE(_ZN2nn2os7WaitAnyEPNS0_13MultiWaitTypeE) { RET(wait_any(ARG(0), -1)); }
HLE(_ZN2nn2os12TimedWaitAnyEPNS0_13MultiWaitTypeENS_8TimeSpanE) { RET(wait_any(ARG(0), (int64_t)ARG(1) > 0 ? (int64_t)ARG(1) : 0)); }
HLE(_ZN2nn2os10TryWaitAnyEPNS0_13MultiWaitTypeE) { RET(wait_any(ARG(0), 0)); }
HLE(_ZN2nn2os24UnlinkAllMultiWaitHolderEPNS0_13MultiWaitTypeE) {
    Obj *mw = obj(ARG(0), K_MULTIWAIT);
    AcquireSRWLockExclusive(&mw_lock);
    for (int i = 0; i < mw->nlinks; i++) {
        if (holder_watch(mw->links[i])) mw_watch_remove_locked(holder_watch(mw->links[i]));
        mw->links[i]->mw = NULL;
    }
    mw->nlinks = 0;
    ReleaseSRWLockExclusive(&mw_lock);
}
HLE(_ZN2nn2os22MoveAllMultiWaitHolderEPNS0_13MultiWaitTypeES2_) {
    Obj *to = obj(ARG(0), K_MULTIWAIT), *from = obj(ARG(1), K_MULTIWAIT);
    AcquireSRWLockExclusive(&mw_lock);
    for (int i = 0; i < from->nlinks; i++) {
        if (to->nlinks == to->caplinks) {
            to->caplinks = to->caplinks ? to->caplinks * 2 : 8;
            to->links = (Obj **)realloc(to->links, to->caplinks * sizeof *to->links);
        }
        to->links[to->nlinks++] = from->links[i];
        from->links[i]->mw = to;
    }
    from->nlinks = 0;
    ReleaseSRWLockExclusive(&mw_lock);
}

/* ---- system events made by the SDK itself (the game's come from other HLE APIs) ------------------------------- */
/* CreateSystemEvent(SystemEventType*, EventClearMode, bool interProcess) -> Result */
HLE(_ZN2nn2os17CreateSystemEventEPNS0_15SystemEventTypeENS0_14EventClearModeEb) { event_init(ARG(0), 0, (int)ARG(1)); RET(0); }
HLE(_ZN2nn2os17SignalSystemEventEPNS0_15SystemEventTypeE) { event_signal(obj(ARG(0), K_EVENT)); }
HLE(_ZN2nn2os20TimedWaitSystemEventEPNS0_15SystemEventTypeENS_8TimeSpanE) {
    RET(logged_wait(c, obj(ARG(0), K_EVENT), (int64_t)ARG(1) > 0 ? (int64_t)ARG(1) : 1, (int64_t)ARG(1) <= 0, "system timed"));
}
/* Attaching kernel handles: without a kernel nothing ever signals them, which is what an idle device would do. */
HLE(_ZN2nn2os33AttachReadableHandleToSystemEventEPNS0_15SystemEventTypeEjbNS0_14EventClearModeE) { event_init(ARG(0), 0, (int)ARG(3)); }
HLE(_ZN2nn2os33AttachWritableHandleToSystemEventEPNS0_15SystemEventTypeEjbNS0_14EventClearModeE) { event_init(ARG(0), 0, (int)ARG(3)); }
HLE(_ZN2nn2os17AttachSystemEventEPNS0_15SystemEventTypeEjbjbNS0_14EventClearModeE) { event_init(ARG(0), 0, (int)ARG(5)); }
HLE(_ZN2nn2os33DetachReadableHandleOfSystemEventEPNS0_15SystemEventTypeE) { RET(0xFFFF0001u); }
HLE(_ZN2nn2os33DetachWritableHandleOfSystemEventEPNS0_15SystemEventTypeE) { RET(0xFFFF0002u); }
HLE(_ZN2nn2os30GetReadableHandleOfSystemEventEPKNS0_15SystemEventTypeE) { RET(0xFFFF0001u); }
HLE(_ZN2nn2os30GetWritableHandleOfSystemEventEPKNS0_15SystemEventTypeE) { RET(0xFFFF0002u); }
/* nn::os::SystemEvent: the C++ wrapper holds a SystemEventType at offset 0 */
HLE(_ZN2nn2os11SystemEventC2ENS0_14EventClearModeEb) { event_init(ARG(0), 0, (int)ARG(1)); }
HLE(_ZN2nn2os11SystemEventD2Ev) { drop(ARG(0)); }

/* ---- the remaining waits on the HLE's objects ----------------------------------------------------------------- */
HLE(_ZN2nn2os9WaitEventEPNS0_9EventTypeE) { event_wait(obj(ARG(0), K_EVENT), 0, 0); }
HLE(_ZN2nn2os12TryWaitEventEPNS0_9EventTypeE) { RET(event_wait(obj(ARG(0), K_EVENT), 0, 1)); }
HLE(_ZN2nn2os14TimedWaitEventEPNS0_9EventTypeENS_8TimeSpanE) {
    RET(event_wait(obj(ARG(0), K_EVENT), (int64_t)ARG(1) > 0 ? (int64_t)ARG(1) : 1, (int64_t)ARG(1) <= 0));
}
HLE(_ZN2nn2os17TryWaitLightEventEPNS0_14LightEventTypeE) { RET(event_wait(obj(ARG(0), K_EVENT), 0, 1)); }
HLE(_ZN2nn2os17TryWaitTimerEventEPNS0_14TimerEventTypeE) {
    Obj *t = obj(ARG(0), K_TIMER);
    int64_t now = hos_now_ns();
    AcquireSRWLockExclusive(&t->lk);
    int ready = t->due_ns && now >= t->due_ns;
    if (ready && t->period_ns > 0) while (t->due_ns <= now) t->due_ns += t->period_ns;
    ReleaseSRWLockExclusive(&t->lk);
    RET(ready);
}
/* TimedWaitConditionVariable(cv, mutex, TimeSpan) -> ConditionVariableStatus (0 timeout, 1 no timeout) */
HLE(_ZN2nn2os26TimedWaitConditionVariableEPNS0_21ConditionVariableTypeEPNS0_9MutexTypeENS_8TimeSpanE) {
    Obj *cv = obj(ARG(0), K_COND), *m = obj(ARG(1), K_MUTEX);
    int64_t deadline = hos_now_ns() + ((int64_t)ARG(2) > 0 ? (int64_t)ARG(2) : 0);
    cv_count_in(cv);
    AcquireSRWLockExclusive(&cv->lk);
    uint64_t gen = cv->gen;
    cv_enter(cv, m);
    const int count = mutex_release_all(m);
    int signaled = 1;
    HOS_CHAIN(HOS_CHAIN_WAIT, cv->key);
    while (cv->gen == gen) {
        if (!wait_until(cv, deadline) || hos_now_ns() >= deadline) { signaled = cv->gen != gen; break; }
    }
    const int owed = cv_leave(cv, m);
    ReleaseSRWLockExclusive(&cv->lk);
    HOS_CHAIN(HOS_CHAIN_WOKE, cv->key);
    mutex_lock_owed(m, ARG(1), owed, c);
    m->count = count;
    RET(signaled);
}

/* ---- (mkw-recomp) MKW's SDK: the variants TOTK never called. Every call on an object the HLE made must reach the
   HLE: one left to the lifted SDK writes the SDK's own structure and never wakes an HLE waiter (the loader threads
   slept forever on ReceiveMessageQueue while the game posted their work with TrySendMessageQueue). ---------------- */
HLE(_ZN2nn2os19TrySendMessageQueueEPNS0_16MessageQueueTypeEm) { RET(queue_put(obj(ARG(0), K_QUEUE), ARG(1), 0, 1)); }
HLE(_ZN2nn2os15JamMessageQueueEPNS0_16MessageQueueTypeEm) { queue_put(obj(ARG(0), K_QUEUE), ARG(1), 1, 0); }
HLE(_ZN2nn2os18TryJamMessageQueueEPNS0_16MessageQueueTypeEm) { RET(queue_put(obj(ARG(0), K_QUEUE), ARG(1), 1, 1)); }
HLE(_ZN2nn2os22TryReceiveMessageQueueEPmPNS0_16MessageQueueTypeE) {
    uint64_t v;
    const int ok = queue_get(obj(ARG(1), K_QUEUE), &v, 1, 0);
    if (ok) G64(ARG(0)) = v;
    RET(ok);
}
/* ReleaseSemaphore(SemaphoreType*): the Switch 2 SDK's form without a count */
HLE(_ZN2nn2os16ReleaseSemaphoreEPNS0_13SemaphoreTypeE) { sema_release(obj(ARG(0), K_SEMA), 1); }
HLE(_ZN2nn2os19TryAcquireSemaphoreEPNS0_13SemaphoreTypeE) {
    Obj *s = obj(ARG(0), K_SEMA);
    AcquireSRWLockExclusive(&s->lk);
    const int ok = s->sem > 0;
    if (ok) s->sem--;
    ReleaseSRWLockExclusive(&s->lk);
    RET(ok);
}
/* StartOneShotTimerEvent(TimerEventType*, TimeSpan): a periodic timer without a period */
HLE(_ZN2nn2os22StartOneShotTimerEventEPNS0_14TimerEventTypeENS_8TimeSpanE) {
    Obj *t = obj(ARG(0), K_TIMER);
    AcquireSRWLockExclusive(&t->lk);
    t->due_ns = hos_now_ns() + (int64_t)ARG(1);
    t->period_ns = 0;
    t->signaled = 0;
    ReleaseSRWLockExclusive(&t->lk);
    WakeAllConditionVariable(&t->cv);
    poke_multiwait(t);
}
/* GenerateRandomBytes(void*, size_t) */
HLE(_ZN2nn2os19GenerateRandomBytesEPvm) {
    uint8_t *p = (uint8_t *)hos_guest_range(ARG(0), ARG(1));   /* ((Triforce) the whole buffer in guest memory) */
    if (!p) return;
    static volatile LONG64 state = 0x9E3779B97F4A7C15LL;
    for (uint64_t i = 0; i < ARG(1); i++) {
        const uint64_t x = (uint64_t)InterlockedAdd64(&state, 0x9E3779B97F4A7C15LL);
        p[i] = (uint8_t)((x ^ (x >> 29) ^ (x >> 47)) * 0xBF58476D1CE4E5B9ULL >> 56);
    }
}
