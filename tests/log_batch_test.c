/* The host's log writer (host/hos_thread.c, the Windows queue, log_main and log_flush) extracted unmodified, with the CRT
   stream calls as spies: what goes out, in how many writes, and when. Real threads, SRW locks and condition variables.
   ((Triforce, 12-08) and the lock calls gated in the order case, the writer's start, its handle and its wakes counted) */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static SRWLOCK spy_lock = SRWLOCK_INIT;
static char out[1 << 20];
static size_t out_len;
static volatile LONG writes;

static void spy_append(const void *p, size_t n) {
    AcquireSRWLockExclusive(&spy_lock);
    if (out_len + n <= sizeof out) memcpy(out + out_len, p, n), out_len += n;
    ReleaseSRWLockExclusive(&spy_lock);
    InterlockedIncrement(&writes);
}
__attribute__((unused)) static int spy_fputs(const char *s, FILE *f) {
    (void)f;
    spy_append(s, strlen(s));
    return 0;
}
__attribute__((unused)) static size_t spy_fwrite(const void *p, size_t size, size_t n, FILE *f) {
    (void)f;
    spy_append(p, size * n);
    return n;
}
__attribute__((unused)) static int spy_fflush(FILE *f) {
    (void)f;
    return 0;
}
static size_t out_size(void) {
    AcquireSRWLockExclusive(&spy_lock);
    const size_t n = out_len;
    ReleaseSRWLockExclusive(&spy_lock);
    return n;
}

/* ((Triforce, 12-08) the order case's gates: a flush that holds the write lock asks for the queue's lock only once the writer,
   between its batch's wait and its write, has asked for the write lock: the one interleaving where two lock orders hang. The
   writer is any thread but the flusher that takes the write lock) */
static _Thread_local int is_flusher;
static LONG gate_armed, writer_at, flusher_has;
static void gate_wait(LONG *flag) {   /* (at most 5 s: past that the other side is not coming) */
    for (int i = 0; i < 5000 && !__atomic_load_n(flag, __ATOMIC_ACQUIRE); i++) Sleep(1);
}
static void gated_acquire(SRWLOCK *l, int write_lock) {
    const int armed = __atomic_load_n(&gate_armed, __ATOMIC_ACQUIRE);
    if (armed && write_lock && !is_flusher) {
        __atomic_store_n(&writer_at, 1, __ATOMIC_RELEASE);
        gate_wait(&flusher_has);
    } else if (armed && !write_lock && is_flusher && __atomic_load_n(&flusher_has, __ATOMIC_ACQUIRE)) {
        gate_wait(&writer_at);
        __atomic_store_n(&gate_armed, 0, __ATOMIC_RELEASE);
    }
    AcquireSRWLockExclusive(l);
    if (armed && write_lock && is_flusher) __atomic_store_n(&flusher_has, 1, __ATOMIC_RELEASE);
}
/* (the writer's start held until the env case lets it go; its handle, which the block closes; and its wakes) */
static LONG hold_writer, writer_go, writer_closed, wakes;
static LPTHREAD_START_ROUTINE held_fn;
static void *held_arg;
static HANDLE writer_handle;
static DWORD WINAPI held_start(void *p) {
    (void)p;
    while (!__atomic_load_n(&writer_go, __ATOMIC_ACQUIRE)) Sleep(1);
    return held_fn(held_arg);
}
__attribute__((unused)) static HANDLE spy_CreateThread(void *attr, SIZE_T stack, LPTHREAD_START_ROUTINE fn, void *arg,
                                                       DWORD flags, DWORD *id) {
    if (__atomic_load_n(&hold_writer, __ATOMIC_ACQUIRE)) held_fn = fn, held_arg = arg, fn = held_start, arg = NULL;
    writer_handle = CreateThread(attr, stack, fn, arg, flags, id);
    return writer_handle;
}
__attribute__((unused)) static BOOL spy_CloseHandle(HANDLE h) {
    if (h && h == writer_handle) __atomic_store_n(&writer_closed, 1, __ATOMIC_RELEASE);
    return CloseHandle(h);
}
__attribute__((unused)) static void spy_WakeConditionVariable(CONDITION_VARIABLE *cv) {
    __atomic_add_fetch(&wakes, 1, __ATOMIC_ACQ_REL);
    WakeConditionVariable(cv);
}

