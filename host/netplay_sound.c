/* SPDX-License-Identifier: GPL-3.0-or-later
   ((Triforce) NetPlay, sounds) What a player's Link sounds in his own game (his voice, his sword and items, his jumps, rolls and
   falls, his hurt, the Ocarina's notes he plays) heard in the other games of the same map, from his puppet there, placed and
   faded with distance as the game does any actor's sound (Amber, 12-07). Squadala's way and addresses (lichii/hook/
   coop_link_sound.h, coop_puppet_sound.h; GPL-3.0 as this):
   - Caught: xlink2's searchAndEmit (main+0x440630, f_80460630: user, &asset, &handle, 0), which starts the named sounds and
     effects the game's code plays, from any of its threads (nx2/oot_patches.py hooks its head: hos_netplay_sound_emit). One on
     our Link's own sound (SLink) user ([[[link + 0x270] + 0x68] + 0x78]), or on the game's "Ocarina" user (its resource's name
     [[user + 0x58] + 0x10]: the notes are played there, not on Link's), is kept by its asset's name ([[x1]], a char *); never
     one this file starts itself. So is one on the sound user of a piece in our Link's hand slots (his EquipmentUser's slots 0
     to 7: host/netplay_puppet.c hos_netplay_hand_piece), with its slot (NP_SOUND_PIECE): what the game plays on the piece
     itself, not on Link (the lab, 12-10, every item used beside another game: the Deku Stick's and the Megaton Hammer's swing
     AttackSwing, the Slingshot's and the Bow's Draw/Charge and Release1, the Hookshot's HookAim, ShotStart and chain loops).
     And each frame, the events our Link's user runs (a list at user + 0x28): one not there the
     frame before is a sound started, by its asset's name: the animation's own sound events (a roll, a sword swing, his voice)
     start through xlink2's trigger path and never reach searchAndEmit (the lab, 12-08).
   - Sent: each name once in 80 ms, at most 20 a second (NP_EV_SOUND: NpObjs, then NpSound).
   - Played: on the sender's puppet's own sound user, by the game's own search (main+0x43db00: the user's asset accessor
     [[user + 0x58] + 0x18], &asset, the name) and emit; a piece's (NP_SOUND_PIECE) on the piece in the same hand slot of the
     puppet (NetPlay makes what its player takes out: host/netplay_puppet.c apply_hands), none when it holds none there; an
     Ocarina note (NP_SOUND_OCARINA) the puppet's user has not, on our
     game's "Ocarina" user (learned from our own notes, or before we play one found by the Ocarina module: Squadala's way).
     Not a name the puppet sounds itself (its animation's footsteps: learned from what its own user
     starts), nor one its user plays already. A name a user has not is not looked for again. Each sound started is stopped
     after 3 s (main+0x7cc120, &handle: a held loop's end is not sent), or sooner when its slot is wanted; a stale handle is
     left alone by the game. Received sounds wait for the frame's head (the game's thread); none while paused.
     - Never sent nor played: the player's own system sounds (own_only: the low-health beep HeartAlert, the hearts', the Lens
       of Truth's), which only that player hears in the solo game (Squadala's OwnOnly).
   HOS_NETPLAY_SOUNDS=0 keeps them (shared unless so); HOS_NETPLAY_SOUND_PROBE=1 logs each name's first catch and play, each
   name a puppet's user has not, what the puppets' own users emit (their animations' sounds), and a count every 10 s; =2 also
   every user and asset name pair the game starts, each once (where a sound is started), and the Ocarina modules the lookup
   finds. */
#include "hos.h"
#include "netplay_proto.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int oot_paused(void);                         /* host/radial_menu_game.c */
uint64_t oot_link_actor(void);                /* host/vr_game.c */
uint64_t hos_netplay_puppet_actor(int id);    /* host/netplay_puppet.c */
uint64_t hos_netplay_hand_piece(uint64_t actor, int k);
int hos_netplay_save_session(void);           /* host/netplay.c */
int hos_netplay_objs_self(void);
int hos_netplay_sounds_out(int session, uint32_t scene, unsigned variant, const NpSound *e, size_t n);
size_t hos_netplay_sounds_in(int session, uint32_t scene, unsigned variant, uint8_t *sender, NpSound *out, size_t cap);
int oot_game_rd(uint64_t a, void *out, size_t n);   /* host/oot_game.c: a read that never faults (VirtualQuery off the heap) */
uint64_t oot_game_ptr(uint64_t a);

#define SEARCH_FN 0x8045db00ULL   /* (main+0x43db00: accessor, &asset, name; bit 0 found) */
#define EMIT_FN 0x80460630ULL     /* (main+0x440630: user, &asset, &handle, 0) */
#define KILL_FN 0x807ec120ULL     /* (main+0x7cc120: &handle) */
#ifndef SOUND_ROOT_GOT
#define SOUND_ROOT_GOT 0x84c9e678ULL       /* (main+0x4c7e678: the cell of the sound root's cell) */
#endif
#ifndef OCARINA_VTABLE_GOT
#define OCARINA_VTABLE_GOT 0x84cabfd0ULL   /* (main+0x4c8bfd0: the Ocarina module's vtable; its objects hold it + 0x10) */
#endif
#define OCARINA_LOOK_NS 2000000000LL       /* (our Ocarina user looked for in the sound system at most this often) */
#define FRAME_RARE_RETURN 0x80706ddcULL   /* (the frame head's second caller's return, main+0x6e6ddc) */
#define SAME_NS 80000000LL        /* (a name again within this: one sound started twice) */
#define RATE_MOST 30              /* (names sent a second at most) */
#define LONGEST_NS 3000000000LL   /* (a sound played on a puppet stopped after this) */
#define CAUGHT_MOST 64            /* (the hook's ring: a frame's catches) */
#define PLAYING_MOST 32           /* (sounds played at once on every puppet) */
#define ASSETS_MOST 512           /* (names looked for in users) */
#define PLAYERS 32
#define SEEN_MOST 256             /* (names the probe has said) */

/* the guest cells the game's calls read and write: the name looked for, the asset found, the one emitted, each playing
   sound's handle */
