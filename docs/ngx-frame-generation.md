# NVIDIA DLSS frame generation on Linux (through NGX)

On Windows the Frame generation row's NVIDIA DLSS choices run on Streamline. Streamline is Windows-only, so Linux had no DLSS
frame generation at all. This change adds it by calling NVIDIA's NGX DLSS-G runtime (`libnvidia-ngx-dlssg.so.*`, which sits in
the game's `ngx` folder beside DLSS's) directly, the way `vk_dlss.cpp` already calls NGX for the upscaler. Written from NVIDIA's
NGX headers (already in the build) and this renderer's own frame inputs. The shape is based on work by Capra_Calvis (GPL-3 NGX
branch). Windows is unchanged: every new path is behind the Linux build, and the Windows side of the rules keeps Streamline's
answers.

## When it is offered

The Frame generation row offers NVIDIA DLSS on Linux only where all of this holds (`dlssg_offered` in `dlss_checks.h`):

- the graphics card is NVIDIA's and `RX_VK_DLSS=0` has not turned DLSS off (`fg_allowed`, `vk_dlss.cpp`);
- NGX started and its answer says DLSS frame generation is available (`dlss_fg_available`), which needs the DLSS-G runtime and a
  driver new enough for it; otherwise the row's hint says so and one log line gives NGX's answer;
- NVIDIA Smooth Motion (`NVPRESENT_ENABLE_SMOOTH_MOTION`) is not on. Two frame generators would each take the other's frames, so
  with it on the row stays without DLSS and the hint says why (the sentence is always counted when the help box is measured, so
  the text is never cut).

The choices follow what the runtime says the card can make: the row lists NVIDIA DLSS 2x up to the card's most (an RTX 50 card up
to 4x, an RTX 40 card 2x). The runtime's version is logged once when NGX answers, and shown on the row's hint.

## The HUD

NGX makes frames from the picture it is given. If that picture has the HUD in it, the HUD is moved with the scene and smears
around its edges. So NGX is given the picture without the HUD (`ngx_ui` in `vk_framegen.cpp`: the same HUD-free copy FSR 3.1
uses). After NGX has made a frame, this frame's HUD is laid over it (`ngx_overlay`, `shaders/ngx_fg_ui.comp`): the HUD layer that
FSR 3.1 already learns (`hud_layer`, shared) says how see-through each HUD pixel is, and the blend is done in linear light
(`B + T * made`, decoded and encoded for the output's format), so HDR output matches. The layer keeps its fit through a pause as
in the HUD-keep-fit change.

Speech bubbles stay in NGX's picture and move with its made frames: the bubbles' own draws go into the HUD-free picture with
their own motion (the world-HUD change), so they are not laid over as fixed HUD.

### Compared with the other frame generators

Each frame generator, what it can take for the HUD, and what Triforce gives it:

- **NVIDIA DLSS on Windows** (Streamline, `vk_dlssg.cpp`).
  - Can take: optionally a picture without the HUD and a UI image (Streamline's HUD-less colour and UI colour-and-alpha tags).
  - Given: ((Triforce, 12-05) since this release) the picture without the HUD, made from the same copy FSR 3.1 and NGX use
    and taken through the window's scale and HDR passes (`RX_VK_DLSSG_HUDLESS`, on; `framegen_hudless_for_dlssg`); not at a
    reduced Output resolution, in HDR Native, or with the Insert menu open, where DLSS-G gets the picture with the HUD in it.
    No UI image.
- **AMD FSR 4** (AMD's library).
  - Can take: a picture without the HUD (`HUDLessColor`).
  - Given: that picture; AMD's library puts the HUD back.
- **AMD FSR 3.1** (Triforce's own passes over AMD's shaders).
  - Can take: AMD's HUD-less mode, the picture without the HUD plus the presented one; the made frame takes the presented
    pixels where they differ.
  - Given: the picture without the HUD, then this frame's HUD laid over each made frame from the learned HUD layer
    (`fg_hud_composite.comp`). AMD's mode alone (`RX_VK_FSR_FG_HUD_LAYER=0`) takes the presented pixel whole, scene behind
    see-through HUD included: a halo around the HUD on every turn, which is why the layer exists.
- **NVIDIA DLSS on Linux** (this change, NGX).
  - Can take: the NGX equivalents (a HUD-less picture, a UI image, UI recomposition).
  - Given: the picture without the HUD (the same copy as FSR 3.1), then the same HUD layer laid over each made frame in
    linear light (`ngx_fg_ui.comp`); speech bubbles stay in the picture with their own motion. NGX's own HUD inputs were
    tried and did not work on Linux (below).

So on Linux NVIDIA DLSS treats the HUD the way FSR 3.1 does here. Streamline on Windows is given the same HUD-less picture
(above) and recomposes the HUD itself; whether its UI image input works there has not been tested.

## Why no NGX UI recomposition

Given a HUD-less picture alone (NGX's HUD-less parameter, the full picture as the backbuffer), NGX still moved the HUD
in the backbuffer: made frames showed it twice, in place and moved. NGX can take a separate UI image and put it back over the frames it makes. On Linux this was tried with the UI image, its alpha,
the HUD-free picture as the backbuffer and every combination of the optional parameters the runtime documents. A marker drawn
only into the UI image never appeared in a made frame, and the HUD flickered as before (it is in real frames but not in made
ones). The runtime ignores it, on the driver and runtime versions tried, so the overlay above does that job instead. If a later
runtime honours it, the overlay could be replaced.

## When NGX fails

If creating the feature or evaluating a frame fails, NGX frame generation is off for the rest of the run with one log line
(`NGX DLSS frame generation: ...; off for this run, ... takes over where it can`). The Frame generation row then acts as 2x of
what can still run: AMD FSR 3.1 where it can, else the renderer's own interpolation, as if NVIDIA DLSS had not been chosen. A
frame with no usable projection makes no frame and says so once.

## Merged Frame generation row

The method row's NVIDIA DLSS choice and the multiplier row's 2x to 4x are the saved values `frame_generation_method` (4) and
`frame_generation_multiplier` (`merged_rows.h`). The multipliers offered follow the card's most made frames (above) instead of
a fixed 2x to 4x. An older file's `dlss_frame_generation` converts into the two keys once, when the game loads it
(`options_version` 12).

## Known limits

- Where the HUD layer has not yet learned how see-through a HUD pixel is (the first frames after that piece of the HUD
  changes, such as a count going up), the made frame keeps the presented pixel there, as with FSR 3.1.
- With Smooth Motion on, NVIDIA DLSS is not offered.
- The runtime's behaviour (the ignored UI image above) was read on one driver and runtime.

## Tests

`tests/test_dlss_checks.py` and `tests/test_dlss_checks.cpp` (the offering rule, the multipliers per card, the fallback, the
runtime's version, the overlay's linear-light math), `tests/test_ngx_backend.py` (each NGX call sits after its boundary and
`note_work` stays within its statement run), and `tests/test_recorder_sync.py` (the NGX calls follow the recorder's rules). The
tests that stand in for the row use fixtures for the effective row and NGX's state.
