"""(Triforce, FSR3-03) AMD FSR 3.1 gets the motion of what moves by itself, as NVIDIA DLSS and AMD FSR 4 do. Its inputs
(gpu/vk/vk_fsr3_inputs.cpp) had the camera's motion alone (shaders/fsr3_prep.comp): Link, the others and what the game moves
got the motion of what is behind them, and FSR trailed or smeared them. The chain's redraws (gpu/vk/vk_temporal.cpp
capture_motion, actor_motion) served only its own engines: no draw stored its positions while FSR 3.1 drew
(temporal_capture_wanted asked temporal_wanted, false then), and pre_fsr3 took this frame's draws a second time and threw
them away.

What must hold, read from the source (no game, no GPU):
- the draws store their positions, and the skinned ones are noted, while FSR 3.1 upscales (temporal_motion_wanted), and the
  scene's sizes are known to them then (temporal_scene_size asks FSR's own inputs' rule);
- the redraws draw into the motion they are given and go by the history they are given (RedrawTarget), not the chain's own
  alone; the chain gives its own;
- FSR 3.1's motion image is a colour attachment, and its Frame carries the camera as drawn and the frame before's;
- in place of the upscale's dispatch: fsr3_upscale has the chain draw into FSR's motion after its inputs and before its
  passes (temporal_fsr3_motion), the frame's draws taken once, let go when the inputs were not made; the draw state set
  again after (vk_draw.cpp fsr3_stand_in);
- before the bloom: temporal_pre_tonemap takes the draws once and gives them to pre_fsr3, which gives them to fsr3_pre's
  own_motion, called after its inputs and before its passes;
- the Upscaler row's hints for FSR 3.1 no longer say that what moves by itself can trail.
- a tagged world-space piece (a speech bubble, s.ui_tag) is captured with its own slot when the world HUD is on and the
  chain wants motion for a frame generator (vk_draw.cpp push_capture, vk_world_gate.h world_ui_capture_wanted), is redrawn after
  the scene's pieces with no depth test, over the frame generation inputs' motion only, never the motion an upscaler reads, and
  its key is the same across frames.
The old lines fail.

    python -I -B tests/test_fsr3_own_motion.py
"""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
VK = ROOT / "gpu" / "vk"


def check(cond, what):
    if not cond:
        raise SystemExit("FAIL: " + what)


def function(source, head):
    start = source.index(head)
    return source[start:source.index("\n}\n", start) + 3]