#define fputs spy_fputs
#define fwrite spy_fwrite
#define fflush spy_fflush
#define AcquireSRWLockExclusive(l) gated_acquire((l), (l) == &log_write_lock)
#define CreateThread spy_CreateThread
#define CloseHandle spy_CloseHandle
#define WakeConditionVariable spy_WakeConditionVariable
/* (log_main is a thread that never returns: its for (;;) has no return after it. GCC's C front end warns for a static function
   with no return statement at all, whatever its loop; clang, which builds the game, does not) */
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wreturn-type"
/* ACTUAL_LOG */
#pragma GCC diagnostic pop
#undef WakeConditionVariable
#undef CloseHandle
#undef CreateThread
#undef AcquireSRWLockExclusive
#undef fflush
#undef fwrite
#undef fputs

#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #c); return 1; } } while (0)

static char expect[1 << 20];
static size_t expect_len;
static int queue(int i) {
    char line[64];
    const int n = snprintf(line, sizeof line, "[hos test] line %d\n", i);
    memcpy(expect + expect_len, line, (size_t)n);
    expect_len += (size_t)n;
    return log_queue(line);
}
static int wait_for(size_t n, DWORD ms) {
    const ULONGLONG end = GetTickCount64() + ms;
    while (out_size() < n && GetTickCount64() < end) Sleep(1);
    return out_size() >= n;
}
static int same(void) {
    return out_size() == expect_len && memcmp(out, expect, expect_len) == 0;
}
static DWORD WINAPI watchdog(void *p) {   /* (a case that hangs fails at 10 s instead of holding the run) */
    (void)p;
    Sleep(10000);
    fprintf(stderr, "FAIL: hung (the writer and a flush each holding the lock the other wants)\n");
    ExitProcess(3);
}
static void set_env(const char *name, const char *value) { _putenv_s(name, value ? value : ""); }   /* (NULL: unset) */
static DWORD WINAPI late_producer(void *p) {   /* (a line logged after the last flush took its batch) */
    (void)p;
    log_queue("[hos test] late\n");
    return 0;
}

