/* (Triforce) The gameplay features' side of the pad (oot_pad.h): the ocarina's N64 controls, the ZL split and Link strafing
   as with ZL, without the Z stance */
#include "oot_pad.h"

#include <stdlib.h>
#include <string.h>

#include "hos.h"
#include "oot_game.h"
#include "../gpu/vk/oot_game_data.h"
#include "../gpu/vk/vk_api.h"

int rx_option(int id, int otherwise);
void rx_option_set(int id, int value);
uint64_t hos_region_alloc(uint64_t size, uint64_t align);   /* hos_mem.c: guest memory of our own */

static uint64_t now_ns(void) { return (uint64_t)hos_now_ns(); }

/* ---- the ocarina's N64 notes: the Ocarina Controls option's third choice (HOS_OPT_OCARINA_STICK), or the caller's hands
   (oot_pad_read), unless a gamepad was used after them; chosen while the ocarina is put away, kept while it is out. While Link
   plays the right stick's left, up, right and down play the game's Y, X, A and R notes and A its L (the game's Normal
   controls), the game's own L, R, X, Y and A none and the right stick no turn; the hint's icons follow (the game's own RS and
   A: hos_oot_ocarina_keys) ---- */
static volatile int g_ocarina_stick, g_n64;
int hos_ocarina_stick_on(void) { return g_n64; }
/* (the game's own Ocarina controls option, OptionData.OcarinaKeyAssign: its values "Game" (Normal, L R Y X A, the default) and
   "Performance" (Classic, R Y X A B). N64 plays on Normal's buttons: held there while it is on (chosen there, it is Game
   already); the player's own put back once the hands' N64 is over; looked at twice a second) */
static void ocarina_keys_normal(int n64, int chosen) {
    static uint32_t theirs;
    static uint64_t at;
    if (now_ns() - at < 500000000ull) return;
    at = now_ns();
    const OotDataMem m = oot_data_host_mem();
    const uint64_t e = oot_data_entry(&m, 6, 0x38, oot_data_hash("OptionData.OcarinaKeyAssign"));
    uint32_t v = 0;
    if (!e || !oot_game_rd(e + 0x1c, &v, 4)) return;
    const uint32_t normal = oot_data_hash("Game");
    {   /* (the player's own choice, Normal or Classic, told to the renderer: its songs' notes drawn with those buttons) */
        static int said = -1;
        const int classic = (theirs ? theirs : v) == oot_data_hash("Performance");
        if (classic != said) said = classic, rx_option_set(HOS_OPT_OCARINA_CLASSIC, classic);
    }
    if (n64 && v != normal) theirs = chosen ? 0 : v, oot_game_poke(e + 0x1c, &normal, 4);
    else if (!n64 && theirs) {
        if (v == normal) oot_game_poke(e + 0x1c, &theirs, 4);
        theirs = 0;
    }
}
/* (N64 a choice of the game's own Ocarina Controls option: its record in the options' list ([[[main's 0x84c9e2a8]]+0x500]: a
   count, then 0x28-byte records: +0 the option (13 OcarinaKeyAssign), +0x10 its choices' count, +0x18 their value ids (24
   Game, 25 Performance)) given a third, Game's again, in memory of our own: the game plays Normal under N64. Its label
   OcarinaKeyAssign_02 is ours (scripts/text_tweak)) */
static void option_list_n64(void) {
    static uint64_t ids;
    const uint64_t g = oot_game_ptr(0x84c9e2a8ULL), m = g ? oot_game_ptr(g) : 0, list = m ? oot_game_ptr(m + 0x500) : 0;
    int32_t n = 0;
    if (!list || !oot_game_rd(list, &n, 4) || n <= 0 || n > 64) return;
    const uint64_t recs = oot_game_ptr(list + 8);
    for (int i = 0; recs && i < n; i++) {
        const uint64_t r = recs + (uint64_t)i * 0x28;
        int32_t id = -1, count = 0;
        if (!oot_game_rd(r, &id, 4) || id != 13 || !oot_game_rd(r + 0x10, &count, 4)) continue;
        if (count != 2) return;
        if (!ids) {
            const uint64_t a = hos_region_alloc(0x10000, 0x10000);
            if (!a) return;
            static const int32_t three[3] = {24, 25, 24};
            if (!oot_game_poke(a, three, sizeof three)) return;
            ids = a;
        }
        const int32_t three_n = 3;
        oot_game_poke(r + 0x18, &ids, 8), oot_game_poke(r + 0x10, &three_n, 4);
        hos_log("ocarina: options: Ocarina Controls has N64 (its third choice)");
        return;
    }
}
/* nx2/oot_patches.py patch_option_label: f_833ef7f0, an option's choice labelled (x0 the item: +0x58 the option, +0x5c its
   choice). Ocarina Controls' N64 chosen or left: the Ocarina style (HOS_OPT_OCARINA_STICK); the game keeps Game for it, so
   shown anew (its choice back to 0, Normal: from N64 no step goes there) it is put back on N64 */
