/* (Triforce) The Ledge Jump row (0 Off, the game's own; 1 Auto): running or rolling off a ledge jumps, as on the N64.
   Link's AI switches a node's child through f_8076cf90 (x0 the node, w1 the child); when he leaves the ground the falls'
   setter (f_80822000, returning to 0x80822044) asks for the node's Fall child. Link's nodes: [[node +8] +8] +0x1f0 his actor.
   - Move's node (Fall at +0x33): its Jump child (+0x32) asked for in its place, the one the game's Jump button takes;
     only with the stick past a walk (component 107's [+0xa0] tilt, 0 to 1).
   - Rolling's node (Fall at +0x43): the fall held off for up to 100 ms while the roll's own Jump check (f_8081b690, w1 bit 0
     forces it) is forced: the roll jumps as with the button. Where the game still says no, the fall goes on after. */
#include "hos.h"
#include "../gpu/vk/vk_api.h"
#include <string.h>

int rx_option(int id, int otherwise);
int hos_ini_option(const char *key, int otherwise);
uint64_t vr_game_link_c107(void);
uint64_t vr_game_link_actor(void);
int vr_game_rd(uint64_t a, void *out, size_t n);

#define FALL_SETTER_RET 0x80822044ULL
#define WALK_TILT 0.35f
#define ROLL_HOLD_NS 100000000LL
#define ROLL_RESET_NS 400000000LL

static volatile int64_t g_roll_until;   /* (a roll's fall held off until) */

static int setting(void) {
    static int file = -1;
    if (file < 0) file = hos_ini_option("ledge_jump", 0);
    return rx_option(HOS_OPT_LEDGE_JUMP, file) == 1;
}

int hos_oot_ledge_jump(Ctx *c) {
    if (c->x[30] != FALL_SETTER_RET || !setting()) return 0;
    const uint64_t actor = vr_game_link_actor(), c107 = vr_game_link_c107(), node = c->x[0];
    uint64_t p = 0, q = 0, a = 0;
    if (!actor || !c107 || !vr_game_rd(node + 8, &p, 8) || !p || !vr_game_rd(p + 8, &q, 8) || !q ||
        !vr_game_rd(q + 0x1f0, &a, 8) || a != actor)
        return 0;
    char st[48] = "";
    if (!vr_game_rd(c107 + 0x244, st, 47)) return 0;
    const int move = !strcmp(st, "Move"), roll = !strcmp(st, "Rolling");
    if (!move && !roll) return 0;
    uint8_t fall = 0xff;
    if (!vr_game_rd(node + (move ? 0x33 : 0x43), &fall, 1) || fall == 0xff || ((unsigned)c->x[1] & 0xff) != fall) return 0;
    if (roll) {
        const int64_t now = hos_now_ns();
        if (g_roll_until && now >= g_roll_until + ROLL_RESET_NS) g_roll_until = 0;
        if (!g_roll_until) g_roll_until = now + ROLL_HOLD_NS;
        return now < g_roll_until;
    }
    uint64_t tp = 0;
    float tilt = 0;
    uint8_t jump = 0xff;
    if (!vr_game_rd(c107 + 0xa0, &tp, 8) || !tp || !vr_game_rd(tp, &tilt, 4) || tilt < WALK_TILT) return 0;
    if (!vr_game_rd(node + 0x32, &jump, 1) || jump == 0xff) return 0;
    c->x[1] = (c->x[1] & ~0xffull) | jump;
    return 0;
}

int hos_oot_ledge_jump_check(Ctx *c) {
    if (!g_roll_until) return 0;
    const int64_t now = hos_now_ns();
    if (now >= g_roll_until + ROLL_RESET_NS) g_roll_until = 0;
    else if (now < g_roll_until && c->x[0] == vr_game_link_actor()) c->x[1] |= 1;
    return 0;
}
