"""NVIDIA DLSS frame generation through Streamline is given the picture from before the HUD (gpu/vk/vk_dlssg.cpp hudless,
vk_framegen.cpp framegen_hudless_for_dlssg, vk_replay.cpp present_image; no game, no GPU, no Streamline SDK).

(Triforce) Streamline's DLSS-G made its frames from the swapchain image alone, the game's HUD (the hearts, the minimap and
its arrow, the button prompts) and the overlays in it, and could move them with the scene in the frames it made. Streamline
takes a HUD-less colour (kBufferTypeHUDLessColor) in the swapchain image's own form. The renderer has the picture from just
after the gameplay upscale already, for AMD FSR 3.1's HUD mark (framegen_hud_before, hud_source's mask pass): while DLSS-G
makes frames that copy is made too, and at each game frame's present the picture without the HUD is made from it and the
frame, then taken the way the picture itself went into the swapchain image (the window's scale, the HDR pass) into an image
of the swapchain's size and format, and tagged for the frame with eOnlyValidNow, Streamline copying it in the present's
command buffer. A present without one removes the tag.

This reads the source:
- vk_dlssg.cpp hudless tags kBufferTypeHUDLessColor with eOnlyValidNow and the present's command buffer, a null tag when
  there is none, and RX_VK_DLSSG_HUDLESS=0 turns it off (read once), with stubs in a build without Streamline;
- vk_replay.cpp present_image makes and tags it after the picture's own copy and before the overlays and frame's tags,
  following the picture's HDR pass, and do_present makes the picture's view for it where the present needs none;
- vk_framegen.cpp copies the picture before the HUD for it (framegen_hud_before, framegen_hudless_note), makes it with the
  same mask pass as FSR 3.1 and the same scale and HDR passes as the present, and framegen_idle keeps the HUD's images
  while DLSS-G takes it (its FSR 3.1 release holds every present once FSR 3.1 has been off a while);
- the switches table has RX_VK_DLSSG_HUDLESS=0.

    python -I -B tests/test_dlssg_hudless.py
"""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
VK = ROOT / "gpu" / "vk"


def check(ok, why):
    if not ok:
        raise SystemExit("FAIL: " + why)


def block(text, marker):
    start = text.index(marker)
    end = text.index("{", start) + 1
    depth = 1
    while depth:
        depth += (text[end] == "{") - (text[end] == "}")
        end += 1
    return text[start:end]