void hos_oot_option_label(Ctx *c) {
    const uint64_t item = c->x[0];
    uint32_t id = 0;
    int32_t at = 0;
    if (!oot_game_rd(item + 0x58, &id, 4) || id != 13 || !oot_game_rd(item + 0x5c, &at, 4)) return;
    static uint64_t was_item;
    static int32_t was = -1;
    const int fresh = item != was_item || was == 2;
    if (at == 0 && fresh && rx_option(HOS_OPT_OCARINA_STICK, 0)) {
        at = 2;
        oot_game_poke(item + 0x5c, &at, 4);
    } else if ((at == 2) != (rx_option(HOS_OPT_OCARINA_STICK, 0) != 0)) rx_option_set(HOS_OPT_OCARINA_STICK, at == 2);
    if (item != was_item || at != was)
        hos_log("ocarina: Ocarina Controls shows choice %d (the Ocarina style row %d)", at, rx_option(HOS_OPT_OCARINA_STICK, 0));
    was_item = item, was = at;
}
/* (nx2/oot_patches.py patch_ocarina_keys: f_833db570, the ocarina hint's five icons set, x1..x5 GuideKeyIcon's keys (0 None,
   1 A, 3 X, 4 Y, 5 L, 7 R, 27 RS): Normal's L R Y X A, with N64 none, none, none, RS and A, the game's own icons. The
   ocarina's screen, as it opens the notes' hint (from 0x8341086c, in x19): +0x278 1 while its songbook is open, which has its
   own controls, as the game has them and its hint says, not N64's) */
static volatile uint64_t g_ocarina_screen;
void hos_oot_ocarina_keys(Ctx *c) {
    if (c->x[1] != 5 || c->x[2] != 7 || c->x[3] != 4 || c->x[4] != 3 || c->x[5] != 1) return;
    if (c->x[30] == 0x8341086cULL) g_ocarina_screen = c->x[19];
    if (g_n64) c->x[1] = c->x[2] = c->x[3] = 0, c->x[4] = 27, c->x[5] = 1;
}
static void ocarina_notes(uint64_t *buttons, int32_t stick[4], int hands) {
    char st[48] = "";
    if (!rx_option(1, 0)) oot_link_state_at(st, 0x244);
    const int playing = !strncmp(st, "DemoOcarina", 11);
    static int was;
    if (!playing || !was) g_n64 = rx_option(HOS_OPT_OCARINA_STICK, 0) || hands;
    was = playing;
    ocarina_keys_normal(g_n64, rx_option(HOS_OPT_OCARINA_STICK, 0));
    option_list_n64();
    uint8_t songbook = 0;
    if (!playing) g_ocarina_screen = 0;
    else if (g_ocarina_screen) oot_game_rd(g_ocarina_screen + 0x278, &songbook, 1);
    /* (and while the game waits for a note (host/nn_hid.c hos_oc_wait): a warp's question after a song takes A as A) */
    extern volatile int hos_oc_wait;
    g_ocarina_stick = g_n64 && playing && songbook != 1 && hos_oc_wait == 1;
    static int told = -1;
    const int now_told = playing ? g_n64 << 2 | (songbook == 1) << 1 | (hos_oc_wait == 1) : -1;
    if (now_told != told && playing)
        hos_log("ocarina: playing: N64 %d (the row %d, hands %d), songbook %d, a note awaited %d", g_n64,
                rx_option(HOS_OPT_OCARINA_STICK, 0), hands, songbook, hos_oc_wait);
    told = now_told;
    if (!g_ocarina_stick) return;
    const int a = (int)(*buttons >> HOS_SW_A & 1);
    *buttons &= ~(1ull << HOS_SW_A | 1ull << HOS_SW_X | 1ull << HOS_SW_Y | 1ull << HOS_SW_L | 1ull << HOS_SW_R);
    if (a) *buttons |= 1ull << HOS_SW_L;
    const int32_t sx = stick[2], sy = stick[3];
    if ((int64_t)sx * sx + (int64_t)sy * sy > (int64_t)16384 * 16384)
        *buttons |= 1ull << (abs(sx) > abs(sy) ? (sx < 0 ? HOS_SW_Y : HOS_SW_A) : (sy > 0 ? HOS_SW_X : HOS_SW_R));
    stick[2] = stick[3] = 0;
}
void oot_pad_read(uint64_t *buttons, int32_t stick[4], int hands) { ocarina_notes(buttons, stick, hands); }

