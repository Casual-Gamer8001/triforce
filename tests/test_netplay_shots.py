"""NetPlay's thrown things: a player's bombs and bombchus shown in the other games of the same map, and a copy's blast taking
nothing off an enemy (host/netplay_shots.c the game, host/netplay.c the network, host/netplay_proto.h NP_EV_SHOT,
nx2/oot_patches.py patch_shot_guard the life step's guard; no game).

- The protocol: NP_EV_SHOT is an event kind of its own (not an enemies' one: a server with the enemies' rules, which takes
  those, relays it to the whole lobby as any kind it does not know), its head an NpObjs (the map), its entries NpShot of 52
  bytes; an event holds 32 at least.
- The harness builds host/netplay_shots.c itself against a stand-in for hos.h (guest memory an array): another's words make,
  update, blow and end a copy (a bomb in its thrower's hands, or a word of one never shown, makes none; an older word is
  dropped; an ended copy's late words too; 24 at most), and the guard takes a hit off an enemy's Life alone, from a copy (its
  handle, or its place within a metre), while the copy is marked, and never while the marks are being written.
- The patch: the guard's call goes right before the life step's first write, after the Damage taken row's, once (a second
  run finds it), and leaves other code as it is.
- The sources: the network keeps the others' of our map alone and sends ours at its tick while their map is the network's;
  the game side is off unless HOS_NETPLAY_SHOTS=1, runs once a frame, after the enemies, and its tables are emptied with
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
sys.path.insert(0, str(ROOT / "nx2"))
import oot_patches  # noqa: E402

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
static inline A64Fn a64_lookup(uint64_t fn) { (void)fn; return 0; }
static inline void recomp_store64_sp(Ctx *c, uint64_t a, uint64_t v) { (void)c, (void)a, (void)v; }
static inline uint64_t hos_region_alloc(size_t n, size_t align) { (void)n, (void)align; return 0; }
int oot_paused(void) { return 0; }
uint64_t oot_link_actor(void) { return 0; }
int hos_netplay_save_session(void) { return 0; }
int hos_netplay_objs_self(void) { return 0; }
uint64_t hos_netplay_puppet_actor(int id) { (void)id; return 0; }
'''

HARNESS = r'''
#include "netplay_shots.c"

int hos_netplay_shots_out(int session, uint32_t scene, unsigned variant, const NpShot *e, size_t n) {
    (void)session, (void)scene, (void)variant, (void)e;
    return (int)n;
}
size_t hos_netplay_shots_in(int session, uint32_t scene, unsigned variant, uint8_t *sender, NpShot *out, size_t cap) {
    (void)session, (void)scene, (void)variant, (void)sender, (void)out, (void)cap;
    return 0;
}

static int failures;
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL %d: %s\n", __LINE__, #x); failures++; } } while (0)

static void put64(uint64_t a, uint64_t v) { memcpy(GP(a), &v, 8); }
static void put32(uint64_t a, uint32_t v) { memcpy(GP(a), &v, 4); }
static void putv(uint64_t a, float x, float y, float z) { const float v[3] = {x, y, z}; memcpy(GP(a), v, 12); }
static NpShot word(uint32_t id, uint8_t what, uint8_t step, uint8_t flags, uint32_t seq, float x) {
    NpShot w;
    memset(&w, 0, sizeof w);
    w.id = id, w.what = what, w.step = step, w.flags = flags, w.seq = seq, w.pos[0] = x, w.rot[3] = 1.0f;
    return w;
}
static Copy *find(uint8_t sender, uint32_t id) {
    for (int i = 0; i < COPIES_MOST; i++)
        if (copies[i].phase != C_FREE && copies[i].sender == sender && copies[i].id == id) return &copies[i];
    return NULL;
}

int main(void) {
    /* another's words */
    NpShot w = word(5, NP_SHOT_BOMB, NP_SHOT_MOVE, NP_SHOT_HELD, 1, 1.0f);
    hear(2, &w, fake_now, 0);
    Copy *k = find(2, 5);
    CHECK(k && k->phase == C_WANT && k->held && wants_stand(k) == 1);   /* (in its thrower's hands: its stand-in) */
    stand_missing[NP_SHOT_BOMB] = 1;
    CHECK(k && wants_stand(k) == -1);   /* (a build with none: shown once thrown) */
    stand_missing[NP_SHOT_BOMB] = 0;
    k->phase = C_FREE;
    stand_missing[NP_SHOT_BOMB] = 1;
    hear(2, &w, fake_now, 0);
    CHECK(!find(2, 5));   /* (held, no stand-in: nothing made yet) */
    stand_missing[NP_SHOT_BOMB] = 0;
    w = word(5, NP_SHOT_BOMB, NP_SHOT_MOVE, 0, 2, 2.0f);
    hear(2, &w, fake_now, 0);
    k = find(2, 5);
    CHECK(k && k->phase == C_WANT && k->what == NP_SHOT_BOMB && k->pos[0] == 2.0f && !k->blow_due && !k->gone_due && !k->held &&
          wants_stand(k) == 0);
    w = word(5, NP_SHOT_BOMB, NP_SHOT_MOVE, 0, 1, 9.0f);
    hear(2, &w, fake_now, 0);
    CHECK(k && k->pos[0] == 2.0f);   /* (older: dropped) */
    w = word(5, NP_SHOT_BOMB, NP_SHOT_MOVE, 0, 3, 3.0f);
    w.rot[3] = 0.0f;
    hear(2, &w, fake_now, 0);
    CHECK(k && k->pos[0] == 3.0f && k->rot[3] == 1.0f);   /* (newer; no rotation said: upright) */
    w = word(5, NP_SHOT_BOMB, NP_SHOT_BLOWN, 0, 4, 4.0f);
    hear(2, &w, fake_now, 0);
    CHECK(k && k->blow_due && k->pos[0] == 4.0f);
    end_copy(k, fake_now);
    w = word(5, NP_SHOT_BOMB, NP_SHOT_MOVE, 0, 5, 5.0f);
    hear(2, &w, fake_now, 0);
    CHECK(k->phase == C_ENDED && k->pos[0] == 4.0f);   /* (its end is had: late words dropped) */
    w = word(6, NP_SHOT_BOMBCHU, NP_SHOT_GONE, 0, 1, 0.0f);
    hear(2, &w, fake_now, 0);
    CHECK(!find(2, 6));   /* (gone, never shown) */
    w = word(7, NP_SHOT_BOMBCHU, NP_SHOT_BLOWN, 0, 1, 7.0f);
    hear(3, &w, fake_now, 0);
    CHECK(find(3, 7) && find(3, 7)->blow_due && find(3, 7)->phase == C_WANT);   /* (blown, never shown: made there, then blown) */
    w = word(8, 4, NP_SHOT_MOVE, 0, 1, 0.0f);
    hear(3, &w, fake_now, 0);
    CHECK(!find(3, 8));   /* (a kind not known) */
    w = word(9, NP_SHOT_BOOMERANG, NP_SHOT_MOVE, 0, 1, 1.0f);
    hear(3, &w, fake_now, 0);
    CHECK(find(3, 9) && wants_stand(find(3, 9)) == 1);   /* (a boomerang: its stand-in, never the game's own) */
    w = word(9, NP_SHOT_BOOMERANG, NP_SHOT_BLOWN, 0, 2, 1.0f);
    hear(3, &w, fake_now, 0);
    CHECK(find(3, 9) && !find(3, 9)->blow_due && find(3, 9)->gone_due);   /* (nothing to blow: gone) */
    w = word(10, NP_SHOT_BOMB, NP_SHOT_BLOWN, 0, 3, 1.0f);
    w.flags = NP_SHOT_HELD;
    hear(3, &w, fake_now, 0);
    CHECK(find(3, 10) && find(3, 10)->blow_due && wants_stand(find(3, 10)) == 0);   /* (blown in the hands: the game's own, to blow) */
    w = word(5, NP_SHOT_BOMB, NP_SHOT_MOVE, 0, 1, 1.0f);
    hear(4, &w, fake_now, 0);
    CHECK(find(4, 5) && find(4, 5) != k);   /* (another sender's id 5: another copy) */
    for (uint32_t id = 100; id < 140; id++) {
        w = word(id, NP_SHOT_BOMB, NP_SHOT_MOVE, 0, 1, 0.0f);
        hear(5, &w, fake_now, 0);
    }
    int used = 0;
    for (int i = 0; i < COPIES_MOST; i++) used += copies[i].phase != C_FREE;
    CHECK(used == COPIES_MOST && words_lost > 0);   /* (24 at most) */

    /* the guard: a Life, its resource's name, the hit record (its attacker's handle and id, the attacker's place) */
    const uint64_t L = GUEST_BASE + 0x1000, R = GUEST_BASE + 0x3000, H = GUEST_BASE + 0x5000;
    put64(L + 16, R), memcpy(GP(R + 88), "Enemy_Octorok", 14);
    put64(L + HIT_HANDLE, H), put32(L + HIT_HANDLE_ID, 7), putv(L + HIT_FROM, 50, 0, 0);
    CHECK(hos_netplay_shot_guard(NULL, L) == 0);   /* (no copy marked) */
    Mark m = {H, 7, {10, 10, 10}, fake_now + 1000000000LL};
    publish_marks(&m, 1);
    CHECK(hos_netplay_shot_guard(NULL, L) == 1);   /* (its attacker a copy) */
    put32(L + HIT_HANDLE_ID, 8);
    CHECK(hos_netplay_shot_guard(NULL, L) == 0);   /* (another actor of that handle: not the copy) */
    put64(L + HIT_HANDLE, 0), putv(L + HIT_FROM, 10.5f, 10.2f, 10.1f);
    CHECK(hos_netplay_shot_guard(NULL, L) == 1);   /* (from a metre of a copy's place) */
    putv(L + HIT_FROM, 11.5f, 10, 10);
    CHECK(hos_netplay_shot_guard(NULL, L) == 0);   /* (further) */
    putv(L + HIT_FROM, 10, 10, 10);
    memcpy(GP(R + 88), "Player", 7);
    CHECK(hos_netplay_shot_guard(NULL, L) == 0);   /* (Link: hurt as by any bomb) */
    publish_lives(&L, 1);
    CHECK(hos_netplay_shot_guard(NULL, L) == 1);   /* (a Life the walk found on an Enemy_ actor) */
    publish_lives(NULL, 0);
    memcpy(GP(R + 88), "Enemy_Octorok", 14);
    fake_now += 2000000000LL;
    CHECK(hos_netplay_shot_guard(NULL, L) == 0);   /* (the mark's time is past) */
    m.until = fake_now + 1000000000LL;
    publish_marks(&m, 1);
    CHECK(hos_netplay_shot_guard(NULL, L) == 1);
    marks_seq++;
    CHECK(hos_netplay_shot_guard(NULL, L) == 0);   /* (being written: left as it is) */
    marks_seq++;
    CHECK(hos_netplay_shot_guard(NULL, L) == 1);
    publish_marks(NULL, 0);
    CHECK(hos_netplay_shot_guard(NULL, L) == 0);
    CHECK(guard_cancelled >= 4 && guard_by_place >= 1 && guard_not_enemy >= 1);

    /* held: over Link's head (no Lifter read) */
    const float link[3] = {0, 0, 0}, over[3] = {0.2f, 1.5f, 0.1f}, aside[3] = {2.0f, 1.5f, 0.0f}, low[3] = {0.2f, 0.1f, 0.0f};
    CHECK(held_by(GUEST_BASE + 0x8000, GUEST_BASE + 0x9000, over, link) == 1);
    CHECK(held_by(GUEST_BASE + 0x8000, GUEST_BASE + 0x9000, aside, link) == 0);
    CHECK(held_by(GUEST_BASE + 0x8000, GUEST_BASE + 0x9000, low, link) == 0);

    /* the protocol */
    CHECK(sizeof(NpShot) == 52 && np_obj_entry(NP_EV_SHOT) == 0 && NP_SHOTS_MOST >= 32);
    printf("SHOTS %d\n", failures);
    return failures != 0;
}
'''


def check_patch():
    head = '#include "a64.h"\n'
    hearts = ("    if ((uint32_t)c->x[12] < (uint32_t)c->x[11] && hos_oot_hearts_enabled() &&\n"
              "        c->x[13] == recomp_load64(c,c->x[19] + 7184) + 8)\n        c->x[12] = c->x[11];\n")
    lifted = (head + "void f_804bd8c0(Ctx *__restrict A64_NOESC c) {\n"
              "L_804bdcdc:;\n" + oot_patches.DAMAGE_SUB +
              "    { uint64_t _a=c->x[8], _b=8ULL; uint64_t _r=_a+_b; c->x[13]=_r; }\n" + hearts + oot_patches.LIFE_CAS + "\n"
              "L_804bdeb8:;\n"
              "    { uint64_t _a=c->x[11],_b=((uint64_t)(uint32_t)(((uint32_t)(c->x[10])) << 0)),_r=_a+_b; _r&=0xFFFFFFFFULL; c->x[12]=_r; }\n"
              + hearts + oot_patches.LIFE_CAS + "\n"
              "L_804bdeac:;\n"
              "}\n")
    damaged, n = oot_patches.patch_damage(lifted)
    check(n == 1, "the Damage taken row's patch did not take the fixture")
    for before in (lifted, damaged):   # (alone, and after the Damage taken row's guard)
        out, n = oot_patches.patch_shot_guard(before)
        check(n == 1 and out.count(oot_patches.SHOT_GUARD) == 1 and out.count(oot_patches.SHOT_DECL) == 1,
              "oot_patches.py: the shot guard is not put in once")
        first = out.index(oot_patches.LIFE_CAS)
        check(out.index(oot_patches.SHOT_GUARD) + len(oot_patches.SHOT_GUARD) == first,
              "oot_patches.py: the shot guard is not right before the hit's write")
        check(oot_patches.patch_shot_guard(out) == (out, 1), "oot_patches.py: a second run does not find the shot guard")
        check(out.replace(oot_patches.SHOT_GUARD, "").replace(oot_patches.SHOT_DECL, "") == before,
              "oot_patches.py: the shot guard changed more than its own lines")
        if before is damaged:
            check(out.index(oot_patches.DAMAGE_GUARD) < out.index(oot_patches.SHOT_GUARD),
                  "oot_patches.py: the shot guard is not after the Damage taken row's")
            check(oot_patches.patch_damage(out) == (out, 1), "oot_patches.py: the Damage taken row's patch does not find itself after the shot guard")
    for other in (lifted.replace("f_804bd8c0", "f_804bd8d0"), lifted.replace(oot_patches.DAMAGE_SUB, ""),
                  lifted.replace(oot_patches.LIFE_CAS + "\nL_804bdeac:;", "L_804bdeac:;")):
        check(oot_patches.patch_shot_guard(other) == (other, 0), "oot_patches.py: the shot guard went into other code")
    guard = oot_patches.SHOT_GUARD
    check(guard.index("c->x[13] == recomp_load64(c,c->x[19] + 7184) + 8") < guard.index("hos_netplay_shot_guard("),
          "oot_patches.py: the host is asked before the write is known to be a life's")
    check("c->x[12] = c->x[11];" in guard, "oot_patches.py: the shot guard does not leave the life as it was")
    src = (ROOT / "nx2" / "oot_patches.py").read_text(encoding="utf-8")
    check("guarded, found = patch_shot_guard(out)" in src and src.index("damaged, found = patch_damage(out)") < src.index("guarded, found = patch_shot_guard(out)"),
          "oot_patches.py: the shot guard is not patched in after the Damage taken row")


def check_source():
    proto = (HOST / "netplay_proto.h").read_text(encoding="utf-8")
    net = (HOST / "netplay.c").read_text(encoding="utf-8")
    shots = (HOST / "netplay_shots.c").read_text(encoding="utf-8")
    pup = (HOST / "netplay_puppet.c").read_text(encoding="utf-8")
    check("NP_EV_SHOT = 9," in proto, "netplay_proto.h: NP_EV_SHOT is not 9")
    entry = proto[proto.index("static inline size_t np_obj_entry"):]
    entry = entry[:entry.index("}")]
    check("NP_EV_SHOT" not in entry, "netplay_proto.h: NP_EV_SHOT is an enemies' event (a server with their rules would take it)")
    recv = net[net.index("(p[1] | p[2] << 8) == NP_EV_SHOT"):]
    recv = recv[:recv.index("return 1;\n    case")]
    check("h.scene == objs_in_scene && h.variant == objs_in_variant" in recv and "h.count > SHOT_EVENT_MOST" in recv and
          "n != 3 + sizeof h + (size_t)h.count * sizeof(NpShot)" in recv, "netplay.c: another's shots are kept unchecked, or of another map")
    send = net[net.index("(the thrown things: all of them"):]
    send = send[:send.index("AcquireSRWLockExclusive(&objs_lock);   /* (HERE")]
    check("shots_out[at].scene == scene_sent && shots_out[at].variant == variant_sent" in send and "NP_EV_SHOT" in send,
          "netplay.c: ours are sent while their map is not the network's")
    check("shots_out_r = shots_out_w, shots_in_r = shots_in_w;" in net and "objs_in_r = objs_in_w, shots_in_r = shots_in_w;" in net,
          "netplay.c: a join's or a map's shots are kept past it")
    check('getenv("HOS_NETPLAY_SHOTS")' in shots and 'atoi(getenv("HOS_NETPLAY_SHOTS")) == 1' in shots and "if (!share && !probe) return;" in shots,
          "netplay_shots.c: on without HOS_NETPLAY_SHOTS=1")
    check("c->x[30] == FRAME_RARE_RETURN" in shots, "netplay_shots.c: twice in a frame when the frame's head fires twice")
    check("const int paused = oot_paused(), acting = !paused && !event;" in shots and "if (acting && self) act(c, now, probe);" in shots,
          "netplay_shots.c: copies made or placed in the pause menu or an event")
    check("#define CREATE_FN 0x80392a70ULL" in shots and "#define SET_MATRIX_FN 0x804e6580ULL" in shots and "*(int32_t *)GP(l) = 0;" in shots,
          "netplay_shots.c: a copy is not the game's own actor, placed by its setter and blown by its life")
    check("hos_region_alloc(" in shots, "netplay_shots.c: guest memory not from hos_region_alloc")
    check("if (s & 1) return 0;" in shots and "__atomic_load_n(&marks_seq, __ATOMIC_RELAXED) != s" in shots,
          "netplay_shots.c: the guard reads the marks outside the sequence lock")
    guard = shots[shots.index("int hos_netplay_shot_guard(Ctx *c, uint64_t life) {"):]
    guard = guard[:guard.index("\n}\n")]
    check("hos_log" not in guard, "netplay_shots.c: the guard logs (any thread, each hit)")
    check(guard.index("if (!how) return 0;") < guard.index("life_named_enemy(life)"), "netplay_shots.c: the guard reads names before a copy is found")
    frame = pup[pup.index("void hos_netplay_frame(Ctx *c) {"):]
    check(frame.index("hos_netplay_mobs_frame(c, event, map_since, scene_now, variant_now);") <
          frame.index("hos_netplay_shots_frame(c, event, map_since, scene_now, variant_now);"), "netplay_puppet.c: the shots are not run after the enemies")
    change = frame[frame.index("if (!in_map || strcmp(map, map_now)) {"):]
    change = change[:change.index("return;")]
    check("hos_netplay_shots_forget();" in change, "netplay_puppet.c: a new map keeps the old one's copies' marks")


def cc_command(cc):
    if cc.endswith("zig") or cc.endswith("zig.exe"):
        return [cc, "cc"]
    return [cc]


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--cc", default=os.environ.get("CC", "gcc"))
    a = p.parse_args()
    check_patch()
    check_source()
    with tempfile.TemporaryDirectory(prefix="netplay-shots-") as t:
        tmp = Path(t).resolve()
        (tmp / "hos.h").write_text(STUB, encoding="utf-8", newline="\n")
        shutil.copy(HOST / "netplay_shots.c", tmp / "netplay_shots.c")
        (tmp / "shots_test.c").write_text(HARNESS, encoding="utf-8", newline="\n")
        exe = tmp / "shots_test"
        windows = os.name == "nt"
        extra = {"creationflags": subprocess.CREATE_NO_WINDOW | subprocess.BELOW_NORMAL_PRIORITY_CLASS} if windows else {}
        build = subprocess.run([*cc_command(a.cc), "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function", "-I", str(tmp),
                                "-I", str(HOST), str(tmp / "shots_test.c"), "-o", str(exe), "-lm"], **extra)
        check(build.returncode == 0, "the shots harness did not compile: see the compiler's output above")
        if build.returncode == 0:
            run = subprocess.run([str(exe)], capture_output=True, text=True, encoding="utf-8", **extra)
            print(run.stderr, end="")
            check(run.returncode == 0 and "SHOTS 0" in run.stdout, "the shots harness's checks failed")
    if failures:
        print("FAILED: %d" % len(failures))
        sys.exit(1)
    print("PASS: netplay shots: another's words make, move, blow and end a copy; the guard takes a hit off an enemy alone, from a "
          "copy, while it is marked; the patch; the network keeps its map's alone")


if __name__ == "__main__":
    main()
