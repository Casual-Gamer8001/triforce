"""NetPlay's save: a player joining a lobby whose save is behind theirs is made the same as the lobby's (the mirror), and
nothing of their own save past the lobby's reaches it (host/netplay_save.c; no game).

- The harness builds host/netplay_save.c itself against a stand-in for hos.h (guest memory arrays, the game data's Bools, keys
  and a quest made in them, the game's setters as stand-ins whose queue takes 64 changes a frame, the network's calls kept):
  - a mirror that a map's load and its arrival event interrupt still takes everything back (only the passes it runs count:
    in the lab, 12-08, a 5 s clock ran out during a load with 4777 differences left, and they were all told to the lobby as
    progress), and nothing of ours past the lobby's is told;
  - a mirror that cannot take something back (the game refuses it) ends once its passes take nothing more back, holds that
    back (never told while it stays as it is), and lets the hold go once another map's mirror takes it back, so a flag raised
    in play is told again; a quest's step held the same way.
- The sources: the mirror has no wall clock, the holds are let go before anything is told.
"""
import argparse
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

RUN_ALL_ARGS = ["--cc", "gcc"]

ROOT = Path(__file__).resolve().parents[1]
HOST = ROOT / "host"

failures = []


def check(ok, what):
    if not ok:
        failures.append(what)
        print("FAIL:", what)


STUB = r'''
#pragma once
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef struct { uint64_t x[32]; uint32_t vreg[32][4]; } Ctx;
typedef void (*A64Fn)(Ctx *);
#define MAX_PATH 260
/* the guest: the game data's slot's page, and the rest from GUEST_BASE */
#define SLOT_PAGE 0x84c9e000ULL
#define GUEST_BASE 0x80000000ULL
#define GUEST_SIZE 0x400000ULL
static uint8_t guest_mem[GUEST_SIZE], slot_mem[0x1000];
static inline void *GP_(uint64_t a) {
    return a >= SLOT_PAGE && a < SLOT_PAGE + 0x1000 ? (void *)(slot_mem + (a - SLOT_PAGE)) : (void *)(guest_mem + (a - GUEST_BASE));
}
#define GP(a) GP_((uint64_t)(a))
static inline int hos_guest_range(uint64_t a, uint64_t n) {
    return (a >= GUEST_BASE && a + n <= GUEST_BASE + GUEST_SIZE) || (a >= SLOT_PAGE && a + n <= SLOT_PAGE + 0x1000);
}
static int64_t fake_now = 1000000000LL;
static inline int64_t hos_now_ns(void) { return fake_now; }
static char last_log[512];
static int log_on;
static inline void hos_log(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(last_log, sizeof last_log, fmt, ap);
    va_end(ap);
    if (log_on) puts(last_log);
}
A64Fn a64_lookup(uint64_t fn);
'''

PATHS_STUB = r'''
#pragma once
static inline void hos_game_path_a(char *p, size_t n) { snprintf(p, n, "game.exe"); }
'''

