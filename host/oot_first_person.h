/* (Triforce) First person on the screen and the aims of the C buttons (oot_first_person.c) */
#ifndef OOT_FIRST_PERSON_H
#define OOT_FIRST_PERSON_H
#include <stdint.h>

#include "hos.h"

/* the camera update's hook (nx2/oot_patches.py patch_camera); oot_camera_owned: first person has this update's view */
void hos_oot_camera(Ctx *c);
int oot_camera_owned(Ctx *c);

void oot_fp(int on);   /* (the R Stick Mode C buttons' first person) */
void oot_fp_look(int32_t x, int32_t y);
int oot_fp_yaw(double *yaw_deg, double *view0_deg, unsigned *begun);   /* (host/mouse_native.c) */
void oot_aim_fp(int on);   /* (the Aim view row's First person) */
void oot_hold_facing(int on);
void oot_hold_facing_now(void);
int oot_view_up(double *deg);
/* (the game's aim turned by this many degrees at its next update, in place of the stick's turn; 1 when it takes them so (it
   took one in the last 150 ms)). oot_aim_to_view: the aim beginning turned to where first person looked, oot_aim_to_busy till then */
int oot_aim_step(double yaw_deg, double pitch_deg);
int oot_aim_to_view(void);
int oot_aim_to_busy(void);
int oot_aim_mode(void);   /* (Link aims a ranged item now) */
int oot_aim_boomerang(void);   /* (the item on his button is the boomerang) */

int oot_scene_camera(uint64_t state);   /* (1 the camera following Link, 2 the events', 0 another) */
void oot_hide_link(uint64_t actor);
int oot_face_link(uint64_t actor, float s, float co);
void oot_hold_link_yaw(uint64_t actor, double yaw);   /* (his facing, turn yaws, rotation and physics: radians, atan2 of x, z) */
uint64_t oot_link_body(uint64_t actor, uint64_t *rec_out);
void oot_link_names(char names[512]);
int oot_names_aim(const char *names, int item);

#endif