def checks_ui(t):
    temporal, fsr3, draw, frag, dact, gate, temporal_h, fgen = (t["temporal"], t["fsr3"], t["draw"], t["frag"], t["dact"], t["gate"],
                                                               t["temporal_h"], t["framegen"])
    # the gate: a tagged piece, not the repeat, not pre-retarget, the feature on, the chain wanting motion; untagged ones none
    check("static inline int world_ui_capture_wanted(int tag, int nested, int pre_retarget, int feature_on, int motion_wanted, int mesh,"
          in gate and "return tag && !nested && !pre_retarget && feature_on && motion_wanted && !mesh && !indirect && instances <= 1;" in gate,
          "vk_world_gate.h has no world_ui_capture_wanted (tag, not the repeat, not pre-retarget, feature on, motion wanted)")
    push = function(draw, "static void push_capture(VkCommandBuffer cmd, const Program& p, const NvnState& s, const DrawArgs& d, const Targets& at,")
    check("world_ui_capture_wanted(s.ui_tag != 0, world_second_on, pre_retarget_on, framegen_world_hud_on(), temporal_capture_wanted()," in push,
          "push_capture does not ask world_ui_capture_wanted with the tag, the repeat, pre-retarget, the feature and the chain")
    check("k.ui = true;" in push and "k.depth = nullptr;" in push, "push_capture does not mark a tagged piece as a UI piece with no depth")
    check("!(s.color.blend_en & 1)" in push, "push_capture's scene branch lost its blend rule (an untagged blended draw gets none)")
    check("temporal_capture_draw(k, &slot);" in push, "push_capture does not ask for a slot")
    start = temporal_h.index("struct CaptureDraw {")
    check("bool ui = false;" in temporal_h[start:temporal_h.index("};", start)], "CaptureDraw has no ui flag")
    # the piece's key is the draw's own key, the same across frames; the UI pieces are taken apart from the scene's
    take = function(temporal, "std::vector<State::Captured> take_captures() {")
    check("stable_partition" in take and "it->frame == now" in take and "s.captured.push_back(std::move(*it))" in take,
          "take_captures does not keep this frame's UI pieces past the upscale's take (a bubble is recorded after it)")
    check("c.frame = frame;" in function(temporal, "void temporal_capture_draw(const CaptureDraw& k, CaptureSlot* out) {"),
          "temporal_capture_draw does not stamp a piece with its frame")
    cd = function(temporal, "void temporal_capture_draw(const CaptureDraw& k, CaptureSlot* out) {")
    check("(!k.depth && !k.ui)" in cd, "temporal_capture_draw refuses a piece with no depth")
    check("dlss_actor::key(" in cd, "temporal_capture_draw lost its key")
    ui = function(temporal, "int ui_motion(VkCommandBuffer cmd, const fsr3_inputs::Frame& f) {")
    check("s.ui_before.find(c.key)" in ui, "a UI piece is not paired with the frame before's by its key")
    # (12b) the stamp: a piece of another frame than the one the generator reads is refused (counted), never drawn
    check("if (!world_ui_piece_drawn(c.frame, f.frame, now)) ui_refuse(s);" in ui and "else pieces.push_back(c);" in ui,
          "ui_motion does not test a piece's stamp against the inputs' frame with world_ui_piece_drawn (refused and counted)")
    # (12c) the present's counter is one on in the default order (texture_frame() ran before the generator records): it is never
    # the piece's or the inputs' frame, and ui_frame (the next frame's 'before', checked against o.last) is the inputs' frame
    check("c.frame != now" not in ui and "f.frame == now" not in ui and "f.frame != now" not in ui and "c.frame == now" not in ui,
          "ui_motion compares a stamp with the present's frame counter (one on in the default order: every piece refused)")
    check("keep{s, pieces, f.frame}" in ui.replace("\n", " "), "ui_motion keeps this frame's pieces under the present's counter, not the inputs' frame")
    check("return piece == inputs && present >= inputs && present - inputs <= 1;" in gate,
          "world_ui_piece_drawn is not 'the piece's stamp is the inputs' frame, the inputs at most one frame old'")
    check("s.ui_refused++ % 600 == 0" in function(temporal, "void ui_refuse(State& s) {"), "ui_refuse does not count and say every 600th")
    check("to.jitter_before" in ui or "f.own.jitter_before" in ui, "ui_motion ignores the jitter before")
    check("dview, f.motion, dlss_actor::kModeUi)" in ui.replace("\n", " ") or "dview, f.motion, dlss_actor::kModeUi);" in ui, "ui_motion does not draw with the UI depth mode")
    check("c.k.depth" not in ui or "c.k.ui" in ui, "ui_motion does not tell the UI pieces apart")
    beg = function(temporal, "bool begin_redraw(")
    check("head[dlss_actor::kUiWord]" in beg, "begin_redraw does not set the UI flag")
    # no depth test over the whole quad: the shader's depth rule is skipped for a UI piece
    check("const bool ui = data.w[67] != 0u;" in frag and "if ((off && !ui) || before.w <= 1e-6) discard;" in frag,
          "dlss_actor.frag still depth-tests the UI pieces")
    check("kUiWord = 67" in dact, "dlss_actor.h's head words have no UI flag at 67")
    # after the scene's pieces, and not in the upscaler's motion
    pub = function(temporal, "int temporal_fsr3_ui_motion(VkCommandBuffer cmd, const fsr3_inputs::Frame& f) {")
    check("ui_motion(cmd, f)" in pub and "std::lock_guard lk(s.mu);" in pub, "temporal_fsr3_ui_motion does not draw the UI pieces under the lock")
    mo = function(temporal, "int fsr3_motion(VkCommandBuffer cmd, const fsr3_inputs::Frame& f, const std::vector<State::Captured>& captures) {")
    check("ui_motion" not in mo and "ui_taken" not in mo, "fsr3_motion (the motion an upscaler reads) draws UI pieces")
    chain = function(temporal, "VkFormat in_format, VkFormat out_format) {")
    check("ui_motion" not in chain and "temporal_fsr3_ui_motion" not in chain, "the chain's own motion (DLSS, XeSS read it) draws UI pieces")
    # (12b) not at the upscale or before the bloom (a bubble is recorded in the HUD stage, after them): the chain's copy of the motion
    # and FSR 3.1's upscale never draw them; the frame generation point does, after take and before the generator reads f.motion
    fg = function(temporal, "void fg_inputs_from_chain(")
    check("ui_motion" not in fg, "fg_inputs_from_chain draws the UI pieces at the upscale (one frame stale)")
    check("ui_motion" not in fsr3, "vk_fsr3.cpp draws the UI pieces at the upscale (a bubble is not recorded yet)")
    pre3 = function(temporal, "bool pre_fsr3(")
    check("ui_motion" not in pre3, "pre_fsr3 draws the UI pieces before the bloom (one frame stale)")
    fi = function(fgen, "int fsr3fi_frames(")
    check(fi.count("temporal_fsr3_ui_motion(cmd, f)") == 1 and 0 <= fi.index("fsr3_inputs::take(f)") < fi.index("temporal_fsr3_ui_motion(cmd, f)")
          < fi.index("in.motion = f.motion"), "fsr3fi_frames does not draw the UI pieces after take and before the generator reads f.motion")
    check(fgen.count("temporal_fsr3_ui_motion(") == 2, "the UI pieces are drawn at a point other than the two generators' (FSR 3.1, NVIDIA DLSS)")

