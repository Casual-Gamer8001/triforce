/* (Triforce) The Ledge Jump row (0 Off, the game's own; 1 Auto): running off a ledge jumps, as on the N64; a slow walk or a
   roll off one still drops (a roll keeps a long drop of one's own choosing).
   Link's AI switches a node's child through f_8076cf90 (x0 the node, w1 the child); when he leaves the ground the falls'
   setter (f_80822000, returning to 0x80822044) asks for the node's Fall child. Link's nodes: [[node +8] +8] +0x1f0 his actor.
   Move's node (Fall at +0x33): its Jump child (+0x32) asked for in its place, the one the game's Jump button takes, with the
   stick past a walk (component 107's [+0xa0] tilt, 0 to 1). */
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

static int setting(void) {
    static int file = -1;
    if (file < 0) file = hos_ini_option("ledge_jump", 0);
    return rx_option(HOS_OPT_LEDGE_JUMP, file) == 1;
}

int hos_oot_ledge_jump(Ctx *c) {
    if (c->x[30] != FALL_SETTER_RET || !setting()) return 0;
    const uint64_t actor = vr_game_link_actor(), c107 = vr_game_link_c107(), node = c->x[0];
    uint64_t p = 0, q = 0, a = 0, tp = 0;
    if (!actor || !c107 || !vr_game_rd(node + 8, &p, 8) || !p || !vr_game_rd(p + 8, &q, 8) || !q ||
        !vr_game_rd(q + 0x1f0, &a, 8) || a != actor)
        return 0;
    char st[48] = "";
    if (!vr_game_rd(c107 + 0x244, st, 47) || strcmp(st, "Move")) return 0;
    uint8_t fall = 0xff, jump = 0xff;
    float tilt = 0;
    if (!vr_game_rd(node + 0x33, &fall, 1) || fall == 0xff || ((unsigned)c->x[1] & 0xff) != fall) return 0;
    if (!vr_game_rd(c107 + 0xa0, &tp, 8) || !tp || !vr_game_rd(tp, &tilt, 4) || tilt < WALK_TILT) return 0;
    if (!vr_game_rd(node + 0x32, &jump, 1) || jump == 0xff) return 0;
    c->x[1] = (c->x[1] & ~0xffull) | jump;
    return 0;
}
