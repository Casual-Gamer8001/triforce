/* (Triforce) The gameplay features' side of the pad (oot_pad.c) */
#ifndef OOT_PAD_H
#define OOT_PAD_H
#include <stdint.h>

#include "hos.h"

/* nn_hid.c npad_states, each pad read (buttons, stick[0..1] left, [2..3] right): the ocarina's N64 notes. hands: a pad of the
   caller's that has no buttons for the game's own notes plays (N64 then whatever the option) */
void oot_pad_read(uint64_t *buttons, int32_t stick[4], int hands);
int hos_ocarina_stick_on(void);   /* (N64's notes chosen now: prompts.c's icons) */

/* the ZL split: ZL Link's Z stance and shield alone, the lock-on button the lock-on alone (host/oot_shield_button.c) */
void oot_zl_split(int on);
void oot_lock_button(int held);

/* Link strafes as with ZL for 100 ms from each oot_strafe */
void oot_strafe(void);
void oot_strafe_off(void);
int oot_strafing(void);

#endif
