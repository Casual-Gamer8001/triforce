/* (Triforce) Right handed Link (oot_right_handed.c): Link's pose mirrored left for right as the animation leaves it */
#ifndef OOT_RIGHT_HANDED_H
#define OOT_RIGHT_HANDED_H
#include <stdint.h>

#include "hos.h"
#include "oot_body.h"

/* hos_main.c hos_oot_lift_player, Link's movement update: his model noted for the mirror */
void oot_rh_lift(Ctx *c, uint64_t actor);
/* nx2/oot_patches.py: the world pass's start (his locals mirrored), the shield's and the sword's placing (what he holds) */
void hos_oot_world_pass(Ctx *c);
int hos_oot_shield_attach(Ctx *c);
int hos_oot_sword_attach(Ctx *c);
int oot_rh_on(void);   /* (the mirror on now) */

/* (a skeleton of his model, as the mirror keeps it) */
#define MA_BONES 512
#define MA_PARTS 4
typedef struct {
    uint64_t bones, res;   /* (the part's skeleton object, [inst+0xf8], and its BFRES skeleton, [bones]) */
    int n;
    int16_t par[MA_BONES], mate[MA_BONES];
    uint8_t leg[MA_BONES];   /* (Waist and every bone under it: his legs and skirt) */
    uint8_t head[MA_BONES];  /* ((Triforce) Neck and every bone under it: his head, face, hair and cap) */
    int16_t hand_l, hand_r;   /* (Weapon_L and Weapon_R: what he holds hangs from them; their places swapped, -1 if none) */
    Xf F[MA_BONES];   /* (B_mate^-1 S B: the rest frames' reflection, S = his model's x) */
    Xf orig[MA_BONES];   /* (each local as the animation last made it) */
    float last[MA_BONES][12];   /* (each local as written here, read back: the animation's next write differs) */
    Xf Mo[MA_BONES], Mmir[MA_BONES];   /* (his model-space pose as the animation made it, and as mirrored) */
    int16_t strap;   /* (Ph_ArmStrap: a physics bone the shield's strap follows; -1 if none) */
    int16_t bangle;   /* (Ph_Bangle: a physics bone on his wrist his bracelets hang from; -1 if none) */
    Xf bangle_rest;   /* (its rest local) */
    int written;
} MaPart;

/* VR's steps in the mirror (host/vr_body.c), each optional: the hands' own choice of the mirror (-1 none), the sword's hand,
   moving sideways, what is in his mirrored hands turned further, the mirror written, VR's own placing before a thing's (1:
   done there), a trade item placed in his hand, the item in his hand, its lock held across the world pass (on 1, off 0) and
   its arms written in it */
typedef struct {
    int (*choice)(int showing);
    int (*sword_right)(void);
    int (*sidestep)(void);
    void (*hands)(const MaPart *mp, Xf *Mm);
    void (*mirrored)(Ctx *c, uint64_t model);
    int (*attach)(Ctx *c, uint64_t fn);
    void (*quest)(const char *name);
    const char *(*held)(void);
    void (*pass_lock)(int on);
    void (*pass_arms)(Ctx *c);
} OotRhVr;
void oot_rh_vr(const OotRhVr *hooks);
/* other players' puppets whose things are mirrored as theirs (host/netplay_skel.c): each one's actor, model, skeleton (the part
   with its hands: Weapon_L and Weapon_R, -1 none), its bones' count, its age and its pose's mirror; how many */
typedef struct {
    uint64_t actor, model, bones;
    int n, hand_l, hand_r, child, mirrored;
} OotRhOther;
typedef int (*OotRhOthers)(Ctx *c, OotRhOther *out, int cap);
void oot_rh_others(OotRhOthers fn);
uint64_t oot_rh_model(void);
const MaPart *oot_rh_part0(void);
int oot_rh_part_index(Ctx *c, uint64_t bones);
int *oot_rh_placing(void);   /* (this thread's own run of a placing under way) */
int oot_rh_hand_worlds(Ctx *c, float m[24]);

#endif
