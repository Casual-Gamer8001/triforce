"""NetPlay's breaks: the rocks, boulders and cracked walls of a map broken in one game are broken in the others of the same map,
and a player who comes into the map later is given its list (host/netplay_breaks.c the game, host/netplay.c the network,
host/netplay_proto.h NP_EV_BREAK; no game).

- The protocol: NP_EV_BREAK is an event kind of its own (not an enemies' one: every server relays it to the lobby), its head an
  NpObjs (the map), its entries NpBreak of 16 bytes (a placement's key, a flag for a list given again).
- The harness builds host/netplay_breaks.c itself against a stand-in for hos.h (guest memory an array, actors made in it):
  a breakable whose life falls to 0 is told a second on, once, when the walks since found most of the map's actors; one whose
  life reads 0 as the map's actors fall away (a map going) is not told; one that goes from the list with its life above 0 (the
  old map's rocks on a map change, an unload) is not told; one the others broke is taken away here by the game's delete
  (present or asleep alone: a life written 0 left them standing in the lab, 12-08; one with no life is left) and not told
  back; another's word of a key already known counts once; an actor not a breakable, or with no
  placement (0 or ~0), is never watched; one breaking already when first seen is not ours; another map forgets them all.
- The sources: the network keeps the others' breaks of our map alone and sends ours at its tick while their map is the
  network's; the game side is off unless HOS_NETPLAY_BREAKS=1, runs once a frame after the shots, reads the lives each frame
  out of the pause menu, gives its list a second after another player comes into its scene, and forgets the map's breaks with
  the map.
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
#include <string.h>
typedef struct { uint64_t x[32]; uint32_t vreg[32][4]; } Ctx;
typedef void (*A64Fn)(Ctx *);
#define GUEST_BASE 0x80000000ULL
#define GUEST_SIZE 0x100000ULL
static uint8_t guest_mem[GUEST_SIZE];
static int64_t fake_now = 1000000000LL;
#define GP(a) ((void *)(guest_mem + ((uint64_t)(a) - GUEST_BASE)))
static inline int hos_guest_range(uint64_t a, uint64_t n) { return a >= GUEST_BASE && a + n <= GUEST_BASE + GUEST_SIZE; }
static inline int64_t hos_now_ns(void) { return fake_now; }
static inline void hos_log(const char *fmt, ...) { (void)fmt; }
int oot_paused(void) { return 0; }
int hos_netplay_save_session(void) { return 0; }
int hos_netplay_objs_self(void) { return 0; }
uint32_t hos_netplay_audience(void) { return 0; }
/* the game's delete (0x800c6490): the actor it was called for kept, and set going away (+0x2c 9) as the game does */
static uint64_t deleted_actors[16];
static int n_deleted;
static void fake_delete(Ctx *c) {
    const uint32_t going = 9;
    if (n_deleted < 16) deleted_actors[n_deleted++] = c->x[0];
    memcpy(GP(c->x[0] + 0x2c), &going, 4);
}
static inline A64Fn a64_lookup(uint64_t fn) { return fn == 0x800c6490ULL ? fake_delete : 0; }
static inline void recomp_store64_sp(Ctx *c, uint64_t a, uint64_t v) { (void)c, (void)a, (void)v; }
'''

HARNESS = r'''
#include "netplay_breaks.c"

int hos_netplay_breaks_out(int session, uint32_t scene, unsigned variant, const NpBreak *e, size_t n) {
    (void)session, (void)scene, (void)variant, (void)e;
    return (int)n;
}
size_t hos_netplay_breaks_in(int session, uint32_t scene, unsigned variant, uint8_t *sender, NpBreak *out, size_t cap) {
    (void)session, (void)scene, (void)variant, (void)sender, (void)out, (void)cap;
    return 0;
}

static int failures;
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL %d: %s\n", __LINE__, #x); failures++; } } while (0)

static void put64(uint64_t a, uint64_t v) { memcpy(GP(a), &v, 8); }
static void put32(uint64_t a, uint32_t v) { memcpy(GP(a), &v, 4); }
/* an actor at base: its vtable, node, id, state, name, placement's key and (life >= 0) a life */
static uint64_t actor(uint64_t base, const char *name, uint64_t key, uint32_t id, int life) {
    put64(base, ACTOR_VTABLE), put64(base + ACTOR_NODE + NODE_OWNER, base), put32(base + ACTOR_ID, id), put32(base + 0x2c, 4);
    const uint64_t text = base + 0x800, place = base + 0x900, comps = base + 0xa00, lifec = base + 0xc00, value = base + 0xe00;
    memcpy(GP(text), name, strlen(name) + 1), put64(base + 0x260, text);
    put64(base + 0x3d8, place), put64(place + 0x88, key);
    put64(base + 0x270, comps);
    if (life >= 0) put64(comps + LIFE, lifec), put64(lifec + 0x1c10, value), put32(value + 8, (uint32_t)life);
    return base;
}
static int32_t life_of(uint64_t base) { return *(const int32_t *)GP(base + 0xe00 + 8); }
static int deleted(uint64_t base) {
    for (int i = 0; i < n_deleted; i++)
        if (deleted_actors[i] == base) return 1;
    return 0;
}
static void off_list(uint64_t base) { put64(base + ACTOR_NODE + NODE_OWNER, 0); }
static Watched *watched_of(uint64_t base) {
    for (int i = 0; i < n_watched; i++)
        if (watched[i].actor == base) return &watched[i];
    return NULL;
}
#define SEC 1000000000LL
static Ctx ctx;

int main(void) {
    Ctx *c = &ctx;
    const uint64_t A = GUEST_BASE + 0x10000, B = GUEST_BASE + 0x20000, C = GUEST_BASE + 0x30000, D = GUEST_BASE + 0x40000,
                   E = GUEST_BASE + 0x50000, F = GUEST_BASE + 0x60000;
    actor(A, "Obj_BrokenRock_A_01", 0x1111, 1, 1);
    actor(B, "Obj_DeathMtTrail_BrokenRock_A_01", 0x2222, 2, 1);
    actor(C, "Enemy_Tektite_Red", 0x3333, 3, 2);            /* (not a breakable) */
    actor(D, "Obj_BrokenRock_A_01", 0, 4, 1);               /* (no placement: the game's own) */
    actor(E, "Obj_BrokenRock_A_01", ~0ULL, 5, 1);
    actor(F, "Obj_BrokenRock_A_01", 0x6666, 6, 0);          /* (breaking already when first seen) */
    uint64_t list[6] = {A, B, C, D, E, F};
    step(c, list, 6, fake_now, 0, 1);
    CHECK(n_watched == 2 && n_pending == 0 && n_broken == 0);
    /* A breaks here: seen at once, told a second on, once */
    put32(A + 0xe00 + 8, 0);
    poll(fake_now);
    CHECK(watched_of(A) && watched_of(A)->broke == 1 && n_pending == 0);
    fake_now += SEC / 2, step(c, list, 6, fake_now, 0, 0);
    CHECK(n_pending == 0);   /* (not yet) */
    fake_now += SEC * 6 / 10, step(c, list, 6, fake_now, 0, 0);
    CHECK(n_pending == 1 && pending[0].key == 0x1111 && !(pending[0].flags & NP_BREAK_LISTED) && is_broken(0x1111) && seen_n == 1);
    n_pending = 0;
    poll(fake_now), fake_now += SEC * 2, step(c, list, 6, fake_now, 0, 0);
    CHECK(n_pending == 0 && n_deleted == 0);   /* (no more; nothing of ours taken away) */
    off_list(A);             /* (then gone: let go) */
    uint64_t list1[5] = {B, C, D, E, F};
    step(c, list1, 5, fake_now, 0, 0);
    CHECK(n_pending == 0 && n_watched == 1 && !watched_of(A) && went_n == 0);
    /* a rock gone with its life above 0 (the old map's rocks as the map changes, an unload): no break (the lab, 12-07) */
    const uint64_t H = GUEST_BASE + 0x80000;
    actor(H, "Obj_LiftRock_A_01", 0x8888, 8, 1);
    uint64_t list2[3] = {B, C, H};
    step(c, list2, 3, fake_now, 0, 0);
    CHECK(watched_of(H) != NULL);
    off_list(H), poll(fake_now);
    fake_now += SEC * 2, step(c, list2, 2, fake_now, 0, 0);
    CHECK(n_pending == 0 && !is_broken(0x8888) && !watched_of(H) && went_n == 1);
    /* a map going away: a life reads 0 and the walks find far fewer actors: not told */
    const uint64_t I = GUEST_BASE + 0x90000;
    actor(I, "WallCrack", 0x9999, 9, 1);
    uint64_t big[21];
    for (int i = 0; i < 20; i++) big[i] = C;
    big[20] = I;
    step(c, big, 21, fake_now, 0, 0);
    put32(I + 0xe00 + 8, 0), poll(fake_now);
    CHECK(watched_of(I) && watched_of(I)->broke == 1 && watched_of(I)->baseline == 21);
    fake_now += SEC / 4, step(c, big + 15, 6, fake_now, 0, 0);
    fake_now += SEC * 2, step(c, big + 15, 6, fake_now, 0, 0);
    CHECK(n_pending == 0 && !is_broken(0x9999) && fell_n == 1);
    /* another's word: B taken away here by the game's delete (its life left as it is), not told back */
    NpBreak w;
    memset(&w, 0, sizeof w);
    w.key = 0x2222;
    hear(2, &w, 1, 0);
    hear(3, &w, 1, 0);
    CHECK(heard_n == 1);   /* (once) */
    step(c, list1, 5, fake_now, 0, 0);
    CHECK(deleted(B) && n_deleted == 1 && life_of(B) == 1 && put_n == 1);
    poll(fake_now), fake_now += SEC * 2, step(c, list1, 5, fake_now, 0, 0);
    CHECK(n_pending == 0 && n_deleted == 1 && watched_of(B) && watched_of(B)->put == 1 && watched_of(B)->broke == 0);
    off_list(B), step(c, list1 + 1, 4, fake_now, 0, 0);   /* (gone, as the delete ends: let go, no break of ours) */
    CHECK(!watched_of(B) && went_n == 1 && n_pending == 0);
    /* a key heard first, its actor walked later: taken away when it comes; one going away is left */
    const uint64_t G = GUEST_BASE + 0x70000, J = GUEST_BASE + 0xa0000;
    actor(G, "WallCrack", 0x7777, 7, 1);
    actor(J, "Obj_BrokenRock_A_01", 0xaaaa, 10, 1);
    put32(J + 0x2c, 9);
    w.key = 0x7777, hear(2, &w, 1, 0);
    w.key = 0xaaaa, hear(2, &w, 1, 0);
    uint64_t list3[2] = {G, J};
    step(c, list3, 2, fake_now, 0, 0);
    CHECK(deleted(G) && !deleted(J) && put_n == 2 && life_of(J) == 1 && n_pending == 0);
    /* one with no life (Death Mountain Trail's boulder): left as it is, and said */
    const uint64_t L = GUEST_BASE + 0xc0000;
    actor(L, "Obj_DeathMtTrail_BrokenRock_A_01", 0xcccc, 12, -1);
    w.key = 0xcccc, hear(2, &w, 1, 0);
    uint64_t list5[1] = {L};
    step(c, list5, 1, fake_now, 0, 0);
    CHECK(!deleted(L) && no_life_n == 1 && put_n == 2);
    /* another map: all forgotten, a break seen before it never told */
    const uint64_t K = GUEST_BASE + 0xb0000;
    actor(K, "Obj_BrokenRock_A_01", 0xbbbb, 11, 1);
    uint64_t list4[1] = {K};
    step(c, list4, 1, fake_now, 0, 0);
    put32(K + 0xe00 + 8, 0), poll(fake_now);
    forget_map();
    fake_now += SEC * 2, step(c, list4, 1, fake_now, 0, 0);
    CHECK(n_pending == 0 && !is_broken(0xbbbb) && n_watched == 0);
    /* the protocol */
    CHECK(sizeof(NpBreak) == 16 && np_obj_entry(NP_EV_BREAK) == 0 && NP_BREAKS_EVENT_MOST * sizeof(NpBreak) + 15 < NP_MAX_PAYLOAD);
    printf("BREAKS %d\n", failures);
    return failures != 0;
}
'''


def check_source():
    proto = (HOST / "netplay_proto.h").read_text(encoding="utf-8")
    net = (HOST / "netplay.c").read_text(encoding="utf-8")
    brk = (HOST / "netplay_breaks.c").read_text(encoding="utf-8")
    pup = (HOST / "netplay_puppet.c").read_text(encoding="utf-8")
    check("NP_EV_BREAK = 10," in proto, "netplay_proto.h: NP_EV_BREAK is not 10")
    entry = proto[proto.index("static inline size_t np_obj_entry"):]
    entry = entry[:entry.index("}")]
    check("NP_EV_BREAK" not in entry, "netplay_proto.h: NP_EV_BREAK is an enemies' event")
    recv = net[net.index("(p[1] | p[2] << 8) == NP_EV_BREAK"):]
    recv = recv[:recv.index("ReleaseSRWLockExclusive(&objs_lock);")]
    check("h.scene == objs_in_scene && h.variant == objs_in_variant" in recv and "h.count > NP_BREAKS_EVENT_MOST" in recv and
          "n != 3 + sizeof h + (size_t)h.count * sizeof(NpBreak)" in recv, "netplay.c: another's breaks are kept unchecked, or of another map")
    send = net[net.index("(the map's breaks: all of them"):]
    send = send[:send.index("AcquireSRWLockExclusive(&objs_lock);   /* (HERE")]
    check("breaks_out[at].scene == scene_sent && breaks_out[at].variant == variant_sent" in send and "NP_EV_BREAK" in send,
          "netplay.c: our breaks are sent while their map is not the network's")
    check("breaks_out_r = breaks_out_w, breaks_in_r = breaks_in_w;" in net and "shots_in_r = shots_in_w, breaks_in_r = breaks_in_w;" in net,
          "netplay.c: a join's or a map's breaks are kept past it")
    check("uint32_t hos_netplay_audience(void)" in net, "netplay.c: the game side cannot see who is in its scene")
    check('share = !getenv("HOS_NETPLAY_BREAKS") || atoi(getenv("HOS_NETPLAY_BREAKS")) != 0;' in brk and "if (!share) return;" in brk, "netplay_breaks.c: not on unless HOS_NETPLAY_BREAKS=0")
    check("c->x[30] == FRAME_RARE_RETURN" in brk, "netplay_breaks.c: twice in a frame when the frame's head fires twice")
    check("if (!oot_paused()) {\n        poll(now);\n        if (!event && now >= next_scan) {" in brk,
          "netplay_breaks.c: the lives not read each frame out of the pause menu, or the walk run in an event")
    check("if (map != map_was) forget_map(), fresh = 1;" in brk, "netplay_breaks.c: another map keeps the old one's breakables")
    check("call1(c, DELETE_FN, a);" in brk and "#define DELETE_FN 0x800c6490ULL" in brk and "*(int32_t *)GP(l) = 0;" not in brk,
          "netplay_breaks.c: another's break is not taken away by the game's delete (a life written 0 leaves it standing)")
    check("came && n_broken" in brk and "now + LIST_AFTER_NS" in brk and "NP_BREAK_LISTED" in brk,
          "netplay_breaks.c: a newcomer is not given the map's list")
    check("n_broken = n_pending = 0" in brk, "netplay_breaks.c: a map's breaks are kept past it")
    frame = pup[pup.index("void hos_netplay_frame(Ctx *c) {"):]
    check(frame.index("hos_netplay_shots_frame(c, event, map_since, scene_now, variant_now);") <
          frame.index("hos_netplay_breaks_frame(c, event, map_since, scene_now, variant_now);"), "netplay_puppet.c: the breaks are not run after the shots")


def cc_command(cc):
    if cc.endswith("zig") or cc.endswith("zig.exe"):
        return [cc, "cc"]
    return [cc]


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--cc", default=os.environ.get("CC", "gcc"))
    a = p.parse_args()
    check_source()
    with tempfile.TemporaryDirectory(prefix="netplay-breaks-") as t:
        tmp = Path(t).resolve()
        (tmp / "hos.h").write_text(STUB, encoding="utf-8", newline="\n")
        shutil.copy(HOST / "netplay_breaks.c", tmp / "netplay_breaks.c")
        (tmp / "breaks_test.c").write_text(HARNESS, encoding="utf-8", newline="\n")
        exe = tmp / "breaks_test"
        windows = os.name == "nt"
        extra = {"creationflags": subprocess.CREATE_NO_WINDOW | subprocess.BELOW_NORMAL_PRIORITY_CLASS} if windows else {}
        build = subprocess.run([*cc_command(a.cc), "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function", "-I", str(tmp),
                                "-I", str(HOST), str(tmp / "breaks_test.c"), "-o", str(exe)], **extra)
        check(build.returncode == 0, "the breaks harness did not compile: see the compiler's output above")
        if build.returncode == 0:
            run = subprocess.run([str(exe)], capture_output=True, text=True, encoding="utf-8", **extra)
            print(run.stderr, end="")
            check(run.returncode == 0 and "BREAKS 0" in run.stdout, "the breaks harness's checks failed")
    if failures:
        print("FAILED: %d" % len(failures))
        sys.exit(1)
    print("PASS: netplay breaks: a break seen here told a second on, once; none for a rock gone with its life, nor as the map's actors "
          "fall away; one heard taken away here and not told back, the map's list for a newcomer; the network keeps its map's alone")


if __name__ == "__main__":
    main()