#define B_NAME 0x0
#define B_FOUND 0x40
#define B_ASSET 0x48
#define B_HANDLES 0x80
#define B_FX (B_HANDLES + 8 * PLAYING_MOST)   /* ((Triforce) each fallen player's swirl's handle) */
#define B_HUM (B_FX + 16 * PLAYERS)   /* ((Triforce) each fallen player's beacon hum's handle) */
#define B_SIZE (B_HUM + 8 * PLAYERS)
static uint64_t block;
/* (a read of a pointer the game holds: anywhere in the guest window, as the game reads it (its stacks, names and users lie in
   regions of their own as well as on its heap)) */
static int ok(uint64_t a, uint64_t n) { return a >= 0x10000 && hos_guest_range(a, n); }
/* (a read of a word that may be no pointer at all (the Ocarina module's scan): the game's heap and program image alone,
   committed whole (host/hos_mem.c); a page of the rest of the window may be no one's: the scan read 0xc0000 through ok and the
   game ended, the lab 12-08) */
static int ok_strict(uint64_t a, uint64_t n) {
    return (a >= HOS_HEAP_BASE && a - HOS_HEAP_BASE < hos_heap_size && n <= hos_heap_size - (a - HOS_HEAP_BASE)) ||
           (a >= hos_image_base && a < hos_image_end && n <= hos_image_end - a);
}
static uint64_t ld64s(uint64_t a) { return ok_strict(a, 8) ? *(const uint64_t *)GP(a) : 0; }
static uint64_t ld64(uint64_t a) { return ok(a, 8) ? *(const uint64_t *)GP(a) : 0; }
static uint8_t ld8(uint64_t a) { return ok(a, 1) ? *(const uint8_t *)GP(a) : 0; }

/* an actor's sound (SLink) user, 0 none */
static uint64_t sound_user(uint64_t actor) {
    const uint64_t comps = actor ? ld64(actor + 0x270) : 0, xlink = comps ? ld64(comps + 0x68) : 0;
    return xlink ? ld64(xlink + 0x78) : 0;
}
/* ((Triforce) an actor's effect (ELink) user ([[[actor + 0x270] + 0x68] + 0x70], its flag +0x18 0x1000), 0 none */
static uint64_t effect_user(uint64_t actor) {
    const uint64_t comps = actor ? ld64(actor + 0x270) : 0, xlink = comps ? ld64(comps + 0x68) : 0, u = xlink ? ld64(xlink + 0x70) : 0;
    return u && ok(u, 0x60) && (*(const uint32_t *)GP(u + 0x18) & 0x1000) && ld64(u + 0x58) ? u : 0;
}
/* a user's resource's name into out ("Player_Child", "Ocarina"; empty unreadable) */
static void user_name(uint64_t user, char *out, size_t cap) {
    const uint64_t res = user ? ld64(user + 0x58) : 0, p = res ? ld64(res + 0x10) : 0;
    size_t i = 0;
    for (; p && i + 1 < cap && ok(p + i, 1) && ld8(p + i); i++) out[i] = (char)ld8(p + i);
    out[i] = 0;
}
static int is_ocarina_user(uint64_t user) {
    char n[16];
    user_name(user, n, sizeof n);
    return !strcmp(n, "Ocarina");
}
/* a real sound user named "Ocarina": its accessor, no effect user's flag (+0x18 0x1000), its running events' list closing (from
   +0x30 back to its head +0x28; a link's offset +0x3c) (Squadala's LooksLikeUser). Asked of words that may be no pointers:
   the user on the heap (as users are), the rest read by oot_game_rd, which never faults */
static int ocarina_user_ok(uint64_t user) {
    if (!user || !ok_strict(user, 0x60)) return 0;
    const uint64_t res = ld64s(user + 0x58);
    uint64_t name = 0, accessor = 0;
    char text[8];
    if (!res || !oot_game_rd(res + 0x10, &name, 8) || !oot_game_rd(res + 0x18, &accessor, 8) || !name || !accessor ||
        !oot_game_rd(name, text, 8) || memcmp(text, "Ocarina", 8))
        return 0;
    uint32_t flags;
    int32_t off;
    memcpy(&flags, GP(user + 0x18), 4), memcpy(&off, GP(user + 0x3c), 4);
    if ((flags & 0x1000) || off < 0 || off > 0x400) return 0;
    const uint64_t head = user + 0x28;
    uint64_t link = ld64s(user + 0x30);
    for (int i = 0; i <= 64 && link; i++, link = oot_game_ptr(link + 8))
        if (link == head) return 1;
    return 0;
}
/* (the probe's: a user's resource's name, read as above) */
static void user_name_s(uint64_t user, char *out, size_t cap) {
    const uint64_t res = user && ok_strict(user, 0x60) ? ld64s(user + 0x58) : 0, p = res ? oot_game_ptr(res + 0x10) : 0;
    out[0] = 0;
    if (p && oot_game_rd(p, out, cap - 1)) out[cap - 1] = 0;
    for (size_t i = 0; out[i]; i++)
        if (out[i] < ' ' || out[i] > '~') out[i] = 0;
}
/* our game's "Ocarina" user before our Link plays a note (learned from our own notes otherwise): the Ocarina module, an object
   of its vtable in a field or an array (s32 count, s32 capacity, entries) of the sound root's ([[main+0x4c7e678]]) first 0x200
   bytes or one of its children's, holds it at +0x40, or that object's +0x8 (Squadala's docs/puppet.md: the user the game
   plays its own notes on). Every word is read strictly */