HARNESS = r'''
#include "netplay_save.c"

static int failures;
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL %d: %s\n", __LINE__, #x); failures++; } } while (0)

#define GDM 0x80100000ULL
#define BTAB 0x80110000ULL
#define BENT 0x80120000ULL
#define KENT 0x80180000ULL
#define ETAB 0x801a0000ULL
#define EENT 0x801b0000ULL
#define EVALS 0x801c0000ULL
#define ITAB 0x801d0000ULL
#define IENT 0x801e0000ULL
#define PTR 0x80300000ULL
#define NB 2000
#define NK 400
#define TSIZE 4096
#define NSTEPS 30
#define ROOM 64
#define QUEST 0x5000u
static uint32_t bhash(int k) { return 0x1000u + 7u * (uint32_t)k; }
static uint64_t key_of(int k) { return 0x100000000ULL + 13ULL * (uint64_t)k; }
static uint32_t step_hash(int i) { return 0x9000u + (uint32_t)i; }
static void put64(uint64_t a, uint64_t v) { memcpy(GP(a), &v, 8); }
static void put32(uint64_t a, uint32_t v) { memcpy(GP(a), &v, 4); }
static uint32_t get32(uint64_t a) { uint32_t v; memcpy(&v, GP(a), 4); return v; }

/* the game's setters: each queues a change (64 a frame, drained at the frame's end) and is live at once */
static int refuse_bool = -1, refuse_enum;
static void queued(uint64_t at) { put32(at, get32(at) + 1); }
static void bool_set(Ctx *c) {
    queued(c->x[0] + 0x40);
    const int k = (int)(((uint32_t)c->x[2] - 0x1000u) / 7u);
    if (k < 0 || k >= NB || (!c->x[1] && k == refuse_bool)) return;
    uint8_t *b = (uint8_t *)GP(BENT + 0x18ULL * (uint64_t)k + 0x16);
    *b = (uint8_t)((*b & ~1u) | (c->x[1] ? 1u : 0u));
}
static void key_set(Ctx *c) {
    queued(c->x[0] + 0xc78);
    const int k = (int)((c->x[2] - 0x100000000ULL) / 13ULL);
    if (k < 0 || k >= NK) return;
    uint8_t *b = (uint8_t *)GP(KENT + 16ULL * (uint64_t)k + 0xc);
    *b = (uint8_t)((*b & ~1u) | (c->x[1] ? 1u : 0u));
}
static void enum_set(Ctx *c) {
    queued(c->x[0] + ENUMS + 0x40);
    if (!refuse_enum && (uint32_t)c->x[2] == QUEST) put32(EENT + 0x1c, (uint32_t)c->x[1]);
}
static void int_set(Ctx *c) { queued(c->x[0] + INTS + 0x40); }
A64Fn a64_lookup(uint64_t fn) {
    return fn == BOOL_SET ? bool_set : fn == KEY_SET ? key_set : fn == ENUM_SET ? enum_set : fn == INT_SET ? int_set : 0;
}

/* the network: the lobby's save given at ALL, ours told kept */
static int sess, state_now;
static uint8_t lobby_in[64 << 10];
static size_t lobby_n, lobby_at;
static int told_bool[NB], told_key[NK], told_steps, told_step_last;
int hos_netplay_save_session(void) { return sess; }
size_t hos_netplay_save_in(int s, uint8_t *out, size_t cap, int *lost) {
    (void)s;
    *lost = 0;
    const size_t n = lobby_n - lobby_at;
    if (!n || n > cap) return 0;
    memcpy(out, lobby_in + lobby_at, n), lobby_at += n;
    return n;
}
int hos_netplay_save_out(int s, const uint8_t *items, size_t n) {
    (void)s;
    for (size_t at = 0; at < n && np_sv_size(items[at]); at += np_sv_size(items[at])) {
        uint32_t h;
        uint64_t key;
        if (items[at] == NP_SV_FLAG) memcpy(&h, items + at + 1, 4), told_bool[(h - 0x1000u) / 7u]++;
        else if (items[at] == NP_SV_KEY) memcpy(&key, items + at + 1, 8), told_key[(key - 0x100000000ULL) / 13ULL]++;
        else if (items[at] == NP_SV_STEP) told_steps++, told_step_last = items[at + 5];
    }
    return 1;
}
int hos_netplay_save_rules(int s, NpRules *out) { (void)s; memset(out, 0, sizeof *out); return 1; }
void hos_netplay_save_ask(int s) { (void)s; }
void hos_netplay_save_seeded(int s) { (void)s; }
int hos_netplay_save_state(int s) { (void)s; return state_now; }
void hos_netplay_flag_out(const NpFlagEvent *e) { (void)e; }
int hos_netplay_flag_in(NpFlagEvent *e) { (void)e; return 0; }

static void table_put(uint64_t table, uint32_t size, uint32_t hash, uint32_t idx) {
    for (uint32_t i = hash % size;; i = i + 1 < size ? i + 1 : 0)
        if (!get32(table + 8ULL * i)) { put32(table + 8ULL * i, hash), put32(table + 8ULL * i + 4, idx); return; }
}
static void game_data(void) {
    put64(SLOT_PAGE + 0x180, PTR), put64(PTR, GDM);
    put64(GDM + 0x18, BENT), put64(GDM + 0x20, BTAB), put32(GDM + 0x2c, TSIZE), put32(GDM + 0x10, NB), put32(GDM + 0x30, ROOM * 4);
    for (int k = 0; k < NB; k++) table_put(BTAB, TSIZE, bhash(k), (uint32_t)k);
    put32(GDM + 0xc58, NK), put64(GDM + 0xc60, KENT), put32(GDM + 0xc68, ROOM * 4);
    for (int k = 0; k < NK; k++) put64(KENT + 16ULL * (uint64_t)k, key_of(k));
    put64(GDM + ENUMS + 0x18, EENT), put64(GDM + ENUMS + 0x20, ETAB), put32(GDM + ENUMS + 0x2c, 64), put32(GDM + ENUMS + 0x10, 1);
    put32(GDM + ENUMS + 0x30, ROOM * 4), table_put(ETAB, 64, QUEST, 0);
    put32(EENT + 0x28, NSTEPS), put64(EENT + 0x30, EVALS);
    for (int i = 0; i < NSTEPS; i++) put32(EVALS + 4ULL * (uint64_t)i, step_hash(i));
    put64(GDM + INTS + 0x18, IENT), put64(GDM + INTS + 0x20, ITAB), put32(GDM + INTS + 0x2c, 64), put32(GDM + INTS + 0x30, ROOM * 4);
}
static void the_list(void) {
    list.tried = list.ok = 1, list.nb = NB, list.nk = NK, list.pages = (NB + NK + 255) / 256;
    list.bools = calloc(NB, 4), list.keys = calloc(NK, 8), list.at = calloc(NB + NK, 4), list.cls = calloc(NB + NK, 1);
    list.once = calloc(1, 4), list.down = calloc(1, 4), list.start = calloc(1, 4);
    for (int k = 0; k < NB; k++) list.bools[k] = bhash(k);
    for (int k = 0; k < NK; k++) list.keys[k] = key_of(k);
    list.ne = 1, list.ename = calloc(1, 4), list.en = calloc(1, 4), list.efirst = calloc(1, 4), list.evals = calloc(NSTEPS, 4);
    list.ename[0] = QUEST, list.en[0] = NSTEPS;
    for (int i = 0; i < NSTEPS; i++) list.evals[i] = step_hash(i);
    list.eat = calloc(1, 4), elevel = calloc(1, 4), estep = calloc(1, 4), etold = calloc(1, 4), ehold = calloc(1, 4);
    list.nv = 0, list.vname = calloc(1, 4), list.vtype = calloc(1, 1), list.vcls = calloc(1, 1), list.vat = calloc(1, 4);
    vlocal = calloc(1, 4), vlobby = calloc(1, 4), vlast = calloc(1, 4), vtarget = calloc(1, 4), vhold = calloc(1, 4);
    vread = calloc(1, 1), vhas = calloc(1, 1), vpend = calloc(1, 1), vpend_at = calloc(1, 8);
    vhandle = calloc(1, 8), vhandle_at = calloc(1, 8);
}
/* our save: Bools 0..b-1 up, keys 0..k-1, the quest at its step */
static void our_save(int b, int k, int step) {
    for (int i = 0; i < NB; i++) *(uint8_t *)GP(BENT + 0x18ULL * (uint64_t)i + 0x16) = i < b;
    for (int i = 0; i < NK; i++) *(uint8_t *)GP(KENT + 16ULL * (uint64_t)i + 0xc) = i < k;
    put32(EENT + 0x1c, step_hash(step));
}
/* the lobby's save: Bools 0..99, keys 0..19, the quest at step 1 */
static void lobby_save(void) {
    lobby_n = lobby_at = 0;
    for (int i = 0; i < 100; i++) {
        const uint32_t h = bhash(i);
        lobby_in[lobby_n] = NP_SV_FLAG, memcpy(lobby_in + lobby_n + 1, &h, 4), lobby_n += 5;
    }
    for (int i = 0; i < 20; i++) {
        const uint64_t k = key_of(i);
        lobby_in[lobby_n] = NP_SV_KEY, memcpy(lobby_in + lobby_n + 1, &k, 8), lobby_n += 9;
    }
    const uint32_t q = QUEST;
    lobby_in[lobby_n] = NP_SV_STEP, memcpy(lobby_in + lobby_n + 1, &q, 4), lobby_in[lobby_n + 5] = 1, lobby_n += 6;
}
static Ctx ctx;
static void frame(int event, int64_t map) {
    hos_netplay_save_frame(&ctx, event, map, 0x1234, 0);
    put32(GDM + 0x40, 0), put32(GDM + 0xc78, 0), put32(GDM + ENUMS + 0x40, 0), put32(GDM + INTS + 0x40, 0);   /* (the applier) */
    fake_now += 16666667LL;
}
static int bools_up(void) {
    int n = 0;
    for (int i = 0; i < NB; i++) n += *(uint8_t *)GP(BENT + 0x18ULL * (uint64_t)i + 0x16) & 1;
    return n;
}
static int keys_up(void) {
    int n = 0;
    for (int i = 0; i < NK; i++) n += *(uint8_t *)GP(KENT + 16ULL * (uint64_t)i + 0xc) & 1;
    return n;
}
static int told_total(void) {
    int n = told_steps;
    for (int i = 0; i < NB; i++) n += told_bool[i];
    for (int i = 0; i < NK; i++) n += told_key[i];
    return n;
}
static void untold(void) { memset(told_bool, 0, sizeof told_bool), memset(told_key, 0, sizeof told_key), told_steps = 0; }
/* a join: the lobby's save asked for and given whole (ALL) */
static void join(int s, int64_t map) {
    sess = s, state_now = 0, lobby_save();
    frame(0, map);
    state_now = NP_SAVE_ALL;
    frame(0, map);
}

int main(void) {
    game_data();
    the_list();
    /* 1. a join with a save far past the lobby's, a map's load and its arrival event in the mirror's way */
    our_save(NB, NK, 20);
    join(1, 100);
    CHECK(phase == P_MIRROR);
    fake_now += 10000000000LL;   /* (the load: no frames for 10 s) */
    for (int i = 0; i < 30; i++) frame(1, 200);   /* (the arrival event) */
    for (int i = 0; i < 400 && phase != P_LIVE; i++) frame(0, 200);
    CHECK(phase == P_LIVE);
    for (int i = 0; i < 60; i++) frame(0, 200);
    CHECK(bools_up() == 100 && keys_up() == 20 && step_of(EENT, 0) == 1);
    CHECK(told_total() == 0);   /* (nothing of ours past the lobby's told) */
    /* 2. one the game will not take back: held, not told; another map's mirror takes it back, and then it is ours to tell */
    untold();
    our_save(NB, NK, 1), refuse_bool = 500;
    join(2, 300);
    for (int i = 0; i < 2000 && phase != P_LIVE; i++) frame(0, 300);
    CHECK(phase == P_LIVE && strstr(last_log, "our save is the lobby's"));
    for (int i = 0; i < 60; i++) frame(0, 300);
    CHECK(bools_up() == 101 && BIT(held, 500) && told_total() == 0);
    refuse_bool = -1;
    for (int i = 0; i < 300 && !(phase == P_LIVE && bools_up() == 100); i++) frame(0, 400);   /* (another map: its mirror) */
    for (int i = 0; i < 10; i++) frame(0, 400);
    CHECK(phase == P_LIVE && bools_up() == 100 && !BIT(held, 500) && told_total() == 0);
    *(uint8_t *)GP(BENT + 0x18ULL * 500 + 0x16) = 1;   /* (raised in play) */
    for (int i = 0; i < 5; i++) frame(0, 400);
    CHECK(told_bool[500] == 1 && told_total() == 1);
    /* 3. a quest's step the game will not take back: held, not told; taken back by another map's mirror, then a step on told */
    untold();
    our_save(100, 20, 20), refuse_enum = 1;
    join(3, 500);
    for (int i = 0; i < 2000 && phase != P_LIVE; i++) frame(0, 500);
    for (int i = 0; i < 60; i++) frame(0, 500);
    CHECK(phase == P_LIVE && ehold[0] == 20 && told_steps == 0);
    refuse_enum = 0;
    for (int i = 0; i < 300 && !(phase == P_LIVE && step_of(EENT, 0) == 1); i++) frame(0, 600);
    for (int i = 0; i < 10; i++) frame(0, 600);
    CHECK(step_of(EENT, 0) == 1 && ehold[0] == -1 && told_steps == 0);
    put32(EENT + 0x1c, step_hash(2));   /* (a step on in play) */
    for (int i = 0; i < 5; i++) frame(0, 600);
    CHECK(told_steps == 1 && told_step_last == 2);
    printf("SAVE %d\n", failures);
    return failures != 0;
}
'''