static int run(const char *name) {
    if (!strcmp(name, "batch")) {   /* (HOS_LOG_BATCH_MS=1000: the lines of that time in one write) */
        CHECK(queue(0));
        Sleep(20);
        for (int i = 1; i < 50; i++) CHECK(queue(i));
        Sleep(100);
        CHECK(out_size() == 0);   /* (still waiting for more) */
        CHECK(wait_for(expect_len, 4000) && same());
        CHECK(writes == 1);
        Sleep(400);
        CHECK(queue(50));   /* (the next batch: the writer back to waiting for a line) */
        CHECK(wait_for(expect_len, 4000) && same() && writes == 2);
    } else if (!strcmp(name, "default")) {   /* (no setting: a line waits its 250 ms, then goes out) */
        const ULONGLONG t0 = GetTickCount64();
        CHECK(queue(0));
        CHECK(wait_for(expect_len, 3000) && same());
        CHECK(GetTickCount64() - t0 >= 200);   /* (GetTickCount64 steps in 10-16 ms) */
    } else if (!strcmp(name, "off")) {   /* (HOS_LOG_BATCH_MS=0: each wake's lines at once, as before) */
        const ULONGLONG t0 = GetTickCount64();
        CHECK(queue(0));
        CHECK(wait_for(expect_len, 3000) && same());
        CHECK(GetTickCount64() - t0 < 200);
    } else if (!strcmp(name, "burst")) {   /* (HOS_LOG_BATCH_MS=2000: a queue half full goes out without the wait) */
        size_t half = 0;
        for (int i = 0; i < 1500; i++) {
            CHECK(queue(i));   /* (every line queued: none written by this thread) */
            if (i == 1023) half = expect_len;
        }
        CHECK(wait_for(half, 1000));
        CHECK(wait_for(expect_len, 4000) && same());
    } else if (!strcmp(name, "flush")) {   /* (HOS_LOG_BATCH_MS=2000: a way out writes what waits, once) */
        for (int i = 0; i < 10; i++) CHECK(queue(i));
        Sleep(50);
        CHECK(out_size() == 0);
        log_flush();   /* (as atexit, hos_fatal and the window's close do) */
        CHECK(same());
        Sleep(2500);   /* (the writer's wait ends with nothing left to write) */
        CHECK(same());
    } else if (!strcmp(name, "order")) {   /* ((Triforce, 12-08) HOS_LOG_BATCH_MS=0: a flush holds the write lock as the writer
                                              goes for it with a batch: no hang, every line once) */
        CHECK(CreateThread(NULL, 0, watchdog, NULL, 0, NULL));
        is_flusher = 1;
        __atomic_store_n(&gate_armed, 1, __ATOMIC_RELEASE);
        CHECK(queue(0));
        log_flush();
        CHECK(__atomic_load_n(&writer_at, __ATOMIC_ACQUIRE) && __atomic_load_n(&flusher_has, __ATOMIC_ACQUIRE));   /* (it did interleave) */
        Sleep(50);   /* (the writer's turn after the flush: nothing left) */
        CHECK(same());
    } else if (!strcmp(name, "parse")) {   /* ((Triforce, 12-08) HOS_LOG_BATCH_MS as read: 250 unset, empty or not a number; 0 to 2000 else) */
        static const struct { const char *value; DWORD ms; } want[] = {
            {NULL, 250}, {"", 250}, {"abc", 250}, {"300", 300}, {"-5", 0}, {"0", 0},
            {"4294967297", 2000},   /* (a 1 through int on Linux) */
            {"99999999999999999999999", 2000}, {"-99999999999999999999999", 0},
        };
        for (size_t i = 0; i < sizeof want / sizeof want[0]; i++) {
            set_env("HOS_LOG_BATCH_MS", want[i].value);
            if (log_batch_ms() != want[i].ms) {
                fprintf(stderr, "FAIL: HOS_LOG_BATCH_MS=%s read as %lu, not %lu\n", want[i].value ? want[i].value : "(unset)",
                        (unsigned long)log_batch_ms(), (unsigned long)want[i].ms);
                return 1;
            }
        }
    } else if (!strcmp(name, "wakes")) {   /* ((Triforce, 12-08) HOS_LOG_BATCH_MS=2000: one wake for a batch's start, one for half full) */
        for (int i = 0; i < 100; i++) CHECK(queue(i));
        CHECK(__atomic_load_n(&wakes, __ATOMIC_ACQUIRE) == 1 && out_size() == 0);
        for (int i = 100; i < 1100; i++) CHECK(queue(i));
        CHECK(wait_for(expect_len, 4000) && same());   /* (the 1 024th line's wake ended the wait: the rest came in a batch after it) */
        const LONG n = __atomic_load_n(&wakes, __ATOMIC_ACQUIRE);
        CHECK(n == 2 || n == 3);   /* (and the first line after it, if the writer had taken the batch by then) */
    } else if (!strcmp(name, "env")) {   /* ((Triforce, 12-08) HOS_LOG_BATCH_MS=2000 when the queue starts, 0 by the time its writer runs) */
        __atomic_store_n(&hold_writer, 1, __ATOMIC_RELEASE);
        CHECK(queue(0));
        set_env("HOS_LOG_BATCH_MS", "0");   /* (as game_main's setenv may, once the first line has started the writer) */
        __atomic_store_n(&writer_go, 1, __ATOMIC_RELEASE);
        Sleep(500);
        CHECK(out_size() == 0);   /* (the 2 s read as the queue started) */
        CHECK(wait_for(expect_len, 4000) && same());
        CHECK(__atomic_load_n(&writer_closed, __ATOMIC_ACQUIRE));   /* (the writer's handle, never waited for, closed) */
    } else if (!strcmp(name, "close")) {   /* ((Triforce, 12-08) HOS_LOG_BATCH_MS=2000: the last flush (log_out(1), Linux's
                                              log_close), then a line logged after it: written by its own thread, not left) */
        for (int i = 0; i < 10; i++) CHECK(queue(i));
        log_out(1);
        HANDLE late = CreateThread(NULL, 0, late_producer, NULL, 0, NULL);
        CHECK(late);
        memcpy(expect + expect_len, "[hos test] late\n", 16), expect_len += 16;
        CHECK(WaitForSingleObject(late, INFINITE) == WAIT_OBJECT_0);
        CloseHandle(late);
        AcquireSRWLockExclusive(&log_lock);
        const int left = log_count;
        ReleaseSRWLockExclusive(&log_lock);
        CHECK(left == 0 && same());
    } else {
        CHECK(0);
    }
    printf("PASS: %s\n", name);
    return 0;
}

int main(int argc, char **argv) {
    if (argc != 2) return 2;
    return run(argv[1]);
}