/* (each object of that vtable there, distinct, into out: their count) */
static int modules_in(uint64_t object, uint64_t vt, uint64_t *out, int n, int cap) {
    for (uint64_t off = 0; off < 0x200 && n < cap; off += 8) {
        if (!ok_strict(object + off, 16)) break;
        uint64_t found[2] = {0, 0};
        const uint64_t p = ld64s(object + off);
        if (p && ld64s(p) == vt) found[0] = p;
        int32_t count, size;
        memcpy(&count, GP(object + off), 4), memcpy(&size, GP(object + off + 4), 4);
        const uint64_t data = count > 0 && count <= size && size <= 1024 ? ld64s(object + off + 8) : 0;
        for (int32_t i = 0; data && i < count && !found[1]; i++) {
            const uint64_t m = ld64s(data + 8 * (uint64_t)i);
            if (m && ld64s(m) == vt) found[1] = m;
        }
        for (int f = 0; f < 2 && n < cap; f++) {
            int had = !found[f];
            for (int j = 0; j < n && !had; j++) had = out[j] == found[f];
            if (!had) out[n++] = found[f];
        }
    }
    return n;
}
static uint64_t ocarina_from_module(int probe) {
    const uint64_t got = ld64s(OCARINA_VTABLE_GOT), root = ld64s(ld64s(SOUND_ROOT_GOT));
    if (!got || !root) return 0;
    uint64_t mods[8];
    int n = modules_in(root, got + 0x10, mods, 0, 8);
    for (uint64_t off = 0; off < 0x200 && n < 8; off += 8) {
        const uint64_t child = ld64s(root + off);
        if (child && child != root && !(child & 7)) n = modules_in(child, got + 0x10, mods, n, 8);
    }
    const uint64_t m = n ? mods[0] : 0, held = m ? ld64s(m + 0x40) : 0, inner = held ? ld64s(held + 8) : 0;
    for (int i = 0; probe >= 2 && i < n; i++) {   /* (the probe's: each module, and the "Ocarina" users its first 0x200 bytes hold) */
        const uint64_t h = ld64s(mods[i] + 0x40), in = h ? ld64s(h + 8) : 0;
        char hn[24], inn[24];
        user_name_s(h, hn, sizeof hn), user_name_s(in, inn, sizeof inn);
        hos_log("netplay: sounds: an Ocarina module %#llx (sound root %#llx): +0x40 %#llx '%s' (%s), its +0x8 %#llx '%s' (%s)",
                (unsigned long long)mods[i], (unsigned long long)root, (unsigned long long)h, hn, ocarina_user_ok(h) ? "a user" : "not one",
                (unsigned long long)in, inn, ocarina_user_ok(in) ? "a user" : "not one");
        for (uint64_t off = 0; off < 0x200; off += 8) {
            const uint64_t p = ld64s(mods[i] + off);
            if (p && ocarina_user_ok(p)) hos_log("netplay: sounds:   its +%#llx: an Ocarina user %#llx", (unsigned long long)off, (unsigned long long)p);
        }
    }
    return ocarina_user_ok(held) ? held : ocarina_user_ok(inner) ? inner : 0;
}
/* an asset's name at p into out: letters, digits and '_' alone, 1 to NP_SOUND_NAME_MOST of them (its length; 0 not a name) */
static size_t asset_name(uint64_t p, char *out) {
    size_t i = 0;
    for (; p && i <= NP_SOUND_NAME_MOST && ok(p + i, 1); i++) {
        const char ch = (char)ld8(p + i);
        if (!ch) break;
        if (!((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '_')) return 0;
        if (i < NP_SOUND_NAME_MOST) out[i] = ch;
    }
    if (!i || i > NP_SOUND_NAME_MOST) return 0;
    out[i] = 0;
    return i;
}

/* ---- the hook's side (any of the game's threads) ---- */
static volatile int share_on, probe_on;
static volatile uint64_t watch_user, ocarina_user;   /* (our Link's sound user, set each frame; the game's "Ocarina" user, learned) */
static volatile uint64_t puppet_users[PLAYERS];      /* (the probe's: each puppet's sound user) */
#define HAND_SLOTS 8
static volatile uint64_t piece_users[HAND_SLOTS];    /* (the sound users of the pieces our Link has in his hand slots, each frame) */
static volatile uint64_t watch_fx_user, piece_fx_users[HAND_SLOTS];   /* ((Triforce) their effect (ELink) users: effects shared too */
static volatile int replaying;                       /* (an emit of ours on a puppet or the Ocarina user: not caught) */
static struct {
    volatile uint32_t seq;   /* (the slot's write count + 1 once written) */
    uint8_t flags;
    char name[NP_SOUND_NAME_MOST + 1];
} caught[CAUGHT_MOST];
static volatile uint32_t caught_w;
static uint32_t caught_r;
static volatile uint32_t own_emits[PLAYERS];   /* (the probe's: the puppets' own sounds learned) */
/* (each puppet's own sounds: the names its user starts itself, from its animation (its footsteps): never played again from
   the network for it, so they do not sound twice) */
#define OWN_MOST 64
static volatile uint32_t own_set[PLAYERS][OWN_MOST];
static volatile uint32_t own_n[PLAYERS];
static uint32_t name_hash(const char *s) {
    uint32_t h = 2166136261u;
    for (; *s; s++) h = (h ^ (uint8_t)*s) * 16777619u;
    return h ? h : 1;
}
static int own_has(int id, uint32_t h) {
    const uint32_t n = __atomic_load_n(&own_n[id], __ATOMIC_ACQUIRE);
    for (uint32_t i = 0; i < n && i < OWN_MOST; i++)
        if (__atomic_load_n(&own_set[id][i], __ATOMIC_RELAXED) == h) return 1;
    return 0;
}
static void own_learn(int id, const char *name) {
    const uint32_t h = name_hash(name);
    if (own_has(id, h)) return;
    const uint32_t at = __atomic_fetch_add(&own_n[id], 1, __ATOMIC_ACQ_REL);
    if (at < OWN_MOST) __atomic_store_n(&own_set[id][at], h, __ATOMIC_RELEASE);
    if (__atomic_load_n(&probe_on, __ATOMIC_RELAXED) && at < 8) {
        __atomic_fetch_add(&own_emits[id], 1, __ATOMIC_RELAXED);
        hos_log("netplay: sounds: player %d's puppet sounds '%s' itself (its animation's): not played from the network for it", id, name);
    }
}
/* a name of ours into the ring (the hook's, any thread; the event watch's, the game's) */
/* (the player's own system sounds, which only that player hears in the solo game: the low-health beep HeartAlert (the game's
   heart check starts it on our Link's own sound user by name; in the lab, 12-10, another game played it on his puppet),
   the hearts' gain and loss, the Lens of Truth's. Never sent, never played on a puppet (a build before this still sends them).
   Squadala's list: lichii/hook/coop_link_sound.cpp OwnOnly, its tracker row 163) */
static const char *const own_only[] = {"HeartAlert", "HeartRecover", "HeartReduce", "GlassTruth_On", "GlassTruth_Off",
                                       "GlassTruth_MP_On", "GlassTruth_MP_Off", "GlassTruth_MP_Off_Equip", "GlassTruth_MP_Off_UnEquip"};
static int is_own_only(const char *name) {
    for (size_t i = 0; i < sizeof own_only / sizeof *own_only; i++)
        if (!strcmp(name, own_only[i])) return 1;
    return 0;
}
static void catch_name(const char *name, uint8_t flags) {
    if (is_own_only(name)) return;
    const uint32_t w = __atomic_fetch_add(&caught_w, 1, __ATOMIC_ACQ_REL);
    const uint32_t at = w % CAUGHT_MOST;
    caught[at].flags = flags;
    snprintf(caught[at].name, sizeof caught[at].name, "%s", name);
    __atomic_store_n(&caught[at].seq, w + 1, __ATOMIC_RELEASE);
}

/* nx2/oot_patches.py: searchAndEmit's head (x0 the user, x1 &asset) */
void hos_netplay_sound_emit(Ctx *c) {
    if (!share_on || __atomic_load_n(&replaying, __ATOMIC_ACQUIRE)) return;
    const uint64_t user = c->x[0];
    if (!user) return;
    uint8_t flags;
    {   /* ((Triforce) an effect on our Link's effect user or a piece's in his hands */
        int fx = user == __atomic_load_n(&watch_fx_user, __ATOMIC_RELAXED) ? 0 : -1;
        for (int k = 0; k < HAND_SLOTS && fx < 0; k++)
            if (user == __atomic_load_n(&piece_fx_users[k], __ATOMIC_RELAXED)) fx = 1 + k;
        if (fx >= 0) {
            char name[NP_SOUND_NAME_MOST + 1];
            if (asset_name(ld64(ld64(c->x[1])), name)) catch_name(name, (uint8_t)(NP_SOUND_EFFECT | (fx ? NP_SOUND_PIECE_OF(fx - 1) : 0)));
            return;
        }
    }
    if (user == __atomic_load_n(&watch_user, __ATOMIC_RELAXED)) flags = 0;
    else if (user == __atomic_load_n(&ocarina_user, __ATOMIC_RELAXED)) flags = NP_SOUND_OCARINA;
    else if (is_ocarina_user(user)) {   /* (the user the game plays its own notes on: ours from now on, over the module's) */
        const uint64_t was = __atomic_exchange_n(&ocarina_user, user, __ATOMIC_RELAXED);
        if (__atomic_load_n(&probe_on, __ATOMIC_RELAXED))
            hos_log("netplay: sounds: the game plays its notes on user %#llx (ours was %#llx)", (unsigned long long)user, (unsigned long long)was);
        flags = NP_SOUND_OCARINA;
    } else {
        int piece = -1;   /* (a piece in our Link's hand: the Deku Stick's swing, the hammer's, the Slingshot's pull and shot) */
        for (int k = 0; k < HAND_SLOTS && piece < 0; k++)
            if (user == __atomic_load_n(&piece_users[k], __ATOMIC_RELAXED)) piece = k;
        if (piece >= 0) {
            char name[NP_SOUND_NAME_MOST + 1];
            if (asset_name(ld64(ld64(c->x[1])), name)) catch_name(name, NP_SOUND_PIECE_OF(piece));
            return;
        }
        for (int id = 1; id < PLAYERS; id++)   /* (a puppet's own: the names its animation sounds itself, learned) */
            if (user == __atomic_load_n(&puppet_users[id], __ATOMIC_RELAXED)) {
                char own[NP_SOUND_NAME_MOST + 1];
                if (asset_name(ld64(ld64(c->x[1])), own)) own_learn(id, own);
                break;
            }
        if (probe_on >= 2) {   /* (the probe's catch-all: every user and asset name pair the game starts, each once) */
            char un[40], name[NP_SOUND_NAME_MOST + 1];
            user_name(user, un, sizeof un);
            if (!asset_name(ld64(ld64(c->x[1])), name)) snprintf(name, sizeof name, "?");
            uint32_t h = 2166136261u;
            for (const char *p = un; *p; p++) h = (h ^ (uint8_t)*p) * 16777619u;
            h = (h ^ 0xff) * 16777619u;
            for (const char *p = name; *p; p++) h = (h ^ (uint8_t)*p) * 16777619u;
            static volatile uint32_t pairs[1024];
            static volatile int pairs_n;
            int had = 0;
            const int n = __atomic_load_n(&pairs_n, __ATOMIC_ACQUIRE);
            for (int i = 0; i < n && !had; i++) had = __atomic_load_n(&pairs[i], __ATOMIC_RELAXED) == h;
            if (!had && n < 1024) {
                const int at = __atomic_fetch_add(&pairs_n, 1, __ATOMIC_ACQ_REL);
                if (at < 1024) {
                    __atomic_store_n(&pairs[at], h, __ATOMIC_RELEASE);
                    hos_log("netplay: sounds: the game starts '%s' on a user '%s' (user %#llx, flags %#x)", name, un, (unsigned long long)user,
                            ok(user + 0x18, 4) ? *(const uint32_t *)GP(user + 0x18) : 0u);
                }
            }
        }
        return;
    }
    char name[NP_SOUND_NAME_MOST + 1];
    if (!asset_name(ld64(ld64(c->x[1])), name)) return;
    catch_name(name, flags);
}

/* ---- the game's thread ---- */
/* a game function called with x0..x3, from a frame of its own below ours: its x0 */
static uint64_t call4(Ctx *c, uint64_t fn, uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
    const A64Fn f = a64_lookup(fn);
    if (!f) return 0;
    const Ctx saved = *c;
    const uint64_t sp = (c->x[31] - 0x200) & ~15ULL;
    for (int i = 0; i < 4; i++) recomp_store64_sp(c, sp + 8 * (uint64_t)i, 0);
    c->x[31] = sp;
    c->x[0] = x0, c->x[1] = x1, c->x[2] = x2, c->x[3] = x3, c->x[4] = c->x[5] = c->x[6] = c->x[7] = 0;
    f(c);
    const uint64_t r = c->x[0];
    *c = saved;
    return r;
}

static struct {
    uint64_t user, asset;   /* (asset 0: the user has not that name) */
    char name[NP_SOUND_NAME_MOST + 1];
} assets[ASSETS_MOST];
static int n_assets;
static struct {
    int64_t at;   /* (0 free) */
    uint64_t user;
} playing[PLAYING_MOST];
static struct {
    char name[NP_SOUND_NAME_MOST + 1];
    int64_t at;
    uint8_t fx;
} recent[16];   /* (the names sent lately: one again within SAME_NS is the same sound) */
static int recent_at;
static double tokens = RATE_MOST;
static int64_t tokens_at;
static unsigned caught_n, sent_n, same_n, rate_n, lost_n, heard_n, played_n, missing_n, nopuppet_n, killed_n, own_skip_n, busy_n, nopiece_n;
static char seen[SEEN_MOST][NP_SOUND_NAME_MOST + 12];
static int n_seen;

/* the probe's: a name said once ("caught", "played", "missing") */
static int first(const char *what, const char *name) {
    char key[NP_SOUND_NAME_MOST + 12];
    snprintf(key, sizeof key, "%c%s", what[0], name);
    for (int i = 0; i < n_seen; i++)
        if (!strncmp(seen[i], key, NP_SOUND_NAME_MOST)) return 0;
    if (n_seen < SEEN_MOST) snprintf(seen[n_seen++], sizeof seen[0], "%s", key);
    return 1;
}

/* the asset of that name in that user (0 none: not looked for again) */
static uint64_t asset_of(Ctx *c, uint64_t user, const char *name) {
    for (int i = 0; i < n_assets; i++)
        if (assets[i].user == user && !strcmp(assets[i].name, name)) return assets[i].asset;
    const uint64_t res = ld64(user + 0x58), accessor = res ? ld64(res + 0x18) : 0;
    uint64_t asset = 0;
    if (accessor) {
        memset(GP(block + B_NAME), 0, 0x40), memcpy(GP(block + B_NAME), name, strlen(name));
        *(uint64_t *)GP(block + B_FOUND) = 0;
        if (call4(c, SEARCH_FN, accessor, block + B_FOUND, block + B_NAME, 0) & 1) asset = ld64(block + B_FOUND);
    }
    if (n_assets == ASSETS_MOST) n_assets = 0;   /* (full: looked for again) */
    assets[n_assets].user = user, assets[n_assets].asset = asset;
    snprintf(assets[n_assets].name, sizeof assets[0].name, "%s", name), n_assets++;
    return asset;
}

static void stop(Ctx *c, int k) {
    if (!playing[k].at) return;
    call4(c, KILL_FN, block + B_HANDLES + 8ULL * (uint64_t)k, 0, 0, 0);
    playing[k].at = 0, killed_n++;
}

/* the probe's: the asset names a user plays now (its running events: a list at user + 0x28, the first link at +0x30, each
   event at its link - s32 [user + 0x3c], its asset's name [[event + 0x30]], the next link [link + 8]), at most 8 */
static void playing_names(uint64_t user, char *out, size_t cap) {
    out[0] = 0;
    if (!user || !ok(user + 0x3c, 4)) return;
    const int32_t off = *(const int32_t *)GP(user + 0x3c);
    const uint64_t head = user + 0x28;
    uint64_t link = ld64(user + 0x30);
    size_t len = 0;
    for (int i = 0; link && link != head && i < 8; i++, link = ld64(link + 8)) {
        char name[NP_SOUND_NAME_MOST + 1];
        const uint64_t ev = link - (uint64_t)(int64_t)off, asset = ld64(ev + 0x30);
        if (!asset || !asset_name(ld64(asset), name)) snprintf(name, sizeof name, "?");
        const int w = snprintf(out + len, cap - len, "%s%s", len ? ", " : "", name);
        if (w < 0 || (size_t)w >= cap - len) break;
        len += (size_t)w;
    }
}
static uint64_t check_user;   /* (the probe's: a user to read a moment after a play of ours on it, the first ones) */
static int64_t check_at;
static int checks_left = 12;
static char check_name[NP_SOUND_NAME_MOST + 1];

/* a user's running events (as playing_names walks them): each one's event and asset, at most cap; their count */
static int events_of(uint64_t user, uint64_t *ev_out, uint64_t *asset_out, int cap) {
    int n = 0;
    if (!user || !ok(user + 0x3c, 4)) return 0;
    const int32_t off = *(const int32_t *)GP(user + 0x3c);
    const uint64_t head = user + 0x28;
    uint64_t link = ld64(user + 0x30);
    for (int i = 0; link && link != head && i < 64 && n < cap; i++, link = ld64(link + 8)) {
        const uint64_t ev = link - (uint64_t)(int64_t)off, asset = ld64(ev + 0x30);
        if (asset) ev_out[n] = ev, asset_out[n] = asset, n++;
    }
    return n;
}
/* whether a user plays a sound of that name now (a puppet's own animation sounds it already) */
static int user_plays(uint64_t user, const char *name) {
    uint64_t ev[24], asset[24];
    const int n = events_of(user, ev, asset, 24);
    char got[NP_SOUND_NAME_MOST + 1];
    for (int i = 0; i < n; i++)
        if (asset_name(ld64(asset[i]), got) && !strcmp(got, name)) return 1;
    return 0;
}
/* each frame: the sounds our Link's user started since the last frame, whatever started them (the AS's own events start
   most of his through xlink2's trigger path, not searchAndEmit: the lab, 12-08, a roll and a sword swing reached no emit):
   a running event that was not there the frame before is a sound started; a new user (a new map) is only read */
#define WATCH_EVENTS 24
typedef struct {
    uint64_t ev[WATCH_EVENTS], asset[WATCH_EVENTS], was;
    int n;
} Watch;
static Watch watch_snd, watch_fx[1 + HAND_SLOTS];   /* (our Link's sound user's; ((Triforce)) his effect user's, then each hand piece's) */
static unsigned watched_n;
static void watch_into(Watch *w, uint64_t user, uint8_t flags) {
    uint64_t ev[WATCH_EVENTS], asset[WATCH_EVENTS];
    const int n = user ? events_of(user, ev, asset, WATCH_EVENTS) : 0;
    if (user && user == w->was)
        for (int i = 0; i < n; i++) {
            int had = 0;
            for (int j = 0; j < w->n && !had; j++) had = w->ev[j] == ev[i] && w->asset[j] == asset[i];
            char name[NP_SOUND_NAME_MOST + 1];
            if (!had && asset_name(ld64(asset[i]), name)) catch_name(name, flags), watched_n++;
        }
    memcpy(w->ev, ev, sizeof ev), memcpy(w->asset, asset, sizeof asset), w->n = n, w->was = user;
}
static void watch_events(uint64_t user) { watch_into(&watch_snd, user, 0); }

/* another player's sound on its puppet (or a note on our game's Ocarina user) */
static void play(Ctx *c, uint8_t sender, const NpSound *e, int64_t now, int probe) {
    char name[NP_SOUND_NAME_MOST + 1];
    if (!e->len || e->len > NP_SOUND_NAME_MOST) return;
    memcpy(name, e->name, e->len), name[e->len] = 0;
    for (size_t i = 0; i < e->len; i++)
        if (!((name[i] >= 'a' && name[i] <= 'z') || (name[i] >= 'A' && name[i] <= 'Z') || (name[i] >= '0' && name[i] <= '9') || name[i] == '_')) return;
    if (is_own_only(name)) return;   /* (another player's own system sound: his alone) */
    heard_n++;
    const int fx = (e->flags & NP_SOUND_EFFECT) != 0;   /* ((Triforce) an effect: the effect users' */
    const uint64_t puppet = hos_netplay_puppet_actor(sender), user = fx ? effect_user(puppet) : sound_user(puppet);
    if (!user) {
        nopuppet_n++;
        return;
    }
    const int piece = (e->flags & NP_SOUND_PIECE) ? (int)NP_SOUND_SLOT(e->flags) : -1;
    uint64_t target = user;
    if (piece >= 0) {   /* (a piece's own sound: on the piece in that hand slot of the puppet, which its player holds there) */
        target = fx ? effect_user(hos_netplay_hand_piece(puppet, piece)) : sound_user(hos_netplay_hand_piece(puppet, piece));
        if (!target) {
            nopiece_n++;
            if (probe && first("no piece", name)) hos_log("netplay: sounds: player %u's '%s' is its piece's (hand slot %d): its puppet holds none there", sender, name, piece);
            return;
        }
    } else if (!fx && sender < PLAYERS && own_has(sender, name_hash(name))) {   /* (its own animation sounds it: not twice) */
        own_skip_n++;
        return;
    }
    if (user_plays(target, name)) {
        busy_n++;
        return;
    }
    uint64_t asset = asset_of(c, target, name);
    uint64_t oc = __atomic_load_n(&ocarina_user, __ATOMIC_RELAXED);
    static int64_t looked_at;
    if (!asset && (e->flags & NP_SOUND_OCARINA) && !oc && (!looked_at || now - looked_at >= OCARINA_LOOK_NS)) {
        looked_at = now;
        if ((oc = ocarina_from_module(probe))) {
            __atomic_store_n(&ocarina_user, oc, __ATOMIC_RELAXED);
            hos_log("netplay: sounds: our Ocarina user found by the Ocarina module (%#llx)", (unsigned long long)oc);
        }
    }
    if (!asset && (e->flags & NP_SOUND_OCARINA) && oc) target = oc, asset = asset_of(c, oc, name);
    if (!asset) {
        missing_n++;
        if (probe && first("missing", name)) {
            char un[32];
            user_name(target, un, sizeof un);
            hos_log("netplay: sounds: '%s' is not in player %u's puppet's %s ('%s')%s", name, sender, piece >= 0 ? "piece's sound user" : "sound user", un,
                    (e->flags & NP_SOUND_OCARINA) ? (oc ? " nor in our Ocarina user" : "; our Ocarina user not known yet") : "");
        }
        return;
    }
    int k = -1;
    for (int i = 0; i < PLAYING_MOST && k < 0; i++)
        if (!playing[i].at) k = i;
    if (k < 0) {   /* (all playing: the oldest stopped) */
        k = 0;
        for (int i = 1; i < PLAYING_MOST; i++)
            if (playing[i].at < playing[k].at) k = i;
        stop(c, k);
    }
    const uint64_t h = block + B_HANDLES + 8ULL * (uint64_t)k;
    memset(GP(h), 0, 8), *(uint8_t *)GP(h) = 0xff, *(uint16_t *)GP(h + 2) = 0xffff;   /* (the AI node's own start) */
    *(uint64_t *)GP(block + B_ASSET) = asset;
    __atomic_store_n(&replaying, 1, __ATOMIC_RELEASE);
    call4(c, EMIT_FN, target, block + B_ASSET, h, 0);
    __atomic_store_n(&replaying, 0, __ATOMIC_RELEASE);
    playing[k].at = now, playing[k].user = target, played_n++;
    if (probe && checks_left > 0 && !check_user)
        check_user = target, check_at = now + 50000000LL, checks_left--, snprintf(check_name, sizeof check_name, "%s", name);
    if (probe && first("played", name)) {
        char un[32];
        user_name(target, un, sizeof un);
        hos_log("netplay: sounds: player %u's '%s' played on %s ('%s')", sender, name,
                piece >= 0 ? "its puppet's piece" : target == user ? "its puppet" : "our Ocarina user", un);
    }
}

/* our catches since the last frame: sent (each name once in SAME_NS, RATE_MOST a second) when in a lobby */
static void send_caught(int session, int self, uint32_t scene, unsigned variant, int64_t now, int probe) {
    NpSound out[NP_SOUNDS_EVENT_MOST];
    size_t n = 0;
    tokens += (double)(now - tokens_at) / 1e9 * RATE_MOST, tokens_at = now;
    if (tokens > RATE_MOST) tokens = RATE_MOST;
    const uint32_t w = __atomic_load_n(&caught_w, __ATOMIC_ACQUIRE);
    if (w - caught_r > CAUGHT_MOST) lost_n += w - caught_r - CAUGHT_MOST, caught_r = w - CAUGHT_MOST;   /* (overrun: the oldest gone) */
    for (; caught_r != w; caught_r++) {
        const uint32_t at = caught_r % CAUGHT_MOST;
        if (__atomic_load_n(&caught[at].seq, __ATOMIC_ACQUIRE) != caught_r + 1) {   /* (still being written: the next frame) */
            if (w - caught_r < CAUGHT_MOST / 2) break;
            lost_n++;
            continue;
        }
        char name[NP_SOUND_NAME_MOST + 1];
        memcpy(name, caught[at].name, sizeof name);
        const uint8_t flags = caught[at].flags;
        caught_n++;
        if (probe && first("caught", name)) {
            char what[40] = "";
            if (flags & NP_SOUND_OCARINA) snprintf(what, sizeof what, " (an Ocarina note)");
            else if (flags & NP_SOUND_EFFECT) snprintf(what, sizeof what, " (an effect%s)", (flags & NP_SOUND_PIECE) ? ", a hand piece's" : "");
            else if (flags & NP_SOUND_PIECE) snprintf(what, sizeof what, " (hand slot %d's piece)", (int)NP_SOUND_SLOT(flags));
            hos_log("netplay: sounds: ours '%s'%s caught", name, what);
        }
        int again = 0;
        for (int i = 0; i < 16 && !again; i++) again = recent[i].at && now - recent[i].at < SAME_NS && !strcmp(recent[i].name, name) &&
                                                      recent[i].fx == (flags & NP_SOUND_EFFECT);
        if (again) {
            same_n++;
            continue;
        }
        if (tokens < 1.0 || n == NP_SOUNDS_EVENT_MOST) {
            rate_n++;
            continue;
        }
        tokens -= 1.0;
        snprintf(recent[recent_at].name, sizeof recent[0].name, "%s", name), recent[recent_at].at = now, recent[recent_at].fx = flags & NP_SOUND_EFFECT, recent_at = (recent_at + 1) % 16;
        memset(&out[n], 0, sizeof out[n]);
        out[n].len = (uint8_t)strlen(name), out[n].flags = flags, memcpy(out[n].name, name, out[n].len);
        n++;
    }
    if (n && self && hos_netplay_sounds_out(session, scene, variant, out, n)) sent_n += (unsigned)n;
}

/* host/netplay_puppet.c, the game's thread, once a frame while Link is in a steady map (event: one plays; map: when that map
   began; scene and variant: its place's np_scene_id, the map's np_place) */
void hos_netplay_sound_frame(Ctx *c, int event, int64_t map, uint32_t scene, unsigned variant) {
    static int checked, share, probe;
    if (!checked) {
        checked = 1;
        share = !getenv("HOS_NETPLAY_SOUNDS") || atoi(getenv("HOS_NETPLAY_SOUNDS")) != 0;   /* (on unless =0) */
        probe = getenv("HOS_NETPLAY_SOUND_PROBE") ? atoi(getenv("HOS_NETPLAY_SOUND_PROBE")) : 0;
        if (share && !(block = hos_region_alloc(B_SIZE, 0x1000))) share = 0, hos_log("netplay: sounds: no room for the game's calls: not shared");
        if (share) hos_log("netplay: sounds: our Link's sounds shared (HOS_NETPLAY_SOUNDS=0: not)%s", probe ? ", probed" : "");
        __atomic_store_n(&probe_on, probe, __ATOMIC_RELAXED), __atomic_store_n(&share_on, share, __ATOMIC_RELEASE);
    }
    if (!share) return;
    (void)event;
    const int64_t now = hos_now_ns();
    static int64_t ran_at;
    if (c->x[30] == FRAME_RARE_RETURN || (ran_at && now - ran_at < 2000000LL)) return;   /* (once a frame) */
    ran_at = now;
    const uint64_t our_user = sound_user(oot_link_actor());
    __atomic_store_n(&watch_user, our_user, __ATOMIC_RELAXED);
    for (int k = 0; k < HAND_SLOTS; k++) {   /* (the pieces in our Link's hands: their own sounds are ours too) */
        const uint64_t pu = sound_user(hos_netplay_hand_piece(oot_link_actor(), k));
        __atomic_store_n(&piece_users[k], pu != our_user ? pu : 0, __ATOMIC_RELAXED);
    }
    const uint64_t oc = __atomic_load_n(&ocarina_user, __ATOMIC_RELAXED);
    if (oc && !is_ocarina_user(oc)) __atomic_store_n(&ocarina_user, 0, __ATOMIC_RELAXED);   /* (gone: learned again) */
    static int64_t map_was = -1;
    if (map != map_was) {   /* (another map: its puppets and their users are new) */
        for (int k = 0; k < PLAYING_MOST; k++) stop(c, k);
        n_assets = 0, map_was = map, check_user = 0;
    }
    const int session = hos_netplay_save_session(), self = session ? hos_netplay_objs_self() : 0;
    if (!oot_paused()) watch_events(our_user);
    {   /* ((Triforce) our Link's effect user and his hand pieces': their effects caught too */
        const uint64_t fu = effect_user(oot_link_actor());
        __atomic_store_n(&watch_fx_user, fu, __ATOMIC_RELAXED);
        if (!oot_paused()) watch_into(&watch_fx[0], fu, NP_SOUND_EFFECT);
        for (int k = 0; k < HAND_SLOTS; k++) {
            const uint64_t pf = effect_user(hos_netplay_hand_piece(oot_link_actor(), k));
            __atomic_store_n(&piece_fx_users[k], pf != fu ? pf : 0, __ATOMIC_RELAXED);
            if (!oot_paused()) watch_into(&watch_fx[1 + k], pf != fu ? pf : 0, (uint8_t)(NP_SOUND_EFFECT | NP_SOUND_PIECE_OF(k)));
        }
    }
    send_caught(session, self, scene, variant, now, probe);
    for (int id = 1; id < PLAYERS; id++) __atomic_store_n(&puppet_users[id], sound_user(hos_netplay_puppet_actor(id)), __ATOMIC_RELAXED);
    if (self && !oot_paused()) {
        NpSound in[NP_SOUNDS_EVENT_MOST];
        uint8_t sender = 0;
        size_t got;
        for (int k = 0; k < 16 && (got = hos_netplay_sounds_in(session, scene, variant, &sender, in, NP_SOUNDS_EVENT_MOST)); k++)
            for (size_t i = 0; i < got; i++)
                if (sender != (uint8_t)self) play(c, sender, &in[i], now, probe);
    }
    for (int k = 0; k < PLAYING_MOST; k++)
        if (playing[k].at && now - playing[k].at >= LONGEST_NS) stop(c, k);
    {   /* ((Triforce) a fallen player a fairy can revive (down, not a fairy), while we have a Fairy to give: Farore's Wind's swirl
           (3.2 s) on their body, one started every 1.6 s, so two always play, each over the other's middle */
        int hos_netplay_peer_fallen(int id), hos_oot_have_fairy(void);
        static int have;
        static int64_t have_at;
        if (now - have_at > 250000000LL) have = hos_oot_have_fairy(), have_at = now;
        static uint64_t fx_user[PLAYERS];
        static int64_t fx_at[PLAYERS][2], last_at[PLAYERS];
        for (int id = 1; id < PLAYERS; id++) {
            const uint64_t u = self && have && !oot_paused() && hos_netplay_peer_fallen(id) ? effect_user(hos_netplay_puppet_actor(id)) : 0;
            if (fx_user[id] && u != fx_user[id]) {
                for (int k = 0; k < 2; k++)
                    if (fx_at[id][k]) call4(c, KILL_FN, block + B_FX + 16ULL * (uint64_t)id + 8ULL * (uint64_t)k, 0, 0, 0), fx_at[id][k] = 0;
                fx_user[id] = 0;
            }
            if (!u || (fx_user[id] && now - last_at[id] < 1600000000LL)) continue;
            const uint64_t asset = asset_of(c, u, "FaroreTrigger");
            if (!asset) continue;
            const int k = fx_at[id][0] <= fx_at[id][1] ? 0 : 1;   /* (the older: done by now) */
            const uint64_t h = block + B_FX + 16ULL * (uint64_t)id + 8ULL * (uint64_t)k;
            memset(GP(h), 0, 8), *(uint8_t *)GP(h) = 0xff, *(uint16_t *)GP(h + 2) = 0xffff;
            *(uint64_t *)GP(block + B_ASSET) = asset;
            __atomic_store_n(&replaying, 1, __ATOMIC_RELEASE);
            call4(c, EMIT_FN, u, block + B_ASSET, h, 0);
            __atomic_store_n(&replaying, 0, __ATOMIC_RELEASE);
            if (!fx_user[id]) hos_log("netplay: player %d down: the revive swirl on their body", id);
            fx_user[id] = u, fx_at[id][k] = now, last_at[id] = now;
        }
        uint64_t hos_netplay_hum_actor(int id);   /* (host/netplay_puppet.c: the beacon on the body: the warp point's hum, again as it ends) */
        static uint64_t hum_user[PLAYERS];
        static int64_t hum_at[PLAYERS];
        for (int id = 1; id < PLAYERS; id++) {
            const uint64_t h = block + B_HUM + 8ULL * (uint64_t)id;
            const uint64_t u = self && !oot_paused() ? sound_user(hos_netplay_hum_actor(id)) : 0;
            if (hum_user[id] && u != hum_user[id]) call4(c, KILL_FN, h, 0, 0, 0), hum_user[id] = 0;
            if (!u || now - hum_at[id] < 500000000LL) continue;
            char names[256];
            playing_names(u, names, sizeof names);
            if (hum_user[id] == u && strstr(names, "Farore_WarpMarker")) continue;
            const uint64_t asset = asset_of(c, u, "Farore_WarpMarker");
            if (!asset) {
                if (first("missing", "Farore_WarpMarker")) hos_log("netplay: the beacon's sound user has no Farore_WarpMarker");
                continue;
            }
            if (hum_user[id]) call4(c, KILL_FN, h, 0, 0, 0);
            memset(GP(h), 0, 8), *(uint8_t *)GP(h) = 0xff, *(uint16_t *)GP(h + 2) = 0xffff;
            *(uint64_t *)GP(block + B_ASSET) = asset;
            __atomic_store_n(&replaying, 1, __ATOMIC_RELEASE);
            call4(c, EMIT_FN, u, block + B_ASSET, h, 0);
            __atomic_store_n(&replaying, 0, __ATOMIC_RELEASE);
            if (!hum_user[id]) hos_log("netplay: player %d down: the beacon hums", id);
            hum_user[id] = u, hum_at[id] = now;
        }
    }
    if (check_user && now >= check_at) {   /* (the probe's: what the user we played on plays a moment later) */
        char names[256];
        playing_names(check_user, names, sizeof names);
        hos_log("netplay: sounds: 50 ms after '%s' was started, its user plays: %s", check_name, names[0] ? names : "nothing");
        check_user = 0;
    }
    static int64_t said_at;
    if (probe && now - said_at >= 10000000000LL) {
        said_at = now;
        unsigned own = 0;
        for (int id = 1; id < PLAYERS; id++) own += __atomic_load_n(&own_emits[id], __ATOMIC_RELAXED);
        hos_log("netplay: sounds: %u of ours caught (%u by their events), %u sent (%u the same sound again, %u over the rate, %u lost); "
                "%u heard, %u played, %u not in the user, %u its puppet sounds itself, %u already playing, %u with no puppet, "
                "%u with no piece in that hand, %u stopped; %u puppets' own sounds learned; our Ocarina user %s",
                caught_n, watched_n, sent_n, same_n, rate_n, lost_n, heard_n, played_n, missing_n, own_skip_n, busy_n, nopuppet_n,
                nopiece_n, killed_n, own, oc ? "known" : "not known yet");
    }
}
