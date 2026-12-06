/* (Triforce) A box light taken again from its pool starts with the constructor's parameters. A placed light with no
   parameter resource of its own otherwise kept the previous owner's size and dimming at its new position: in Ganon's
   Tower, back in the two Iron Knuckles' room from its corridor, a corner box took a ceiling dimmer's half-extents
   (17, 4, 17) and factor 0.1, a dark rectangle with a sharp edge across the floor. The pool's acquire (f_831eaa90) calls
   hos_oot_box_light_acquired right after its acquire callback, with both the pool's and the light's locks still held and
   before the new owner can load its own parameters (nx2/oot_patches.py patch_box_light). Build e0f3ccfa's layout. */
#include "hos.h"

#define OOT_BOX_LIGHT_VTABLE 0x84baa5f8ULL   /* (the box light's class: other lights of the pool are left alone) */

void hos_oot_box_light_acquired(Ctx *c) {
    const uint64_t box = c->x[20];
    if (!box || recomp_load64(c, box) != OOT_BOX_LIGHT_VTABLE) return;
    /* Rotation, half-extents, the two blend vectors and the dimming factor (52 bytes). Identity, ownership, position and
       the cached matrices are kept; dirty bit 0 makes the game's transform update rebuild the matrices. An owner with
       parameters still loads them afterwards */
    for (unsigned off = 580; off < 632; off += 4) recomp_store32(c, box + off, 0);
    for (unsigned off = 592; off <= 600; off += 4) recomp_store32(c, box + off, 0x3f800000u);
    recomp_store32(c, box + 628, 0x3f800000u);
    recomp_store8(c, box + 632, recomp_load8(c, box + 632) | 1);
}