def checks(t):
    checks_ui(t)
    temporal, fsr3, inputs, inputs_h, draw, menu = (t["temporal"], t["fsr3"], t["inputs"], t["inputs_h"], t["draw"],
                                                    t["menu"])
    # the gates: FSR 3.1 too
    check("bool temporal_motion_wanted() { return temporal_wanted() || fsr3_wanted() || temporal_fg_motion(); }" in temporal,
          "temporal_motion_wanted does not include AMD FSR 3.1")
    check("bool temporal_capture_wanted() { return motion_mode() == kMotionCapture && temporal_motion_wanted(); }" in temporal,
          "the draws store their positions only for the chain's own engines")
    skinned = function(temporal, "const char* temporal_note_skinned_draw(const SkinnedDraw& k) {")
    check("!temporal_motion_wanted()) return \"actor motion off\";" in skinned, "the skinned draws are noted only for the chain's engines")
    skin = function(draw, "static const char* skin_check(const NvnState& s, const Program& p, const DrawArgs& d, const Targets& at) {")
    check("!temporal_motion_wanted())" in skin and "|| !temporal_wanted())" not in skin,
          "skin_check takes the skinned draws only for the chain's engines")
    size = function(temporal, "bool temporal_scene_size(uint32_t width, uint32_t height) {")
    check("(fsr3_wanted() && fsr3_inputs::scene_size(width, height))" in size,
          "temporal_scene_size knows no scene while FSR 3.1 upscales in place of the dispatch")
    # the redraws draw where they are told, by the history they are told
    begin = function(temporal, "bool begin_redraw(")
    check("ca[0].imageView = motion," in begin and "s.motion.view" not in begin, "begin_redraw draws into the chain's motion alone")
    capture = function(temporal, "int capture_motion(VkCommandBuffer cmd, const Camera& cam,")
    check("const RedrawTarget& to" in capture and "s.captured_frame == to.last" in capture and
          "to.jitter_before[i]" in capture and "to.motion)" in capture, "capture_motion does not go by its target")
    check("s.last_frame" not in capture and "s.last_jitter" not in capture, "capture_motion still goes by the chain's history")
    actor = function(temporal, "int actor_motion(VkCommandBuffer cmd, const Camera& cam,")
    check("const RedrawTarget& to" in actor and "it->second.frame != to.last" in actor and "to.motion)" in actor,
          "actor_motion does not go by its target")
    check("s.last_frame" not in actor, "actor_motion still goes by the chain's history")
    chain = function(temporal, "VkFormat in_format, VkFormat out_format) {")   # (its definition, not its declaration)
    check("const RedrawTarget into{s.motion.view, last, s.last_jitter};" in chain and
          "captures, into)" in chain and "motion, into)" in chain, "the chain does not give its redraws its own motion")
    # FSR 3.1's inputs: an attachment, and the camera for the redraws
    prep = function(inputs, "bool prepare(VkCommandBuffer cmd, Texture* in, VkImageView in_view, Frame& out, bool linear) {")
    # ((Triforce, FG-4) and a copy's destination: the upscaler chain's motion copied over it for frame generation)
    check("make_image(cmd, s.motion, VK_FORMAT_R16G16_SFLOAT, rw, rh, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT)"
          in prep, "FSR 3.1's motion image is no colour attachment (nor a copy's destination): the redraws cannot draw into it")
    check("o.last = s.last_frame;" in prep and prep.index("o.last = s.last_frame;") < prep.index("s.last_frame = now;"),
          "FSR 3.1's Frame does not carry the frame its history is of")
    for line in ("std::memcpy(o.current, cam.current, sizeof o.current);", "std::memcpy(o.projection, cam.projection, sizeof o.projection);",
                 "std::memcpy(o.before, previous, sizeof o.before);", "std::memcpy(o.reproject, pc.reproject, sizeof o.reproject);",
                 "o.jitter_before[0] = s.last_jitter[0]", "o.depth = cam.depth;", "o.history = motion;"):
        check(line in prep, "FSR 3.1's Frame lacks what the redraws take: " + line)
    check(prep.index("o.jitter_before[0] = s.last_jitter[0]") < prep.index("s.last_jitter[0] = cam.jitter[0]"),
          "FSR 3.1's Frame carries this frame's jitter as the frame before's")
    check("struct Own {" in inputs_h and "} own;" in inputs_h, "vk_fsr3_inputs.h's Frame has no camera for the redraws")
    # fsr3_motion: FSR's motion as the target
    motion = function(temporal, "int fsr3_motion(VkCommandBuffer cmd, const fsr3_inputs::Frame& f, const std::vector<State::Captured>& captures) {")
    check("const RedrawTarget into{f.motion, o.last, o.jitter_before};" in motion and
          "capture_motion(cmd, cam, o.before, o.reproject, f.width, f.height, dview, o.history, captures, into)" in motion and
          "actor_motion(cmd, cam, o.before, o.reproject, f.width, f.height, dview, o.history, into)" in motion,
          "fsr3_motion does not draw into FSR 3.1's motion")
    check("take_captures()" not in motion, "fsr3_motion takes the frame's draws itself (its callers do, once)")
    check("camera_planes(cam);" in motion and "cam.depth = o.depth;" in motion, "fsr3_motion's camera lacks its planes or depth")
    # in place of the upscale's dispatch
    public = function(temporal, "int temporal_fsr3_motion(VkCommandBuffer cmd, const fsr3_inputs::Frame* f) {")
    check(public.count("take_captures()") == 1 and "return fsr3_motion(cmd, *f, captures);" in public and
          "std::lock_guard lk(s.mu);" in public, "temporal_fsr3_motion does not take the frame's draws once, under the lock")
    check("s.asked = texture_frame_no(), s.holding = true;" in public, "the redraws' buffers are not kept while FSR 3.1 draws")
    up = function(fsr3, "bool fsr3_upscale(VkCommandBuffer cmd, uint64_t key, bool known, Texture* in, VkImageView in_view, Texture* out,")
    check("const int own = temporal_fsr3_motion(cmd, &f);" in up, "fsr3_upscale gives FSR 3.1 the camera's motion alone")
    check(up.index("fsr3_inputs::prepare(cmd, in, in_view, f, hdr)") < up.index("temporal_fsr3_motion(cmd, &f)") <
          up.index("std::unique_lock lk(o.mu);") < up.index("fsr3::upscale(cmd, ai)"),   # ((Triforce) unique: let go for DLSS 5
          "fsr3_upscale's own motion is not drawn after its inputs, outside its lock and before its passes")
    check("if (upscaling || fg_own) (void)temporal_fsr3_motion(cmd, nullptr);" in up, "the frame's draws are kept when FSR 3.1's inputs were not made")
    stand = function(draw, "bool fsr3_stand_in(VkCommandBuffer cmd, const NvnState& s, const Program& p) {")
    check("last_pipeline = VK_NULL_HANDLE;" in stand and "vertex_set.on = false" in stand,
          "fsr3_stand_in does not set the draw state again after the redraws")
    # before the bloom
    tone = function(temporal, "Texture* temporal_pre_tonemap(VkCommandBuffer cmd) {")
    check(tone.count("take_captures()") == 1 and "pre_fsr3(cmd, scene, view, rw, rh, ow, oh, captures)" in tone,
          "temporal_pre_tonemap does not give FSR 3.1 the draws it took")
    pre3 = function(temporal, "bool pre_fsr3(")
    check("take_captures()" not in pre3, "pre_fsr3 takes the frame's draws a second time and throws them away")
    check("s.skins.clear()" not in pre3, "pre_fsr3 throws the skinned draws away before the redraws")
    check("fsr3_motion(cmd, f, captures)" in pre3 and "fsr3_pre(cmd, scene, view, ow, oh, &picture, own_motion, &inputs)" in pre3,   # ((Triforce) its inputs for DLSS 5
          "pre_fsr3 does not have the redraws draw into FSR's motion")
    pre = function(fsr3, "bool fsr3_pre(")
    check(pre.index("fsr3_inputs::prepare(cmd, scene, scene_view, f, true)") < pre.index("own_motion(f)") <
          pre.index("fsr3::upscale(cmd, ai)"), "fsr3_pre's own motion is not drawn after its inputs and before its passes")
    # the hints
    hints = function(menu, "const char* hn_upscaler(int v, int variant) {")
    table = hints[:hints.index("};")]
    entries = [e for e in table.split('",\n') if e.strip()][:7]
    # ((Triforce, options_version 7) one line per engine: FSR 3.1's Native AA reads as FSR 3.1's, v = ur::engine(v))
    # ((Triforce, 12-06) in a player's words since the options' rework: "AMD FSR 3.1: works on any graphics card.")
    fsr3_rows = [e for e in entries if "AMD FSR 3.1: works on any graphics card" in e]
    check(len(fsr3_rows) == 1 and "v = ur::engine(v);" in hints, "hn_upscaler's FSR 3.1 line is not found")
    for e in fsr3_rows:
        check("trail" not in e, "the FSR 3.1 hint still says that what moves by itself can trail")


