# World-space UI in made frames (FSR 3.1 frame generation)

Frame generation lays the learned HUD over each made frame and moves everything else with the scene. The game draws an NPC's
speech bubble with the HUD although it is anchored in the world, so the HUD layer learns it as fixed HUD: it stays where the
last real frame had it while the scene moves (in made frames it steps across the screen). This change tells the renderer which
draws are speech bubbles, so they move with the scene.

Switch: `RX_VK_FG_WORLD_HUD`, on by default whenever frames are made; `=0` brings back the command stream and picture without this change
(the host writes no tag records, the replay draws nothing a second time, no extra image is made).

## How the tag travels, hook to replay

1. **Host, the game's code** (`nx2/oot_patches.py`, `nx2/oot_wide.py`, `host/hos_ui_tag.c`). The game draws a pane through a
   picture drawer or a text drawer (two sibling classes; slot 4 packs a drawer, slot 5 draws it). The two pack sites
   (main+0x15306f4 and main+0x153cd44) read the pane's layout name and note the drawer, with its packed words, in a table
   when the name is in `hos_ui_world_layout` (`host/hos_ui_tag.h`); another pane's drawer is forgotten. The table is shared by
   all threads (packing and drawing run on different workers): 128 buckets of 8 ways, a seqlock per way, no lock on the draw
   path. Three wrappers (made by `oot_patches.py` around f_81550720 the picture draw, f_8155cd80 the text draw and f_81559230
   the text's outline/shadow passes) set a per-thread flag while a noted drawer's draw runs and clear it on every way out.
2. **Recorders** (`host/nvn_native.c`). The draw recorders write a `NOP_UI_TAG` record when the flag differs from the one last
   written in that recording. Nothing is written until a tag has been seen in the session.
3. **Replay** (`gpu/vk/vk_replay.cpp`). The record sets `NvnState::ui_tag` (part of the notes stamp). The draw path
   (`gpu/vk/vk_draw.cpp`) treats a draw with `ui_tag` set as a world piece.
4. **The second draw** (`vk_draw.cpp`, `gpu/vk/vk_world_gate.h` `world_second_wanted`). A world piece is drawn once more into
   the copy of the picture without the HUD, which the HUD layer reads as scene. Not for mesh or indirect draws, draws with no
   single colour target, draws recorded for the temporal upscaler, or the second draw itself.
5. **Its own motion** (`vk_draw.cpp` `push_capture`, `vk_temporal.cpp` `ui_motion`, `dlss_actor.frag` word 67, the depth mode). Over near
   scenery the motion behind a bubble differs from the bubble's by tens of pixels, so the first draw gets a capture slot of
   its own and the piece's motion is drawn over its quad in the frame generator's motion input (not the upscaler's), from the
   positions of the same piece in the frame before. A piece with no match the frame before keeps the scene's motion.

Tests: `tests/test_world_hud.py` (patches, sites, marker, drawer table, gate, switch-off wiring) and
`tests/test_world_hud_patches.py` (each guarded patch applies once, is left alone when made before, and logs one line when the
game's code differs).

## Which piece uses which method

| Piece (layout) | Method | Why |
|---|---|---|
| speech bubble (BalloonMessage_00) and its nested part (PaBalloonMessage_00) | hooked | a nested part reports its own name, so each is listed |
| every other layout (the rest of the HUD, `Pointer_00`, `PaReplaceIcon_00`, `DemoNickname_00`) | none (fixed HUD) | no visible jitter in made frames; tagging `Pointer_00` left afterimages of the hookshot reticle in an in-game A/B (clean with `RX_VK_FG_WORLD_HUD=0`) |

## Other builds of the game

If the game's code differs, the guarded patches are skipped: each missing wrapper gives one `oot_patches: WARNING: the
world UI ... wrapper was found 0 times` line, and a pack site whose instruction word differs gives one `widescreen: main+0x...
holds ..., not ...: left out` line plus a note in the `world UI:` summary. Nothing is tagged then and every piece stays
fixed HUD as without this change. A lift patched before is left as it is.

## Known limits

- Where a speech bubble covers a screen-fixed piece of the HUD, the fixed piece may be missing under it for a short while.

## Build notes

`MKWVK_API_VERSION` is 26 (`MkwVkHost::ui_world`): build the host and the renderer together. `NvnState::ui_tag` is part of the
notes stamp (`notes_stamp`), so `triforce_pipeline_states.bin` written by an older build is not used and its notes are made
again as the game plays, once. `dlss_actor.frag` changed (a depth mode in word 67: none, the UI pieces', or in front of the scene for blended draws), with `dlss_actor_frag_spv.h` regenerated from it.

## The hookshot laser's motion (RX_VK_FG_BLENDED_MOTION)

The aiming laser is a draw blended over the scene with no depth of its own, so it carried the motion of the wall behind it and
frame generation moved it with the wall. It now gets a motion of its own, in frame generation's inputs only (the upscaler's
motion is as before). The laser is told from the other see-through effects (Navi, fireflies) by its mesh: a 64-bit FNV-1a of the
index count, the index bytes the draw reads and the vertex bytes those indices reach, which come from the model file and are the
same in every run. A draw is selected when it is an indexed triangle list with one of the listed index counts, blends over the
scene, tests depth, writes none, and its fingerprint is in the list (`gpu/vk/vk_fg_blended.h`). The hash is computed only for
draws that pass the cheap conditions and have a listed count. A game update that changes the model matches nothing: the laser
doubles as before, nothing else changes. Its pixels keep the motion where the laser is in front of the scene or within the
tolerance of it, and lose it where it is behind. `RX_VK_FG_BLENDED_MOTION=0` turns it off.