def main():
    dlssg = (VK / "vk_dlssg.cpp").read_text(encoding="utf-8")
    framegen = (VK / "vk_framegen.cpp").read_text(encoding="utf-8")
    replay = (VK / "vk_replay.cpp").read_text(encoding="utf-8")
    docs = (ROOT / "docs" / "development.md").read_text(encoding="utf-8")

    # (the tag: built only with Streamline's SDK, stubs without it)
    stub_at = dlssg.index("#ifndef HOOKSHOT_DLSSG")
    sl_at = dlssg.index("#else", stub_at)
    stubs = dlssg[stub_at:sl_at]
    check("bool hudless_wanted() { return false; }" in stubs and "void hudless(" in stubs,
          "vk_dlssg.cpp: no stubs for the HUD-less colour in a build without Streamline")
    wanted = block(dlssg[sl_at:], "bool hudless_wanted() {")
    check('getenv("RX_VK_DLSSG_HUDLESS")' in wanted and "static const bool on" in wanted,
          "hudless_wanted: RX_VK_DLSSG_HUDLESS is not read once")
    tag = block(dlssg, "void hudless(VkCommandBuffer cmd, VkImage image")
    check("sl::kBufferTypeHUDLessColor, sl::ResourceLifecycle::eOnlyValidNow, &ext" in tag,
          "hudless: not tagged as the HUD-less colour, valid now, with its extent")
    check("p_tag(*t, vp, &tag, 1, (sl::CommandBuffer*)cmd)" in tag, "hudless: not copied in the present's command buffer")
    check("sl::ResourceTag none(nullptr, sl::kBufferTypeHUDLessColor" in tag and
          "p_tag(*t, vp, &none, 1, (sl::CommandBuffer*)cmd)" in tag,
          "hudless: a present without one does not remove the tag (the last one would be used)")
    check("const uint32_t n = frame_no.load();" in tag and "token(n)" in tag, "hudless: not the frame's own token (frame's)")
    check("(uint32_t)VK_IMAGE_LAYOUT_GENERAL" in tag and "r.nativeFormat = (uint32_t)format" in tag,
          "hudless: the image's layout and format are not told")

    # (the present: after the picture's copy into the swapchain image, before the overlays and frame's tags)
    present = block(replay, "void present_image(VkImage src, uint32_t sw, uint32_t sh, const int crop[4], VkImageView view) {")
    at = present.index("framegen_hudless_for_dlssg(f.cmd, view, sw, sh, crop, rect.x, rect.y, rect.w, rect.h")
    check(present.index("blit_crop_to_rect(f.cmd, src, sw, sh, crop, dst") < at < present.index("menu_record(f.cmd") <
          present.index("dlssg::frame(f.cmd"), "present_image: the HUD-less picture is not made between the picture's copy "
          "and the overlays")
    check("hdr_image != VK_NULL_HANDLE" in present[at:at + 400], "present_image: the HUD-less picture does not follow the "
          "picture's HDR pass")
    check("dlssg::hudless(f.cmd, hudless, hudless_view, dev.swap_format" in present,
          "present_image: the HUD-less picture is not tagged in the swapchain's format")
    do_present = block(replay, "void do_present(const nvn_tex* t, const int crop[4]) {")
    check("colour_vision::enabled(opts.colour_vision) ||" in do_present and "dlssg_hud)) {" in do_present,
          "do_present: the picture's view is not made for the HUD-less picture")
    check("view_format != VK_FORMAT_R8G8B8A8_SRGB" in do_present, "do_present: an sRGB view is taken for the copy")
    check("!native_pq" in do_present[do_present.index("const bool dlssg_hud ="):][:200],
          "do_present: HDR Native's picture is taken (the HUD's passes are SDR)")
    mark = do_present.index("present_dlssg_picture = dlssg_picture;")
    check(mark < do_present.index("present_image(src, sw, sh, crop, direct_view);", mark) <
          do_present.index("present_dlssg_picture = false;", mark),
          "do_present: the game picture is not marked for present_image alone (a present that returns early keeps it)")

    # (the copy before the HUD, the mask, the passes)
    takes = block(framegen, "bool dlssg_takes_hud() {")
    check("dlssg::hudless_wanted()" in takes and "dlssg::multiplier() > 1" in takes and "!menu_is_open()" in takes,
          "dlssg_takes_hud: not while frames are made with the menu closed")
    before = block(framegen, "void framegen_hud_before(VkCommandBuffer cmd, Texture* picture, uint32_t level) {")
    check("const bool dlssg = dlssg_takes_hud();" in before and "if (dlssg && hud.sl_unused) return;" in before,
          "framegen_hud_before: no copy for DLSS-G, or one it cannot use")
    note = block(framegen, "void framegen_hudless_note(VkCommandBuffer cmd, Texture* out, uint32_t level) {")
    check("fsr3fi::frames_wanted() || dlssg_takes_hud()" in note, "framegen_hudless_note: DLSS-G's copy is not asked")
    make = block(framegen, "bool framegen_hudless_for_dlssg(VkCommandBuffer cmd, VkImageView view")
    check("hud_source(cmd, hud.frame.view, sw, sh, (int)source.x, (int)source.y, w, h, true)" in make,
          "framegen_hudless_for_dlssg: not FSR 3.1's mask pass")
    check("framegen_scale(cmd, hud.hudless.view, hud.hudless.image, w, h, nullptr, rw, rh)" in make and
          "framegen_hdr(cmd, framegen_scaled_view(), rw, rh, nullptr, rw, rh)" in make,
          "framegen_hudless_for_dlssg: not the present's scale and HDR passes")
    check("hud.pw != sw || hud.ph != sh" in make and "pq" in make[:make.index("hud.sl_unused")+400],
          "framegen_hudless_for_dlssg: a reduced Output resolution or HDR Native's picture is used")
    check("vkCmdClearColorImage(cmd, hud.bb.image" in make, "framegen_hudless_for_dlssg: the bars are not black")
    source = block(framegen, "bool hud_source(VkCommandBuffer cmd, VkImageView frame")
    check("(!dlssg && !fsr3fi::frames_wanted())" in source and "!dlssg && hudless_wanted() && hud_layer(" in source,
          "hud_source: DLSS-G's picture waits for FSR 3.1, or takes its HUD layer")
    idle = block(framegen, "void framegen_idle(bool recorded) {")
    # ((Triforce, 12-05) hud_release(on): the FSR 3.1 HUD layer's fit is kept through a pause while frame generation is on)
    check("if (!dlssg_takes_hud()) hud_release(on);" in idle, "framegen_idle: the HUD's images go every present under DLSS-G")
    release = block(framegen, "void hud_release(bool keep_fit) {")
    check("hud_retire(hud.frame), hud_retire(hud.bb);" in release, "hud_release: DLSS-G's images are kept")

    check("`RX_VK_DLSSG_HUDLESS=0`" in docs, "docs/development.md: RX_VK_DLSSG_HUDLESS is not in the switches table")
    print("PASS: NVIDIA DLSS frame generation is given the picture from before the HUD, in the swapchain image's form")


if __name__ == "__main__":
    main()