/* ---- strafing as with ZL (host/oot_shield_button.c, host/radial_menu_game.c, VR's first person): the strafe and move tests
   and the side hops as with ZL held, for 100 ms from the last oot_strafe ---- */
static volatile uint64_t strafe_at;
void oot_strafe(void) { strafe_at = now_ns(); }
void oot_strafe_off(void) { strafe_at = 0; }
int oot_strafing(void) { return now_ns() - strafe_at < 100000000ull; }
/* main+0x7f9d40 (nx2/oot_patches.py patch_strafe): the strafe test, x0 the actor, answers 1 to move as a strafe */
int hos_oot_strafe_yes(Ctx *c) {
    if (!oot_strafing() || !c->x[0] || c->x[0] != oot_link_actor()) return 0;
    c->x[0] = 1;
    return 1;
}
/* (while strafing, the game test at fn sees ZL (bit 2 of [comp107+0x50]) held for its own call) */
static int test_with_zl(Ctx *c, uint64_t fn) {
    static __thread int inside;
    if (inside || !oot_strafing() || !c->x[0] || c->x[0] != oot_link_actor()) return 0;
    const uint64_t comps = oot_game_ptr(c->x[0] + 0x270), state = comps ? oot_game_ptr(comps + 107 * 8) : 0;
    const uint64_t flag = state ? oot_game_ptr(state + 0x50) : 0;
    const A64Fn test = a64_lookup(fn);
    uint8_t b = 0;
    if (!flag || !test || !oot_game_rd(flag, &b, 1) || b & 4) return 0;
    const uint8_t held = b | 4;
    if (!oot_game_poke(flag, &held, 1)) return 0;
    inside = 1;
    test(c);
    inside = 0;
    if (oot_game_rd(flag, &b, 1) && b & 4) b &= ~4, oot_game_poke(flag, &b, 1);
    return 1;
}
/* (patch_strafe: main+0x7f8f30 the move test; main+0x7fb860 and main+0x7fbbb0 the lock-on jumps (the side hop)) */
int hos_oot_move_test(Ctx *c) { return test_with_zl(c, 0x80818f30ULL); }
int hos_oot_jump_test_a(Ctx *c) { return test_with_zl(c, 0x8081b860ULL); }
int hos_oot_jump_test_b(Ctx *c) { return test_with_zl(c, 0x8081bbb0ULL); }

/* ---- (12-01) The ZL split: the lock-on apart from the shield. ZL is both in the game: Link's pad reading (f_80594ab0) puts
   it in his held buttons (bit 2 of [component 107 +0x50]), which his Z stance follows (LockOnWait, LockOnMove: the sword and
   shield out, the strafe), and, each frame it is held, in his lock-on component's flags (component 43, his [components
   +0x158], +0x1bc bit 3: the lock-on's button), whose update (f_80608d00, this hook at its head: nx2/oot_patches.py
   patch_lock_button) locks on, holds and lets go from it. With the split on (oot_zl_split: the N64 Shield row's ZR,
   host/oot_shield_button.c, a gamepad's ZL the lock-on and ZR the shield), bit 3 is the lock-on button's (oot_lock_button),
   so ZL without it is the stance alone, nothing locked on; held together they are ZL as before. While neither is held bit 3
   stays as the game set it. Found on a flat screen (12-01, a withered Deku Baba ahead): bit 3 set alone locked on (component
   43's +0x108 to 2, then 3) and Link walked freely; ZL held with bit 3 cleared kept the stance and strafed with nothing
   locked on. 0: the game's update goes on ---- */