MUTATIONS = [
    ("the old capture gate", "temporal",
     "bool temporal_capture_wanted() { return motion_mode() == kMotionCapture && temporal_motion_wanted(); }",
     "bool temporal_capture_wanted() { return motion_mode() == kMotionCapture && temporal_wanted(); }"),
    ("the old scene size", "temporal", " ||\n           (fsr3_wanted() && fsr3_inputs::scene_size(width, height)) ||", " ||"),
    ("the second take", "temporal", "    s.asked = texture_frame_no(), s.holding = true;\n    VkImageView picture = VK_NULL_HANDLE;",
     "    (void)take_captures();\n    s.asked = texture_frame_no(), s.holding = true;\n    VkImageView picture = VK_NULL_HANDLE;"),
    ("the chain's motion only", "temporal", "ca[0].imageView = motion,", "ca[0].imageView = s.motion.view,"),
    ("no attachment", "inputs", "rw, rh, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT)", "rw, rh)"),
    ("the camera's motion alone", "fsr3", "    const int own = temporal_fsr3_motion(cmd, &f);\n", "    const int own = 0;\n"),
    ("the tag check dropped", "draw", "world_ui_capture_wanted(s.ui_tag != 0,", "world_ui_capture_wanted(1,"),
    ("the UI pieces depth-tested", "frag", "if ((off && !ui) || before.w <= 1e-6) discard;", "if (off || before.w <= 1e-6) discard;"),
    ("the UI pieces at the upscale", "fsr3", "    const int own = temporal_fsr3_motion(cmd, &f);\n",
     "    (void)temporal_fsr3_ui_motion(cmd, f);\n    const int own = temporal_fsr3_motion(cmd, &f);\n"),
    ("the UI pieces before the bloom", "temporal",
     "    s.cam.valid = false;   // (each frame's own: FSR 3.1 keeps a camera of its own. The skinned draws: actor_motion's)\n",
     "    s.cam.valid = false;   // (each frame's own: FSR 3.1 keeps a camera of its own. The skinned draws: actor_motion's)\n"
     "    (void)ui_motion(cmd, {});\n"),
    ("the UI pieces at the chain's copy", "temporal",
     "    if (s.motion.image) (void)fsr3_inputs::chain_motion(cmd, s.motion.image, rw, rh);\n",
     "    if (s.motion.image) (void)fsr3_inputs::chain_motion(cmd, s.motion.image, rw, rh);\n    (void)ui_motion(cmd, {});\n"),
    ("the UI pieces missing at the generator", "framegen", "    (void)temporal_fsr3_ui_motion(cmd, f);\n", ""),
    ("the UI pieces after the generator reads", "framegen", "    in.depth = f.depth, in.motion = f.motion;\n",
     "    in.depth = f.depth, in.motion = f.motion;\n    (void)temporal_fsr3_ui_motion(cmd, f);\n"),
    ("the stamp not checked", "temporal", "!world_ui_piece_drawn(c.frame, f.frame, now)", "f.frame != now"),
    ("the present's counter again", "temporal", "!world_ui_piece_drawn(c.frame, f.frame, now)", "c.frame != now || f.frame != now"),
    ("the piece's stamp dropped from the test", "gate", "return piece == inputs && present", "return present"),
    ("the inputs' frame not the next before", "temporal", "keep{s, pieces, f.frame}", "keep{s, pieces, now}"),
    ("the stamp not set", "temporal", "c.frame = frame;", ""),
    ("the UI pieces paired by their address", "temporal", "s.ui_before.find(c.key)", "s.ui_before.find(c.address)"),
    ("the old hint", "menu", "\"AMD FSR 3.1: works on any graphics card.\",",
     "\"AMD FSR 3.1: works on any graphics card. Things that move on their own can leave faint trails for now.\","),
]


