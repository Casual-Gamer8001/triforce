"""NetPlay's bosses' verbs (step 2 of the boss plan): a boss's brain verbs and action verbs as its owner's game sets and asks
them, said once in order (NP_EV_BOSS_VERB) and put into its copies in the other games through the same two game functions
(host/netplay_boss_verbs.c the hooks' host side, host/netplay_mobs.c the game's thread, host/netplay.c the network,
nx2/oot_patches.py the hooks, host/netplay_proto.h; no game).

- The protocol: NP_EV_BOSS_VERB is an event kind of its own (not an enemies' one: a server relays it to the whole lobby as
  any kind it does not know), its head an NpObjs (the map), its entries NpBossVerb of 120 bytes; an event of 32 fits a frame.
- The hooks: nx2/oot_patches.py puts a call at the head of f_806933b0 (set brain verb) and f_800e08f0 (request action
  verb) that returns with x0 0 when the host says skip.
- The harness builds host/netplay_boss_verbs.c against a stand-in for hos.h (guest memory an array): nothing is skipped
  before a table is published, nor for a BSA not in it, nor once it is older than 4 frame heads; ours are told in order (a
  brain verb's verb and force, an action's verb, "changed" and its request's 96 bytes) and run; a copy's own are skipped,
  its action asks told with their verb, asking node, plug and places' kind, except an action verb with the Interrupt
  attribute (its reaction to our hit), which runs and is told as one; a copy running its own (our event) skips nothing; a
  call while the game's thread puts the owner's change into that BSA is neither skipped nor told; a verb past the table
  reads its first entry; more than the ring holds between two takes keeps the newest and counts the lost.
- The sources: the network keeps the others' verbs of our map alone, sends ours each once at its tick while their map is
  the network's, and empties both with a join or a map; the game's side runs each frame in a lobby out of the pause menu
  (HOS_NETPLAY_BOSS_VERBS=0: not), forgets its bosses with a new map or join, puts the owner's in between its own two
  "putting" calls, and stops playing the owner's animation on a copy that takes its verbs (after its own stun is read).
  (12-17, Amber's #3) An owner's action whose verb the copy's own AI never asked goes in with node 0 after BV_NODE_WAIT_NS,
  as the game's own node-less ask; a copy follows once its owner's boss is in its fight; the intro movie is asked at Link's
  update (host/hos_main.c).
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
#include <stddef.h>
#include <stdint.h>
#include <string.h>
typedef struct { uint64_t x[32]; } Ctx;
#define GUEST_BASE 0x80000000ULL
#define GUEST_SIZE 0x100000ULL
static uint8_t guest_mem[GUEST_SIZE];
#define GP(a) ((void *)(guest_mem + ((uint64_t)(a) - GUEST_BASE)))
static inline int hos_guest_range(uint64_t a, uint64_t n) { return a >= GUEST_BASE && a + n <= GUEST_BASE + GUEST_SIZE; }
'''

HARNESS = r'''
#include "netplay_boss_verbs.c"
#include <stdio.h>

static uint32_t beats = 100;
uint32_t hos_netplay_mobs_beats(void) { return beats; }

static int failures;
#define CHECK(x) do { if (!(x)) { printf("FAIL line %d: %s\n", __LINE__, #x); failures++; } } while (0)

#define A 0x80001000ULL   /* (our boss's BSA) */
#define B 0x80010000ULL   /* (a copy's) */
#define C 0x80020000ULL   /* (a copy running its own) */
#define R 0x80090000ULL   /* (a request) */

static void put32(uint64_t a, uint32_t v) { memcpy(GP(a), &v, 4); }
static void put64(uint64_t a, uint64_t v) { memcpy(GP(a), &v, 8); }
static void request(int32_t verb, uint64_t node, uint64_t plug, uint8_t has_plug, uint32_t kind) {
    memset(GP(R), 0, 0x60);
    for (int i = 0; i < 0x24; i++) ((uint8_t *)GP(R))[i] = (uint8_t)(0x40 + i);   /* (its places: told as they are) */
    put32(R + 0x24, 4), put32(R + 0x28, 0x11a), put32(R + 0x34, kind), put64(R + 0x38, plug), ((uint8_t *)GP(R))[0x40] = has_plug;
    put32(R + 0x48, 0), put32(R + 0x4c, (uint32_t)verb), put64(R + 0x58, node);
}
static int brain(uint64_t bsa, int32_t verb, int force) {
    Ctx c;
    memset(&c, 0, sizeof c);
    c.x[0] = bsa, c.x[1] = (uint32_t)verb, c.x[2] = (uint64_t)force, c.x[3] = 0x80055550ULL;
    return hos_netplay_boss_verb(&c, 0);
}
static int action(uint64_t bsa, int changed) {
    Ctx c;
    memset(&c, 0, sizeof c);
    c.x[0] = bsa, c.x[1] = R, c.x[2] = (uint64_t)changed;
    return hos_netplay_boss_verb(&c, 1);
}

int main(void) {
    uint64_t bsa[600];
    NpBossVerb v[600];
    uint32_t lost = 0;
    uint64_t ab[8], an[8], ap[8];
    int32_t av[8];
    uint32_t ak[8];
    uint8_t ah[8], ar[8];

    /* (no table yet: nothing skipped, nothing told) */
    CHECK(brain(A, 3, 0) == 0 && brain(B, 3, 0) == 0);
    CHECK(hos_netplay_boss_verbs_ours(bsa, v, 600, &lost) == 0);

    const uint64_t tb[3] = {A, B, C};
    const uint8_t tr[3] = {VR_OURS, VR_COPY, VR_COPY_OWN};
    hos_netplay_boss_verbs_set(tb, tr, 3);
    put64(B + 0x1a40 + 11 * 0x10 + 8, 2);   /* (action verb 11 of the copy: Interrupt, a reaction) */
    put64(B + 0x1a40 + 0 * 0x10 + 8, 0);

    /* (ours: told in order, and run) */
    CHECK(brain(A, 7, 1) == 0);
    request(42, 0x80066660ULL, 0x80077770ULL, 1, 0x10);
    CHECK(action(A, 1) == 0);
    size_t n = hos_netplay_boss_verbs_ours(bsa, v, 600, &lost);
    CHECK(n == 2 && bsa[0] == A && v[0].what == NP_VERB_BRAIN && v[0].verb == 7 && v[0].arg == 1);
    CHECK(n == 2 && bsa[1] == A && v[1].what == NP_VERB_ACTION && v[1].verb == 42 && v[1].arg == 1 && !memcmp(v[1].request, GP(R), 0x60));
    CHECK(hos_netplay_boss_verbs_ours(bsa, v, 600, &lost) == 0);   /* (each told once) */

    /* (a copy's own: skipped, its asks told with their node, plug and kind) */
    CHECK(brain(B, 9, 0) == 1);
    request(10, 0x80012340ULL, 0x80056780ULL, 1, 0x20);
    CHECK(action(B, 0) == 1);
    n = hos_netplay_boss_verbs_asks(ab, av, an, ap, ah, ak, ar, 8);
    CHECK(n == 1 && ab[0] == B && av[0] == 10 && an[0] == 0x80012340ULL && ap[0] == 0x80056780ULL && ah[0] == 1 && ak[0] == 0x20 && ar[0] == 0);
    CHECK(hos_netplay_boss_verbs_ours(bsa, v, 600, &lost) == 0);   /* (never told as ours) */
    /* (its reaction (Interrupt): run, and told as one) */
    request(11, 0x80012350ULL, 0, 0, 0x10);
    CHECK(action(B, 1) == 0);
    n = hos_netplay_boss_verbs_asks(ab, av, an, ap, ah, ak, ar, 8);
    CHECK(n == 1 && av[0] == 11 && ar[0] == 1 && an[0] == 0x80012350ULL);
    /* (a verb past the table reads the first entry: no Interrupt there) */
    request(500, 0x80012360ULL, 0, 0, 0x10);
    CHECK(action(B, 0) == 1);
    CHECK(hos_netplay_boss_verbs_asks(ab, av, an, ap, ah, ak, ar, 8) == 1 && ar[0] == 0);
    put64(B + 0x1a40 + 8, 2);
    CHECK(action(B, 0) == 0);   /* (the first entry with it: a reaction) */
    put64(B + 0x1a40 + 8, 0);
    hos_netplay_boss_verbs_asks(ab, av, an, ap, ah, ak, ar, 8);

    /* (a copy running its own (our event): nothing skipped) */
    CHECK(brain(C, 9, 0) == 0);
    request(10, 0x80012340ULL, 0, 0, 0x10);
    CHECK(action(C, 0) == 0);
    CHECK(hos_netplay_boss_verbs_asks(ab, av, an, ap, ah, ak, ar, 8) == 0);

    /* (the owner's change put into the copy: neither skipped nor told) */
    hos_netplay_boss_verbs_putting(B);
    CHECK(brain(B, 9, 0) == 0);
    request(10, 0x80012340ULL, 0, 0, 0x10);
    CHECK(action(B, 0) == 0);
    CHECK(brain(A, 5, 0) == 0);   /* (another BSA's call meanwhile: as before) */
    hos_netplay_boss_verbs_putting(0);
    CHECK(hos_netplay_boss_verbs_asks(ab, av, an, ap, ah, ak, ar, 8) == 0);
    n = hos_netplay_boss_verbs_ours(bsa, v, 600, &lost);
    CHECK(n == 1 && bsa[0] == A && v[0].verb == 5);
    CHECK(brain(B, 9, 0) == 1);

    /* (a BSA not in the table; a table older than 4 heads: let go) */
    CHECK(brain(0x80030000ULL, 1, 0) == 0);
    beats += 5;
    CHECK(brain(B, 9, 0) == 0 && brain(A, 4, 0) == 0);
    CHECK(hos_netplay_boss_verbs_ours(bsa, v, 600, &lost) == 0);
    hos_netplay_boss_verbs_set(tb, tr, 3);
    CHECK(brain(B, 9, 0) == 1);

    /* (more than the ring between two takes: the newest kept, the rest counted lost) */
    for (int i = 0; i < 600; i++) CHECK(brain(A, i, 0) == 0);
    lost = 0;
    n = hos_netplay_boss_verbs_ours(bsa, v, 600, &lost);
    CHECK(n == 512 && lost == 88 && v[0].verb == 88 && v[511].verb == 599);

    /* (an empty table: nothing skipped) */
    hos_netplay_boss_verbs_set(NULL, NULL, 0);
    CHECK(brain(B, 9, 0) == 0);

    uint32_t counts[5];
    hos_netplay_boss_verbs_counts(counts);
    CHECK(counts[0] > 600 && counts[1] >= 603 && counts[2] >= 4 && counts[3] == 2 && counts[4] == 1);
    printf("VERBS %d\n", failures);
    return failures ? 1 : 0;
}
'''


def build_and_run(cc, tmp):
    (tmp / "hos.h").write_text(STUB, encoding="utf-8")
    shutil.copy(HOST / "netplay_proto.h", tmp / "netplay_proto.h")
    shutil.copy(HOST / "netplay_boss_verbs.c", tmp / "netplay_boss_verbs.c")
    (tmp / "harness.c").write_text(HARNESS, encoding="utf-8")
    exe = tmp / ("harness.exe" if os.name == "nt" else "harness")
    cmd = cc.split() + ["-std=gnu11", "-O1", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function", "-I", str(tmp),
                        str(tmp / "harness.c"), "-o", str(exe)]
    built = subprocess.run(cmd, capture_output=True, text=True)
    if built.returncode:
        print(built.stdout, built.stderr)
        check(False, "the harness does not build")
        return
    ran = subprocess.run([str(exe)], capture_output=True, text=True)
    print(ran.stdout.strip())
    check(ran.returncode == 0 and "VERBS 0" in ran.stdout, "the hooks' host side")


def sources():
    proto = (HOST / "netplay_proto.h").read_text(encoding="utf-8")
    check("NP_EV_BOSS_VERB = 14," in proto, "netplay_proto.h: NP_EV_BOSS_VERB is not 14")
    check('_Static_assert(sizeof(NpBossVerb) == 120' in proto and "#define NP_BOSS_VERBS_EVENT_MOST 32" in proto,
          "netplay_proto.h: NpBossVerb is not 120 bytes, or an event's most is not 32")
    check(3 + 12 + 32 * 120 <= 8192 and "#define NP_MAX_PAYLOAD 8192" in proto, "an event of 32 verbs does not fit a frame")
    entry = proto[proto.index("static inline size_t np_obj_entry"):]
    entry = entry[:entry.index("\n}") + 2]
    check("NP_EV_BOSS_VERB" not in entry, "netplay_proto.h: NP_EV_BOSS_VERB is an enemies' event (a server with their rules would take it)")

    patches = (ROOT / "nx2" / "oot_patches.py").read_text(encoding="utf-8")
    check('BRAIN_VERB_HEAD = "void f_806933b0(Ctx *__restrict A64_NOESC c) {\\n"' in patches and
          'ACTION_VERB_HEAD = "void f_800e08f0(Ctx *__restrict A64_NOESC c) {\\n"' in patches,
          "oot_patches.py: the verbs' hooks are not at the heads of main+0x6733b0 and main+0xc08f0")
    check("if (hos_netplay_boss_verb(c, 0)) { c->x[0] = 0; return; }" in patches and
          "if (hos_netplay_boss_verb(c, 1)) { c->x[0] = 0; return; }" in patches,
          "oot_patches.py: a skipped verb does not return with x0 0")
    hooks = patches[patches.index("NETPLAY_HOOKS = ("):]
    hooks = hooks[:hooks.index("\n\n")]
    check("(BRAIN_VERB_HEAD, BRAIN_VERB_CALL," in hooks and "(ACTION_VERB_HEAD, ACTION_VERB_CALL," in hooks,
          "oot_patches.py: the verbs' hooks are not NetPlay's")

    net = (HOST / "netplay.c").read_text(encoding="utf-8")
    recv = net[net.index("(p[1] | p[2] << 8) == NP_EV_BOSS_VERB"):]
    recv = recv[:recv.index("ReleaseSRWLockExclusive(&objs_lock);")]
    check("h.scene == objs_in_scene && h.variant == objs_in_variant" in recv and
          "n != 3 + sizeof h + (size_t)h.count * sizeof(NpBossVerb)" in recv and "h.count > NP_BOSS_VERBS_EVENT_MOST" in recv,
          "netplay.c: another's verbs are kept unchecked, or of another map")
    send = net[net.index("(a boss's verbs, ours: each once"):]
    send = send[:send.index("objs_tokens -= (double)(len + OBJ_FRAME);")]
    check("verbs_out[at].scene == scene_sent && verbs_out[at].variant == variant_sent" in send and "NP_EV_BOSS_VERB" in send,
          "netplay.c: our verbs are sent for another map, or not as NP_EV_BOSS_VERB")
    check("verbs_out_r = verbs_out_w, verbs_in_r = verbs_in_w;" in net and "verbs_in_r = verbs_in_w;\n" in net,
          "netplay.c: the verbs are kept past a join or a map")

    mobs = (HOST / "netplay_mobs.c").read_text(encoding="utf-8")
    frame = mobs[mobs.index("void hos_netplay_mobs_frame("):]
    each = frame[frame.index("if (session && !paused) {"):]
    check(each.index("npm_frame(&sync, now, &shown);") < each.index("if (bosses) boss_verbs_frame(c, session, event, scene, variant, now, probe);")
          < each.index("put_pose(c, w);"), "netplay_mobs.c: the verbs do not run each frame in a lobby, out of the pause menu")
    check("bv_forget();" in frame[:frame.index("const int paused")], "netplay_mobs.c: a new map or join keeps the bosses' verbs")
    play = mobs[mobs.index("static int put_play(Ctx *c, const NpmShow *w, int64_t now) {"):]
    check(play.index("npm_own_anim(&sync, w->key, now_name, now)") < play.index("if (boss_verbs_take(w->key)) {")
          < play.index("call(c, PLAY_FN, req, 0);"), "netplay_mobs.c: a copy taking verbs is played the owner's animation, or its stun is not read")
    put = mobs[mobs.index("static int boss_put(Ctx *c, BossVerbs *b, const NpBossVerb *v, int64_t now) {"):]
    put = put[:put.index("\n}\n")]
    check(put.count("hos_netplay_boss_verbs_putting(b->bsa);") == 2 and put.count("hos_netplay_boss_verbs_putting(0);") == 2 and
          put.count("call5(c, ") == 2, "netplay_mobs.c: an owner's change is put in outside the putting mark")
    check('getenv("HOS_NETPLAY_BOSS_VERBS")' in mobs and "#define BRAIN_VERB_FN 0x806933b0ULL" in mobs and
          "#define ACTION_VERB_FN 0x800e08f0ULL" in mobs, "netplay_mobs.c: the verbs' switch or functions")
    # (12-17, Amber's #3: an action whose verb the copy's own AI never asked waits a moment for a node, then goes in with node 0,
    # as the game's own node-less ask; a copy follows once its owner's boss fights; the intro movie asked at Link's update)
    check("#define BV_NODE_WAIT_NS 500000000LL" in mobs and "if (!node && !b->node0) {" in put and
          "if (now - b->node_since < BV_NODE_WAIT_NS) {" in put and "b->node0 = 1;" in put and
          put.index("b->node0 = 1;") < put.index("memcpy(GP(verb_block + 0x58), &node, 8)"),
          "netplay_mobs.c: an action with no node of the copy's own waits for good, or goes in at once with node 0")
    vframe = mobs[mobs.index("static void boss_verbs_frame("):]
    check("const int follows = npb_intro(o->name) ? npm_boss_follows(theirs, b->intro) : b->intro;" in vframe and
          "if (b->seen && !event && follows) {" in vframe and "npm_owner_anim(o, theirs);" in vframe and
          "boss_movie(o, b, theirs, now);" in vframe,
          "netplay_mobs.c: a copy of a boss in the intro table does not follow its owner's fight, or any other boss no longer waits for its own intro")
    main_c = (HOST / "hos_main.c").read_text(encoding="utf-8")
    check("if (hos_netplay_boss_movie(ev)) oot_start_event(c, actor, 1, ev, says, sizeof says)" in main_c,
          "hos_main.c: a boss's intro movie is not asked at Link's update")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--cc", default="gcc")
    a = ap.parse_args()
    sources()
    tmp = Path(tempfile.mkdtemp(prefix="np_verbs_"))
    try:
        build_and_run(a.cc, tmp)
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    if failures:
        print("%d FAILED" % len(failures))
        return 1
    print("PASS: netplay bosses' verbs: the protocol (a kind of its own, 120-byte entries, 32 an event), the hooks at the two "
          "functions' heads, the hooks' host side (ours told in order and run, a copy's own skipped and its asks told, its "
          "reactions run, its own time, the put in let through, a stale or empty table, the ring's newest kept), the network "
          "and the game's side")
    return 0


if __name__ == "__main__":
    sys.exit(main())
