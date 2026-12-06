# Depth and stencil targets' layouts

`RX_VK_DEPTH_LAYOUTS` (unset: on for every GPU but NVIDIA's, whose lab RTX ran about 2% slower with them; `1`: on; `0`: off). The rules are in `gpu/vk/depth_layouts.h`, the checks in
`tests/test_target_layouts.py`.

Every depth or stencil image used to stay in `VK_IMAGE_LAYOUT_GENERAL`. In `GENERAL` the GPUs keep no depth compression (AMD's
HTILE, NVIDIA's and Intel's own) and make no fast depth clear. With the switch on:

- A depth or stencil image is in `DEPTH_STENCIL_ATTACHMENT_OPTIMAL` ("home") at both ends of every command buffer.
- In a draw recording (the replay's command buffer, a part of it, a parallel replay's segment), a pass puts its depth target
  read-only, or `GENERAL` where a draw samples the target it writes, and the depth textures its draws sample read-only; a
  dispatch puts the depth textures it samples read-only. They stay so until something on that command buffer wants another
  layout of them, and the recording's end takes every one home (`draw_end_recording`). These "holds" are kept per command
  buffer by the thread that records it (`vk_texture.h` `depth_hold`, `depth_held`, `depth_holds_release`).
- Every other operation (`DepthLayoutScope` in `vk_texture.h`: a transfer, a clear, a readback, a dump, a pass of the renderer's
  own that samples the scene's depth) changes an image from the layout it is in on its command buffer and back, for its own
  length.
- A clear of a pass's whole depth target is made by the pass's load (`LOAD_OP_CLEAR`), which the GPUs make as a fast clear.

No layout is kept with a texture from one command buffer to the next. The source of this change tracked each texture's layout as
the command buffers were recorded. That breaks in this renderer, which records out of the queue's order:

- the parallel replay's helper threads record a frame's segments at the same time;
- a recording's uploads go into a command buffer of their own that runs first, or into an earlier segment's init command buffer;
- the recorder thread ends and submits the parts;
- frame generation and the presents record on threads of their own.

Here each command buffer is right on its own, in whatever order the command buffers were recorded: it starts and ends with every
depth image home. A recording is recorded by one thread from its begin to its end (its pass, its descriptors and its streams are
that thread's too), so that thread alone knows what it holds on it. A command buffer begun again forgets anything its last
recording left held, and says so in the log (`vk: depth layouts: a command buffer begun again with ...`): that line means a
recording's end was missed.

Each layout change is a barrier of the whole image that waits for everything before it and orders everything after it, as
`full_barrier` does. Changes are few: a shadow map a scene's passes sample is made read-only once a recording, not once a pass.

## Every place that touches a depth or stencil image

| Where | What it does | Layout it needs | How it gets there |
|---|---|---|---|
| `vk_texture.cpp` `create` | makes the image and clears it to 0 | `TRANSFER_DST_OPTIMAL` for the clear | `UNDEFINED` -> `TRANSFER_DST_OPTIMAL`, clear, -> home, in the upload command buffer, or a segment's init one (`InitRedirect`, as before). A pooled render target image (target pool, `pool_take`) is made the same way from `UNDEFINED` |
| `vk_texture.cpp` `upload_all_zero`, `upload_inner` (`RX_VK_DEPTH_ZERO`) | clears a depth texture whose storage is all zero | `TRANSFER_DST_OPTIMAL` | `DepthLayoutScope` with discard (every level, layer and aspect is cleared): home -> `TRANSFER_DST_OPTIMAL` -> home, in the upload command buffer (which holds nothing) |
| `vk_texture.cpp` `upload_inner` | copies the game's depth bytes into the image (a depth-only or stencil-only format; packed D24S8 is never uploaded) | `TRANSFER_DST_OPTIMAL` | `DepthLayoutScope` around each `vkCmdCopyBufferToImage` |
| `vk_texture.cpp` `upload_unswizzle_gpu` | unswizzles on the GPU | none | never takes a depth format |
| `vk_texture.cpp` `compact_step` (`RX_VK_COMPACT`) | moves a texture's image into a new allocation | old: `TRANSFER_SRC_OPTIMAL`; new: `TRANSFER_DST_OPTIMAL` | the old image home -> `TRANSFER_SRC_OPTIMAL` -> home (`DepthLayoutScope`), the new one `UNDEFINED` -> `TRANSFER_DST_OPTIMAL` -> home. Render targets are not in the compacted pool; a depth texture first met as a sampled one can be |
| `vk_texture.cpp` `flush_record`, `texture_end_recording` (the write-backs, the bakes) | read back what the GPU drew into the game's memory | none | `flushable` takes colour textures alone |
| `vk_texture.cpp` `twin3d_view`, block attachments, BC and ASTC paths, `bc1_retype`, texture packs (`hd`) | copies and views of their own | none | colour alone |
| `vk_texture.cpp` `texture_view` | makes views (an attachment view keeps both aspects, a sampled one the depth aspect) | none | a view has no layout |
| `vk_texture.cpp` target pool, eviction, destroy | gives images back and takes them again | none | an image is put in the pool or destroyed after the GPU is done with it (home); `create` makes a taken one from `UNDEFINED` |
| `vk_texture.cpp` sparse binding | binds memory | none | depth textures are never sparse (`create`: `!depth`) |
| `vk_draw.cpp` `targets` | resolves the pass's depth target and its view | none | a view of one level and layer; layouts change whole images |
| `vk_draw.cpp` `begin_pass` | begins dynamic rendering with the depth target | home, read-only, or `GENERAL` (`Targets::depth_layout`, from `depth_layouts::attachment`) | after the pass's start barrier: each depth texture the draw samples, then the target, held in its layout (`depth_hold`: nothing when it is held so already), noted in `Pass::depth_noted`. A pass open on the same targets goes on only if its depth target is in the wanted layout and every sampled one is held as wanted. A read-only target has `STORE_OP_NONE`. Depth and stencil have their own load ops (a clear of one keeps the other) |
| `vk_draw.cpp` `end_pass` | ends the pass | as the pass left them | nothing recorded: its images stay held on the command buffer (`pass_unhold` forgets what the pass noted), so the next pass start's barrier (`pass_barrier.h`) is decided as before; the pass's depth dump takes its target from where it is |
| `vk_draw.cpp` `clear_depth_stencil` | the game's depth or stencil clear | home | the whole render area, with no pass open on these targets with the target home: a new pass whose load clears it (`LOAD_OP_CLEAR`). Otherwise `vkCmdClearAttachments` in a pass with the target home, as before |
| `vk_draw.cpp` `clear_color_target` | a colour clear | the open pass's | keeps the depth target's layout of the pass open on the same targets (no new pass for a colour clear). Its masked clear's pipeline has depth and stencil off |
| `vk_draw.cpp` `build_descriptors` | samples textures | read-only for a depth texture | its image info says read-only; the texture, its image and aspect, and the image info's place are noted in `DescWriter::depth_samples`, whether the GPU wrote it or not. The depth-comparison guard (`RX_VK_DEPTH_COMPARE_GUARD`) binds only colour views as nothing, so it does not change |
| `vk_draw.cpp` `draw` | a draw | its depth target: `depth_layouts::attachment`; the depth textures it samples: read-only, its own target `GENERAL` in a feedback loop | decided after `draw_hazards`, and handed to `begin_pass`. A target held read-only and not written by the draw stays read-only. A draw that may sample the target it writes (the bound descriptors sample it), and the draw after one that did, build their own descriptors (no reuse, no signature skip, no uniform-buffers-only build), and the layouts in them are set before they are pushed. The bound descriptors' depth textures are kept (`gfx_depth_sampled`) for the draws that reuse them. Depth or stencil written: `depth_target_writes`, as `dynamic_state` sets them (a frame dump's footprint draws count as written) |
| `vk_draw.cpp` `write_words`, `words_append`, `words_same_store` | the pushed descriptors' state, and the sets kept (`set_kept`) | none | a view's word has its layout folded in when not `GENERAL` (`depth_layouts::view_word`): the same view pushed in another layout is pushed again, and a kept set is not taken for it. Descriptor templates copy the whole image info |
| `vk_draw.cpp` `dispatch` | a compute program samples depth | read-only | held read-only before the pipeline's bind (its pass ended first, as before) |
| `vk_draw.cpp` `fallback_record` (the mesh fallback) | the draw's descriptors pushed at the compute bind point for its task and mesh dispatches | as the descriptors have them | each held in its image info's layout before those dispatches; the draw's pass then finds them so |
| `vk_draw.cpp` `pass_carry_take`, `pass_carry_resume` (a part's split inside a pass, `RX_VK_SPLIT_BARRIER`) | the pass goes on in the next part | as it was | the part's end takes every image home; the next part begins the pass again with its targets' depth layout and the depth textures it noted |
| `vk_draw.cpp` the Deku Tree's web split (`RX_VK_DEKU_WEB_SPLIT`) | ends the pass before one draw | none | `end_pass`; the draw's own pass then holds what it needs |
| `vk_draw.cpp` `probe_image`, `make_dummies`, the upscale stand-ins, the anti-aliasing row's own passes | images of their own or colour targets | none | colour alone |
| `vk_draw.cpp` pipeline creation, the pipeline cache, the shader preparation | depth formats in `VkPipelineRenderingCreateInfo` | none | dynamic rendering: a pipeline has no layouts. The depth write, stencil test, ops and masks are dynamic, so a read-only target never sees a write |
| `vk_replay.cpp` occlusion queries (the road's flicker work, `RX_VK_OCC_QUERY`, `RX_VK_LATE_GPU`) | queries inside passes, readbacks of buffers | none | no image; a query begun in a pass ends in it, wherever passes now end |
| `vk_draw.cpp` `draw_begin_recording`, `draw_end_recording`; `vk_replay.cpp` `submit_recording` (every recording and part: the serial replay, the parallel replay's own part, the early tail, the bench) and the parallel replay's `run_job` (each segment) | a recording begins and ends | home at both ends | `draw_end_recording` before the recording's last barrier: every image held on it home again (its pass ended first). `draw_begin_recording` forgets what a command buffer begun again still held |
| `vk_replay.cpp` captures, the presents, the picture's hold, the screenshots | copies and blits of pictures | none | colour alone |
| `vk_replay.cpp` `read_texels` | the CPU reads a texture | none | from the game's memory, no image |
| `vk_xfer.cpp` `copy_b2t` | copies a buffer into a depth or stencil texture, or a depth texture into a buffer | `TRANSFER_DST_OPTIMAL` or `TRANSFER_SRC_OPTIMAL` | `DepthLayoutScope` around the copy (the pass is ended before, as before) |
| `vk_xfer.cpp` `copy_t2t` | copies, blits or resolves between textures, a depth texture to one of the same format (depth to colour is left out, as before) | source `TRANSFER_SRC_OPTIMAL`, destination `TRANSFER_DST_OPTIMAL`; between two parts of one image `GENERAL` (one layout for both) | a `DepthLayoutScope` on each side |
| `vk_xfer.cpp` `clear_tex` | the game's clear of a texture | whole level: `TRANSFER_DST_OPTIMAL`; a region: the depth attachment of a pass of its own | `DepthLayoutScope`, with discard when it clears every level, layer and aspect; a region's attachment is home, where the image already is |
| `vk_dump.cpp` `dump_image` (`RX_VK_DUMP`) | reads a depth texture back | `TRANSFER_SRC_OPTIMAL` | `DepthLayoutScope`, from where its pass left it |
| `vk_temporal.cpp` `chain` (NVIDIA DLSS and DLAA, AMD FSR 4, Intel XeSS, before the bloom too) | the inputs pass and the redraws of what moves by itself sample the scene's depth | read-only | `DepthLayoutScope` from the inputs pass to after the redraws (nothing when a pass left it read-only), back before the engine's evaluation, which reads the chain's own R32 copy (`s.depth`, `GENERAL`) |
| `vk_temporal.cpp` `begin_redraw` (actor and capture motion) | a pass of its own (the motion is its colour target) samples the scene's depth | read-only | its callers, `chain` and `fsr3_motion`, hold it |
| `vk_temporal.cpp` `fsr3_motion` (AMD FSR 3.1's redraws and its debug view) | samples the scene's depth | read-only | `DepthLayoutScope` |
| `vk_temporal.cpp` `temporal_reshade_depth` | the scene's depth for a ReShade preset | read-only | gives the texture to `fx_runtime.cpp`, which holds it |
| `vk_temporal.cpp` `temporal_ao_camera` | the scene's depth for Evil HD | read-only | gives the texture to `vk_aa.cpp`, which holds it |
| `vk_fsr3_inputs.cpp` `prepare` (AMD FSR 3.1 and its frame generation's inputs) | its pass samples the scene's depth | read-only | `DepthLayoutScope` around its dispatch |
| `vk_framegen.cpp`, `vk_fsr3fi.cpp`, `vk_dlssg.cpp`, `vk_dlss.cpp`, `vk_fsr4.cpp`, `vk_xess.cpp`, `vk_fsr3.cpp` (frame generation, the upscalers' SDKs) | depth inputs | none | they take the inputs passes' own R32 copies, never the game's depth image |
| `reshade/fx_runtime.cpp` `record` | a preset's passes sample the gameplay depth | read-only | `DepthLayoutScope` around its passes, its descriptors read-only |
| `vk_aa.cpp` `ao_after`, `shafts_after` (Evil HD's ambient occlusion and light shafts) | sample the scene's depth | read-only | `DepthLayoutScope` around the passes, the depth view bound read-only |
| `vk_renodx.cpp`, `vk_reactive.cpp`, `vk_n64.cpp`, `vk_bugshot.cpp`, the menus | pictures | none | colour alone |
| The Lens of Truth's passes | the game's own draws (stencil) and a shader change | as any draw | the stencil writes count as writes (`depth_target_writes`), so its passes keep a writable target |

## What to check in the game

- With Khronos validation (`RX_VK_VALIDATION=1`), no message about an image layout, with the switch on as with it off.
- The picture is the same with `RX_VK_DEPTH_LAYOUTS=0` and without: shadows, the scene's depth effects (fog, the Lens of Truth,
  the water), the upscalers' and frame generation's pictures, Evil HD's ambient occlusion, a ReShade preset that reads depth.

The validation layer's messages are not in `triforce_log.txt`: the renderer makes no debug messenger, and the layer writes them
where its own settings say (unset: to the process's standard output, which the game's window has none of). For example:

```
RX_VK_VALIDATION=1
VK_KHRONOS_VALIDATION_DEBUG_ACTION=VK_DBG_LAYER_ACTION_LOG_MSG
VK_KHRONOS_VALIDATION_LOG_FILENAME=<a file of its own>
VK_KHRONOS_VALIDATION_REPORT_FLAGS=error,warn
```

A layout error says so: `VUID-vkCmdDraw...-None-09600` and `VUID-vkCmdDispatch...-None-09600` (a descriptor's layout is not the
image's: "expects layout ... but image ... is ...", or at the submit "command buffer ... expects ... to be in layout ...--instead,
current layout is ..."), `VUID-VkImageMemoryBarrier2-oldLayout-01197` (a change from a layout the image is not in),
`VUID-vkCmdDraw...-None-06886` or `-06887` (depth or stencil written into a read-only target), and the transfers'
`...ImageLayout-...` (`VUID-vkCmdCopyImageToBuffer-srcImageLayout-00189`, `VUID-vkCmdClearDepthStencilImage-imageLayout-00011`
and their kin). The renderer's own line `vk: depth layouts: a command buffer begun again with ... depth images still held` means a
recording's end was missed.