def main():
    texts = {"temporal": (VK / "vk_temporal.cpp").read_text(encoding="utf-8"),
             "fsr3": (VK / "vk_fsr3.cpp").read_text(encoding="utf-8"),
             "framegen": (VK / "vk_framegen.cpp").read_text(encoding="utf-8"),
             "inputs": (VK / "vk_fsr3_inputs.cpp").read_text(encoding="utf-8"),
             "inputs_h": (VK / "vk_fsr3_inputs.h").read_text(encoding="utf-8"),
             "draw": (VK / "vk_draw.cpp").read_text(encoding="utf-8"),
             "menu": (VK / "vk_menu.cpp").read_text(encoding="utf-8"),
             "frag": (VK / "shaders" / "dlss_actor.frag").read_text(encoding="utf-8"),
             "dact": (VK / "dlss_actor.h").read_text(encoding="utf-8"),
             "gate": (VK / "vk_world_gate.h").read_text(encoding="utf-8"),
             "temporal_h": (VK / "vk_temporal.h").read_text(encoding="utf-8")}
    checks(texts)
    for name, which, new, old in MUTATIONS:
        check(new in texts[which], "the mutation '%s' has nothing to change" % name)
        t = dict(texts)
        t[which] = t[which].replace(new, old, 1)
        try:
            checks(t)
        except SystemExit:
            continue
        raise SystemExit("FAIL: the mutation '%s' passed" % name)
    print("PASS: AMD FSR 3.1 gets the motion of what moves by itself, in place of the dispatch and before the bloom; the old "
          "lines fail")


if __name__ == "__main__":
    main()
