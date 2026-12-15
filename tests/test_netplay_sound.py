"""NetPlay's sounds: what a player's Link sounds in his game is heard from his puppet in the other games of the same map
(host/netplay_sound.c the game, host/netplay.c the network, host/netplay_proto.h NP_EV_SOUND, nx2/oot_patches.py the hook;
no game).

- The protocol: NP_EV_SOUND is an event kind of its own (not an enemies' one: every server relays it to the lobby), its head
  an NpObjs (the map), its entries NpSound of 56 bytes (the asset's name, a flag for an Ocarina note or a held piece's sound
  and its hand slot).
- The harness builds host/netplay_sound.c itself against a stand-in for hos.h (guest memory an array; our Link, a puppet and
  the game's "Ocarina" sound user made in it; the game's search, emit and stop as stand-ins):
  - the emit hook keeps a name started on our Link's sound user, an Ocarina note on the "Ocarina" user (learned by its name),
    nothing on another user, nothing this file starts itself, and no name that is not one;
  - each name is sent once in 80 ms, at most 30 a second;
  - another player's sound is looked for in its puppet's sound user (once per name) and started there with the game's own
    emit; a note the puppet's user has not, on our Ocarina user (learned from our own notes, or found by the Ocarina module);
    one neither has is not started; each started sound is stopped after 3 s, and every one when the map changes;
  - the sounds our Link's user runs, however started, are caught as they start; a name the puppet sounds itself, or plays
    already, is not played again;
  - the player's own system sounds (the low-health beep HeartAlert, the hearts', the Lens of Truth's) are never sent, by the
    hook nor the event watch, and another player's are never played on his puppet;
  - a piece in our Link's hand (the Deku Stick, the hammer, the Slingshot...): its own sounds are sent with its hand slot, and
    another's are played on the piece in the same slot of his puppet (none there: not played); put away, it is not ours.
- The sources: the hook is one of NetPlay's, the frame runs after the breaks, the network keeps our map's sounds alone and
  sends ours at its tick, and the module is off unless HOS_NETPLAY_SOUNDS=1.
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
NX2 = ROOT / "nx2"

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
#define HOS_HEAP_BASE 0x1000000000ULL
static uint64_t hos_heap_size;   /* (no heap here: the whole stand-in guest is the program image's) */
static const uint64_t hos_image_base = GUEST_BASE, hos_image_end = GUEST_BASE + GUEST_SIZE;
static inline int64_t hos_now_ns(void) { return fake_now; }
static char last_log[512];
static inline void hos_log(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(last_log, sizeof last_log, fmt, ap);
    va_end(ap);
}
static inline uint64_t hos_region_alloc(uint64_t size, uint64_t align) { (void)size, (void)align; return GUEST_BASE + 0xf0000; }
static inline void recomp_store64_sp(Ctx *c, uint64_t a, uint64_t v) { (void)c, (void)a, (void)v; }
A64Fn a64_lookup(uint64_t fn);
int oot_paused(void) { return 0; }
'''

HARNESS = r'''
#define SOUND_ROOT_GOT (GUEST_BASE + 0x70000)
#define OCARINA_VTABLE_GOT (GUEST_BASE + 0x70008)
#include "netplay_sound.c"

static int failures;
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL %d: %s\n", __LINE__, #x); failures++; } } while (0)

int oot_game_rd(uint64_t a, void *out, size_t n) {   /* (the game's read that never faults: inside the stand-in guest alone) */
    if (!hos_guest_range(a, n)) return 0;
    memcpy(out, GP(a), n);
    return 1;
}
uint64_t oot_game_ptr(uint64_t a) {
    uint64_t p = 0;
    return oot_game_rd(a, &p, 8) ? p : 0;
}

static void put64(uint64_t a, uint64_t v) { memcpy(GP(a), &v, 8); }
static void put_str(uint64_t a, const char *s) { memcpy(GP(a), s, strlen(s) + 1); }

/* an actor whose sound user's resource is named `user_name`, its accessor having `assets` (names: their asset is the name's
   own address) */
#define LINK (GUEST_BASE + 0x10000)
#define PUPPET (GUEST_BASE + 0x20000)
#define OCARINA_USER (GUEST_BASE + 0x30000)
#define OTHER_USER (GUEST_BASE + 0x40000)
static const char *const PUPPET_ASSETS[] = {"Pl_Voice_Attack_S", "Pl_Swing_Sword", NULL};
static const char *const OCARINA_ASSETS[] = {"Ocarina_D", "Ocarina_F", NULL};
#define LINK_STICK (GUEST_BASE + 0x80000)     /* (a Deku Stick in our Link's hand slot 1, and one in the puppet's) */
#define PUPPET_STICK (GUEST_BASE + 0x90000)
static const char *const STICK_ASSETS[] = {"AttackSwing", NULL};
static uint64_t make_user(uint64_t base, const char *name) {   /* (the user at base, its resource at +0x100, its name at +0x200) */
    put64(base + 0x58, base + 0x100), put64(base + 0x100 + 0x10, base + 0x200), put_str(base + 0x200, name);
    put64(base + 0x100 + 0x18, base + 0x300);   /* (its accessor) */
    put64(base + 0x28, base + 0x28), put64(base + 0x30, base + 0x28);   /* (no events running: the list's head alone) */
    int32_t off = 0x10;
    memcpy(GP(base + 0x3c), &off, 4);   /* (an event's link at its +0x10) */
    return base;
}
/* the user's running events: these names (NULL ends), each an event at base + 0x600 + 0x80 k (its link +0x10, its asset +0x30 ->
   the asset at +0x40, whose first word is the name's address, +0x50) */
static void run_events(uint64_t user, const char *const *names) {
    uint64_t prev = user + 0x30;   /* (the first link's cell) */
    int k = 0;
    for (; names[k]; k++) {
        const uint64_t ev = user + 0x600 + 0x80ULL * (uint64_t)k, asset = ev + 0x40, text = ev + 0x50;
        put_str(text, names[k]), put64(asset, text), put64(ev + 0x30, asset);
        put64(prev, ev + 0x10), prev = ev + 0x10 + 8;   /* (the link: +0 unused here, +8 the next) */
    }
    put64(prev, user + 0x28);
}
static void make_actor(uint64_t a, uint64_t user) {   /* (components +0x400, the XLink component +0x500) */
    put64(a + 0x270, a + 0x400), put64(a + 0x400 + 0x68, a + 0x500), put64(a + 0x500 + 0x78, user);
}
static uint64_t accessor_of(uint64_t user) { return user + 0x300; }

/* the game's calls */
static int searches, emits, kills;
static uint64_t emit_user, emit_asset, kill_handle;
static uint64_t name_asset(const char *const *list, const char *name, uint64_t base) {
    for (int i = 0; list[i]; i++)
        if (!strcmp(list[i], name)) return base + 0x800 + 0x40ULL * (uint64_t)i;
    return 0;
}
static void fake_search(Ctx *c) {
    searches++;
    const char *name = (const char *)GP(c->x[2]);
    const uint64_t acc = c->x[0];
    uint64_t asset = 0;
    if (acc == accessor_of(PUPPET + 0x1000)) asset = name_asset(PUPPET_ASSETS, name, PUPPET);
    else if (acc == accessor_of(OCARINA_USER)) asset = name_asset(OCARINA_ASSETS, name, OCARINA_USER);
    else if (acc == accessor_of(PUPPET_STICK + 0x1000)) asset = name_asset(STICK_ASSETS, name, PUPPET_STICK);
    put64(c->x[1], asset);
    c->x[0] = asset != 0;
}
static void fake_emit(Ctx *c) {   /* (the game's emit, whose head is hooked: the hook runs first, as in the game) */
    hos_netplay_sound_emit(c);
    emits++, emit_user = c->x[0], emit_asset = ld64(c->x[1]);
}
static void fake_kill(Ctx *c) { kills++, kill_handle = c->x[0]; }
A64Fn a64_lookup(uint64_t fn) { return fn == SEARCH_FN ? fake_search : fn == EMIT_FN ? fake_emit : fn == KILL_FN ? fake_kill : 0; }

/* the rest of the game and the network */
uint64_t oot_link_actor(void) { return LINK; }
uint64_t hos_netplay_puppet_actor(int id) { return id == 2 ? PUPPET : 0; }
/* (the pieces in hand slot 1, the Deku Stick's: our Link's and the puppet's, 0 none) */
static uint64_t link_piece1, puppet_piece1;
uint64_t hos_netplay_hand_piece(uint64_t actor, int k) { return k != 1 ? 0 : actor == LINK ? link_piece1 : actor == PUPPET ? puppet_piece1 : 0; }
int hos_netplay_save_session(void) { return 1; }
int hos_netplay_objs_self(void) { return 1; }
int hos_netplay_peer_fallen(int id) { (void)id; return 0; }
uint64_t hos_netplay_hum_actor(int id) { (void)id; return 0; }
int hos_oot_have_fairy(void) { return 0; }
static NpSound sent[256];
static int n_sent;
int hos_netplay_sounds_out(int session, uint32_t scene, unsigned variant, const NpSound *e, size_t n) {
    (void)session, (void)scene, (void)variant;
    for (size_t i = 0; i < n && n_sent < 256; i++) sent[n_sent++] = e[i];
    return 1;
}
static NpSound inbox[8];
static int n_inbox;
static uint8_t inbox_sender = 2;
size_t hos_netplay_sounds_in(int session, uint32_t scene, unsigned variant, uint8_t *sender, NpSound *out, size_t cap) {
    (void)session, (void)scene, (void)variant;
    if (!n_inbox || (size_t)n_inbox > cap) return 0;
    const size_t n = (size_t)n_inbox;
    memcpy(out, inbox, n * sizeof *out), *sender = inbox_sender, n_inbox = 0;
    return n;
}

static Ctx ctx;
/* the game starts the asset named `name` on `user` (the hook sees it as the game's searchAndEmit head does) */
static void game_emit(uint64_t user, const char *name) {
    static int k;
    const uint64_t s = GUEST_BASE + 0x60000 + 0x80ULL * (uint64_t)(k++ % 64), asset = s + 0x40, cell = s + 0x70;
    put_str(s, name), put64(asset, s), put64(cell, asset);
    Ctx g;
    memset(&g, 0, sizeof g);
    g.x[0] = user, g.x[1] = cell;
    hos_netplay_sound_emit(&g);
}
static void frame(int64_t map) {
    ctx.x[30] = 0;
    hos_netplay_sound_frame(&ctx, 0, map, 0x1234, 0);
    fake_now += 16666667LL;
}
static void hear(const char *name, uint8_t flags) {
    memset(&inbox[n_inbox], 0, sizeof inbox[n_inbox]);
    inbox[n_inbox].len = (uint8_t)strlen(name), inbox[n_inbox].flags = flags, memcpy(inbox[n_inbox].name, name, strlen(name));
    n_inbox++;
}
static int sent_named(const char *name) {
    int n = 0;
    for (int i = 0; i < n_sent; i++) n += sent[i].len == strlen(name) && !memcmp(sent[i].name, name, sent[i].len);
    return n;
}
#define SEC 1000000000LL

int main(void) {
    putenv((char *)"HOS_NETPLAY_SOUNDS=1"), putenv((char *)"HOS_NETPLAY_SOUND_PROBE=1");
    const uint64_t link_user = make_user(LINK + 0x1000, "Player_Child"), puppet_user = make_user(PUPPET + 0x1000, "Player_Child");
    make_user(OCARINA_USER, "Ocarina"), make_user(OTHER_USER, "Enemy_Tektite");
    make_actor(LINK, link_user), make_actor(PUPPET, puppet_user);
    frame(1);   /* (the first: the module's own setup) */
    CHECK(share_on && watch_user == link_user);
    /* 1. caught: ours, by name; a note on the Ocarina user (learned); not another user's; not a name that is not one */
    game_emit(link_user, "Pl_Voice_Attack_S");
    game_emit(OTHER_USER, "En_Tektite_Jump");
    game_emit(OCARINA_USER, "Ocarina_D");
    game_emit(link_user, "Bad Name!");
    frame(1);
    CHECK(n_sent == 2 && sent_named("Pl_Voice_Attack_S") == 1 && sent_named("Ocarina_D") == 1 && ocarina_user == OCARINA_USER);
    CHECK(!(sent[0].flags & NP_SOUND_OCARINA) && (sent[1].flags & NP_SOUND_OCARINA));
    /* 2. the same name within 80 ms: one sound; after it: sent again */
    game_emit(link_user, "Pl_Swing_Sword");
    frame(1);
    game_emit(link_user, "Pl_Swing_Sword");
    frame(1);
    CHECK(sent_named("Pl_Swing_Sword") == 1 && same_n == 1);
    fake_now += SEC / 10;
    game_emit(link_user, "Pl_Swing_Sword");
    frame(1);
    CHECK(sent_named("Pl_Swing_Sword") == 2);
    /* 3. at most 30 a second */
    fake_now += 2 * SEC;
    frame(1);
    n_sent = 0;
    for (int i = 0; i < 45; i++) {
        char name[16];
        snprintf(name, sizeof name, "Pl_Step_%02d", i);
        game_emit(link_user, name);
    }
    frame(1);
    CHECK(n_sent == 30 && rate_n == 15);
    /* 4. another's sound: looked for in its puppet's user and started there; the game's own emit of it is not caught as ours */
    fake_now += 2 * SEC;
    n_sent = 0;
    hear("Pl_Voice_Attack_S", 0);
    frame(1);
    CHECK(searches == 1 && emits == 1 && emit_user == puppet_user && emit_asset == PUPPET + 0x800 && played_n == 1);
    frame(1);
    CHECK(n_sent == 0);
    hear("Pl_Voice_Attack_S", 0);
    frame(1);
    CHECK(searches == 1 && emits == 2);   /* (looked for once) */
    /* 5. a note the puppet's user has not: on our Ocarina user; one neither has: not started, not looked for again */
    hear("Ocarina_F", NP_SOUND_OCARINA);
    frame(1);
    CHECK(emits == 3 && emit_user == OCARINA_USER && emit_asset == OCARINA_USER + 0x840);
    hear("Pl_Nothing", 0);
    frame(1);
    hear("Pl_Nothing", 0);
    frame(1);
    CHECK(emits == 3 && missing_n == 2 && searches == 4);
    frame(1);
    CHECK(n_sent == 0);   /* (nothing played here was caught as ours) */
    /* 6. stopped after 3 s; every one when the map changes */
    const int kills_was = kills;
    fake_now += 3 * SEC;
    frame(1);
    CHECK(kills == kills_was + 3 && kill_handle >= block + B_HANDLES && kill_handle < block + B_SIZE);
    hear("Pl_Swing_Sword", 0);
    frame(1);
    CHECK(emits == 4);
    frame(2);
    CHECK(kills == kills_was + 4 && n_assets == 0);
    /* 7. a sound our Link's user runs, however it was started (the trigger path): caught once, as it starts */
    fake_now += 2 * SEC;
    frame(2);
    n_sent = 0;
    static const char *const roll[] = {"Pl_Roll", NULL}, *const roll_jump[] = {"Pl_Roll", "Pl_Voice_Jump", NULL};
    run_events(link_user, roll);
    frame(2);
    frame(2);
    CHECK(n_sent == 1 && sent_named("Pl_Roll") == 1 && watched_n == 1);
    run_events(link_user, roll_jump);
    frame(2);
    CHECK(n_sent == 2 && sent_named("Pl_Voice_Jump") == 1 && watched_n == 2);
    /* 8. a name the puppet sounds itself (its own user started it): not played again from the network */
    const int emits_was = emits;
    game_emit(puppet_user, "FootStep");
    hear("FootStep", 0);
    frame(2);
    CHECK(emits == emits_was && own_skip_n == 1);
    /* 9. a name its user plays already: not twice */
    static const char *const swing[] = {"Pl_Swing_Sword", NULL};
    run_events(puppet_user, swing);
    hear("Pl_Swing_Sword", 0);
    frame(2);
    CHECK(emits == emits_was && busy_n == 1);
    /* 10. a note when our Link has played none: our Ocarina user found by the Ocarina module (in an array of the sound root's
       child), the user at +0x8 of its +0x40 object (the bank's handle, no user itself) */
    {
        const uint64_t vt = GUEST_BASE + 0x71000, module = GUEST_BASE + 0x72000, handle = GUEST_BASE + 0x73000,
                       root = GUEST_BASE + 0x74000, child = GUEST_BASE + 0x75000, data = GUEST_BASE + 0x76000;
        put64(OCARINA_VTABLE_GOT, vt), put64(SOUND_ROOT_GOT, GUEST_BASE + 0x70010), put64(GUEST_BASE + 0x70010, root);
        put64(root + 0x20, child);
        const int32_t count_cap[2] = {2, 4};
        memcpy(GP(child + 0x30), count_cap, 8), put64(child + 0x38, data);
        put64(data, GUEST_BASE + 0x77000), put64(data + 8, module);
        put64(module, vt + 0x10), put64(module + 0x40, handle), put64(handle + 8, OCARINA_USER);
        ocarina_user = 0;
        hear("Ocarina_F", NP_SOUND_OCARINA);
        frame(2);
        CHECK(emits == emits_was + 1 && emit_user == OCARINA_USER && ocarina_user == OCARINA_USER);
        ocarina_user = 0, put64(handle + 8, OTHER_USER);   /* (no "Ocarina" user there: none taken) */
        fake_now += 2 * SEC;
        hear("Ocarina_F", NP_SOUND_OCARINA);
        frame(2);
        CHECK(emits == emits_was + 1 && ocarina_user == 0);
        /* our game plays a note itself on another "Ocarina" user: that one ours from now on, over the module's */
        ocarina_user = OCARINA_USER;
        const uint64_t own_oc = make_user(GUEST_BASE + 0x50000, "Ocarina");
        game_emit(own_oc, "Ocarina_A");
        frame(2);
        CHECK(ocarina_user == own_oc && sent_named("Ocarina_A") == 1);
    }
    /* 11. the player's own system sounds (the low-health beep, the hearts', the Lens's): never sent, by the hook nor the event
       watch, and another player's (an older build still sends them) never played on his puppet */
    {
        fake_now += 2 * SEC;
        frame(2);
        n_sent = 0;
        game_emit(link_user, "HeartAlert");
        game_emit(link_user, "GlassTruth_On");
        static const char *const beep[] = {"HeartReduce", NULL};
        run_events(link_user, beep);
        frame(2);
        frame(2);
        CHECK(n_sent == 0);
        const int emits_was2 = emits, heard_was = (int)heard_n;
        hear("HeartAlert", 0);
        frame(2);
        CHECK(emits == emits_was2 && (int)heard_n == heard_was);
        game_emit(link_user, "Pl_Voice_Attack_S");   /* (Link's own voice still is) */
        frame(2);
        CHECK(n_sent == 1 && sent_named("Pl_Voice_Attack_S") == 1);
    }
    /* 12. a piece in our Link's hand (slot 1: the Deku Stick): its own sounds sent with its slot; another's played on the same
       slot's piece of his puppet, not when it holds none there; put away, its sounds are no longer ours */
    {
        fake_now += 2 * SEC;
        frame(2);
        n_sent = 0;
        const uint64_t stick_user = make_user(LINK_STICK + 0x1000, "Weapon_DekuStick"),
                       pstick_user = make_user(PUPPET_STICK + 0x1000, "Weapon_DekuStick");
        make_actor(LINK_STICK, stick_user), make_actor(PUPPET_STICK, pstick_user);
        game_emit(stick_user, "AttackSwing");   /* (not in our hand yet: not ours) */
        frame(2);
        CHECK(n_sent == 0);
        link_piece1 = LINK_STICK;
        frame(2);   /* (our pieces' users read each frame) */
        game_emit(stick_user, "AttackSwing");
        frame(2);
        CHECK(n_sent == 1 && sent_named("AttackSwing") == 1 && (sent[0].flags & NP_SOUND_PIECE) && NP_SOUND_SLOT(sent[0].flags) == 1 &&
              !(sent[0].flags & NP_SOUND_OCARINA));
        const int e0 = emits;
        hear("AttackSwing", NP_SOUND_PIECE_OF(1));   /* (the puppet holds no stick: not played, not on its own user) */
        frame(2);
        CHECK(emits == e0 && nopiece_n == 1);
        puppet_piece1 = PUPPET_STICK;
        hear("AttackSwing", NP_SOUND_PIECE_OF(1));
        frame(2);
        CHECK(emits == e0 + 1 && emit_user == pstick_user && emit_asset == PUPPET_STICK + 0x800);
        frame(2);
        CHECK(n_sent == 1);   /* (played here, not caught as ours) */
        link_piece1 = 0;
        frame(2);
        fake_now += SEC / 5;
        game_emit(stick_user, "AttackSwing");   /* (put away: no longer ours) */
        frame(2);
        CHECK(n_sent == 1);
    }
    /* the protocol */
    CHECK(sizeof(NpSound) == 56 && np_obj_entry(NP_EV_SOUND) == 0 && NP_SOUNDS_EVENT_MOST * sizeof(NpSound) + 15 < NP_MAX_PAYLOAD);
    printf("SOUND %d\n", failures);
    return failures != 0;
}
'''


def check_source():
    proto = (HOST / "netplay_proto.h").read_text(encoding="utf-8")
    net = (HOST / "netplay.c").read_text(encoding="utf-8")
    snd = (HOST / "netplay_sound.c").read_text(encoding="utf-8")
    pup = (HOST / "netplay_puppet.c").read_text(encoding="utf-8")
    pat = (NX2 / "oot_patches.py").read_text(encoding="utf-8")
    check("NP_EV_SOUND = 11," in proto, "netplay_proto.h: NP_EV_SOUND is not 11")
    entry = proto[proto.index("static inline size_t np_obj_entry"):]
    entry = entry[:entry.index("}")]
    check("NP_EV_SOUND" not in entry, "netplay_proto.h: NP_EV_SOUND is an enemies' event")
    recv = net[net.index("(p[1] | p[2] << 8) == NP_EV_SOUND"):]
    recv = recv[:recv.index("ReleaseSRWLockExclusive(&objs_lock);")]
    check("h.scene == objs_in_scene && h.variant == objs_in_variant" in recv and "h.count > NP_SOUNDS_EVENT_MOST" in recv and
          "n != 3 + sizeof h + (size_t)h.count * sizeof(NpSound)" in recv, "netplay.c: another's sounds are kept unchecked, or of another map")
    send = net[net.index("(our Link's sounds: as they came"):]
    send = send[:send.index("AcquireSRWLockExclusive(&objs_lock);   /* (HERE")]
    check("sounds_out[at].scene == scene_sent && sounds_out[at].variant == variant_sent" in send and "NP_EV_SOUND" in send,
          "netplay.c: our sounds are sent while their map is not the network's")
    check("sounds_out_r = sounds_out_w, sounds_in_r = sounds_in_w;" in net and "sounds_in_r = sounds_in_w;" in net,
          "netplay.c: a join's or a map's sounds are kept past it")
    check('share = !getenv("HOS_NETPLAY_SOUNDS") || atoi(getenv("HOS_NETPLAY_SOUNDS")) != 0;' in snd and "if (!share) return;" in snd, "netplay_sound.c: not on unless HOS_NETPLAY_SOUNDS=0")
    check("c->x[30] == FRAME_RARE_RETURN" in snd, "netplay_sound.c: twice in a frame when the frame's head fires twice")
    check('EMIT_HEAD = "void f_80460630(Ctx *__restrict A64_NOESC c) {\\n"' in pat and
          '(EMIT_HEAD, EMIT_CALL, "extern void hos_netplay_sound_emit(Ctx *c);")' in pat, "oot_patches.py: searchAndEmit is not hooked")
    frame = pup[pup.index("void hos_netplay_frame(Ctx *c) {"):]
    check(frame.index("hos_netplay_breaks_frame(c, event, map_since, scene_now, variant_now);") <
          frame.index("hos_netplay_sound_frame(c, event, map_since, scene_now, variant_now);"), "netplay_puppet.c: the sounds are not run after the breaks")


def cc_command(cc):
    if cc.endswith("zig") or cc.endswith("zig.exe"):
        return [cc, "cc"]
    return [cc]


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--cc", default=os.environ.get("CC", "gcc"))
    a = p.parse_args()
    check_source()
    with tempfile.TemporaryDirectory(prefix="netplay-sound-") as t:
        tmp = Path(t).resolve()
        (tmp / "hos.h").write_text(STUB, encoding="utf-8", newline="\n")
        shutil.copy(HOST / "netplay_sound.c", tmp / "netplay_sound.c")
        (tmp / "sound_test.c").write_text(HARNESS, encoding="utf-8", newline="\n")
        exe = tmp / "sound_test"
        windows = os.name == "nt"
        extra = {"creationflags": subprocess.CREATE_NO_WINDOW | subprocess.BELOW_NORMAL_PRIORITY_CLASS} if windows else {}
        build = subprocess.run([*cc_command(a.cc), "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function", "-I", str(tmp),
                                "-I", str(HOST), str(tmp / "sound_test.c"), "-o", str(exe)], **extra)
        check(build.returncode == 0, "the sound harness did not compile: see the compiler's output above")
        if build.returncode == 0:
            run = subprocess.run([str(exe)], capture_output=True, text=True, encoding="utf-8", **extra)
            print(run.stderr, end="")
            check(run.returncode == 0 and "SOUND 0" in run.stdout, "the sound harness's checks failed")
    if failures:
        print("FAILED: %d" % len(failures))
        sys.exit(1)
    print("PASS: netplay sound: ours caught by name on our Link's user and the Ocarina's and by our Link's running events, once in "
          "80 ms, 30 a second; another's started on its puppet's user (a note on our Ocarina user), not one it sounds itself or "
          "plays already, looked for once, stopped after 3 s and with the map")


if __name__ == "__main__":
    main()