def check_source():
    sav = (HOST / "netplay_save.c").read_text(encoding="utf-8")
    check("MIRROR_MOST" not in sav and "phase_at" not in sav, "netplay_save.c: the mirror still has a wall clock")
    mirror = sav[sav.index("case P_MIRROR: {"):]
    mirror = mirror[:mirror.index("default: break;")]
    check("if (new_map) mirror_best = -1, mirror_stall = 0;\n        if (event) return;" in mirror,
          "netplay_save.c: an event or another map's load counts against the mirror")
    check("mirror_stall >= MIRROR_STALL" in mirror and "hold_back(" in mirror, "netplay_save.c: a mirror that gives up does not hold back what is left")
    live = sav[sav.index("if (new_map) {   /* (a map loaded"):]
    check(live.index("holds_release(") < live.index("tell_lobby((const uint8_t (*)[PAGE])offer, 0);"),
          "netplay_save.c: the holds are not let go before anything is told")
    check("!BIT(held, g)" in sav and "elevel[k] != ehold[k]" in sav and "vlocal[i] == vhold[i]" in sav,
          "netplay_save.c: tell_lobby tells what a mirror left held")


def cc_command(cc):
    if cc.endswith("zig") or cc.endswith("zig.exe"):
        return [cc, "cc"]
    return [cc]


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--cc", default=os.environ.get("CC", "gcc"))
    a = p.parse_args()
    check_source()
    with tempfile.TemporaryDirectory(prefix="netplay-save-") as t:
        tmp = Path(t).resolve()
        (tmp / "hos.h").write_text(STUB, encoding="utf-8", newline="\n")
        (tmp / "hos_paths.h").write_text(PATHS_STUB, encoding="utf-8", newline="\n")
        shutil.copy(HOST / "netplay_save.c", tmp / "netplay_save.c")
        (tmp / "save_test.c").write_text(HARNESS, encoding="utf-8", newline="\n")
        exe = tmp / "save_test"
        windows = os.name == "nt"
        extra = {"creationflags": subprocess.CREATE_NO_WINDOW | subprocess.BELOW_NORMAL_PRIORITY_CLASS} if windows else {}
        build = subprocess.run([*cc_command(a.cc), "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function", "-I", str(tmp),
                                "-I", str(HOST), str(tmp / "save_test.c"), "-o", str(exe)], **extra)
        check(build.returncode == 0, "the save harness did not compile: see the compiler's output above")
        if build.returncode == 0:
            run = subprocess.run([str(exe)], capture_output=True, text=True, encoding="utf-8", **extra)
            print(run.stderr, end="")
            check(run.returncode == 0 and "SAVE 0" in run.stdout, "the save harness's checks failed")
    if failures:
        print("FAILED: %d" % len(failures))
        sys.exit(1)
    print("PASS: netplay save: a join's mirror taken through a load and an event, nothing of ours past the lobby's told; what a "
          "mirror cannot take back held, not told, and let go once taken back; a quest's step the same")


if __name__ == "__main__":
    main()