static int g_zl_split, g_lock_button;
void oot_zl_split(int on) { __atomic_store_n(&g_zl_split, on != 0, __ATOMIC_RELAXED); }
void oot_lock_button(int held) { __atomic_store_n(&g_lock_button, held != 0, __ATOMIC_RELAXED); }
int hos_oot_lock_button(Ctx *c) {
    static __thread int inside;
    if (inside || !__atomic_load_n(&g_zl_split, __ATOMIC_RELAXED) || !c->x[0]) return 0;
    const uint64_t actor = oot_link_actor(), comps = actor ? oot_game_ptr(actor + 0x270) : 0;
    if (!comps || oot_game_ptr(comps + 0x158) != c->x[0]) return 0;   /* (his lock-on alone, not another actor's) */
    const uint64_t c107 = oot_game_ptr(comps + 107 * 8), held = c107 ? oot_game_ptr(c107 + 0x50) : 0;
    uint32_t state[2] = {0, 0};   /* (component 107 +0x28, +0x2c) */
    uint16_t flags = 0;
    uint8_t buttons = 0;
    if (!c107 || !oot_game_rd(c->x[0] + 0x1bc, &flags, 2) || !oot_game_rd(c107 + 0x28, state, 8) ||
        (held && !oot_game_rd(held, &buttons, 1)))
        return 0;
    /* (the gates the game's own ZL passes, f_80594ab0 +0x400..+0x42c and +0xd78: no lock-on while the manager at 0x84eb4840 has
       its +0x68 (an event), nor while component 107 has +0x2c bit 11 or 12 or +0x28 bit 18; +0x2c bit 28 is the game's own
       lock-on, which ZL alone does not undo here) */
    const uint64_t mgr = oot_game_ptr(0x84eb4840ULL);
    const int open = !(mgr && oot_game_ptr(mgr + 0x68)) && !(state[1] & 0x1800) && !(state[0] & 0x40000);
    const int lock = open && __atomic_load_n(&g_lock_button, __ATOMIC_RELAXED) && !g_ocarina_stick;   /* (L is a note on the ocarina) */
    uint16_t want = flags;
    if (lock) want |= 8;
    else if (buttons & 4 && !(state[1] >> 28 & 1)) want &= (uint16_t)~8;
    if (want != flags) oot_game_poke(c->x[0] + 0x1bc, &want, 2);
    static int told;
    if (!told && (lock || buttons & 4)) told = 1, hos_log("ZL split on: the shield and the Z stance apart from the lock-on");
    /* (the shield alone (ZL held for the guard, no lock-on button): nothing is to be locked on, so the update's targets this
       frame are none (its request slots +0x38..+0x60 -1, their count +0x78 and its next state +0xc8 0), as where none is near:
       the game raises the shield only with no target at hand, and a friendly one (a sign, a Kokiri) kept it down) */
    if (!(buttons & 4) || lock || state[1] >> 28 & 1) return 0;
    const A64Fn update = a64_lookup(0x80608d00ULL);
    if (!update) return 0;
    const uint64_t comp = c->x[0];
    inside = 1;
    update(c);
    inside = 0;
    /* (the frame's target entries given back to the update's free list first, as its own next update gives them back before it
       gathers again (f_80608d00 +0x5e8: each of the +0x78 entries of +0x80's list put at the head of +0x88's, an entry's first
       word the next): with their count cleared while they were still taken they were lost for good, the guard held at a target
       used up all 64 in about a second, and the gather then wrote through the empty list's null head (f_80609ac0 +0x198), a
       crash) */
    int32_t count = 0;
    const uint64_t list = oot_game_ptr(comp + 0x80);
    uint64_t head = oot_game_ptr(comp + 0x88);
    if (list && oot_game_rd(comp + 0x78, &count, 4))
        for (int32_t k = 0; k < count && k < 64; k++) {
            const uint64_t entry = oot_game_ptr(list + 8 * (uint64_t)k);
            if (!entry || !oot_game_poke(entry, &head, 8)) break;
            head = entry;
        }
    oot_game_poke(comp + 0x88, &head, 8);
    static const int32_t none[11] = {-1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1};
    const uint32_t zero = 0;
    oot_game_poke(comp + 0x38, none, sizeof none), oot_game_poke(comp + 0x78, &zero, 4), oot_game_poke(comp + 0xc8, &zero, 4);
    return 1;
}
