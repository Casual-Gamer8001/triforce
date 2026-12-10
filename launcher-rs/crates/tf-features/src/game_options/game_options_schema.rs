//! Ports launcher/Logic/GameOptions/GameOptionsSchema.cs.
//! The game's Options menu as data: gpu/vk/vk_menu.cpp's Row table (rows[]), the tx_* functions that label its values, the
//! keys ini_key gives them, the defaults of vk_menu.h's Options, and (options_version 8) the merged rows of merged_rows.h. Every
//! row the game keeps in triforce_options.ini is here except the ones KEPT_KEYS names (the Debug tab, the Layout preset, the
//! lines options_version 8 dropped); the Game language is language.txt's, not this file's (Languages). Labels are the menu's
//! own words: players compare them. Where the menu's label depends on this PC (the display's refresh, a gyroscope, what the
//! driver runs) the label here is the one the menu shows when it knows nothing of it. When vk_menu.cpp's table changes, change
//! this one: the test "schema matches vk_menu.cpp" reads the table and says what differs.
use std::collections::HashMap;
use std::path::PathBuf;
use std::sync::{Arc, LazyLock, RwLock};

use super::game_option_row::{
    ChoiceList, Format, GameOptionKind, GameOptionMerge, GameOptionPart, GameOptionRow, GameOptionTab, GameOptionValues,
};

/// Whose low-latency library the Low latency row stands for (merged_rows.h Vendor): NVIDIA Reflex, AMD Anti-Lag 2, or
/// neither (the game hides the row there).
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum LatencyVendor {
    /// Neither: the row has Off alone.
    None,
    /// NVIDIA Reflex: Off, On, On + Boost.
    Nvidia,
    /// AMD Anti-Lag 2: Off, On.
    Amd,
}

/// The error a key no row has gives (C#: KeyNotFoundException, "no Options row has the key ...").
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct KeyNotFound(pub String);

impl std::fmt::Display for KeyNotFound {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        write!(f, "no Options row has the key {}", self.0)
    }
}

impl std::error::Error for KeyNotFound {}

/// The file the game reads at its start and writes at every change in its menu, in the game folder.
pub const FILE_NAME: &str = "triforce_options.ini";
/// The options_version the launcher brings a file up to: the format menu_init's rules read, and output_sizes.h's
/// OUTPUT_OPTIONS_VERSION. The game itself writes 10 since 11-24 (vk_menu.cpp save): 10 changed the keys alone (Plus is Tab,
/// no longer Enter too: host/nn_hid.c binds_load moves a file's old default pair, and only while the file's version is below
/// 10). The launcher has no key rows and no rule for 10, so it stops at 9: a file it brings up to date still has the game's
/// own key migration ahead of it, and a 10 is left as it is.
pub const CURRENT_VERSION: i32 = 9;

/// The Output resolution's key.
pub const OUTPUT_RES_KEY: &str = "output_res";
/// The Output width's key.
pub const OUTPUT_WIDTH_KEY: &str = "output_width";
/// The Output height's key.
pub const OUTPUT_HEIGHT_KEY: &str = "output_height";
/// The Aspect ratio (Ultrawide) row's key.
pub const ULTRAWIDE_KEY: &str = "ultrawide";
/// The Custom size the player entered, &lt;w&gt;x&lt;h&gt;, kept by the game's menu while a screen's size is in output_width
/// and output_height (vk_menu.cpp remembered_custom); empty or absent when there is none. The menu reads it under any Output
/// resolution, and so does GameOptionsFile. No row.
pub const CUSTOM_SIZE_KEY: &str = "output_custom_size";
/// The Render resolution's key.
pub const RESOLUTION_KEY: &str = "resolution";
/// The Upscaler's key.
pub const UPSCALER_KEY: &str = "dlss";
/// The Rumble strength's key.
pub const RUMBLE_KEY: &str = "rumble_strength";
/// The GPU device's key.
pub const GPU_KEY: &str = "gpu_device";
/// The Microphone's key.
pub const MIC_KEY: &str = "microphone";
/// The file's format line.
pub const VERSION_KEY: &str = "options_version";
/// The Microphone's device, by its name.
pub const MIC_DEVICE_KEY: &str = "microphone_device";
/// The HDR merged row's key (the launcher's alone: no line has it, its parts' keys are the file's).
pub const HDR_KEY: &str = "@hdr";
/// The Frame generation merged row's key.
pub const FRAME_GEN_KEY: &str = "@frame_generation";
/// ((Triforce, 0.9.3) The Frame generation multiplier merged row's key.
pub const FRAME_GEN_MULT_KEY: &str = "@frame_generation_multiplier";
/// The Frame pacing merged row's key.
pub const PACING_KEY: &str = "@frame_pacing";
/// The Low latency merged row's key.
pub const LATENCY_KEY: &str = "@low_latency";
/// The game's list of its graphics cards, in its game folder.
pub const GPU_LIST_FILE: &str = "triforce_gpus.txt";
/// The GPU device row's card by its name, beside its number.
pub const GPU_NAME_KEY: &str = "gpu_device_name";

/// The names of the graphics cards, in the order the game counts them.
pub type GpuNamesFn = Arc<dyn Fn() -> Vec<String> + Send + Sync>;
/// Whose low-latency library the Low latency row is.
pub type LatencyVendorFn = Arc<dyn Fn() -> LatencyVendor + Send + Sync>;

static GPU_NAMES: RwLock<Option<GpuNamesFn>> = RwLock::new(None);
static LATENCY_VENDOR_OF: RwLock<Option<LatencyVendorFn>> = RwLock::new(None);

/// The names of the graphics cards, in the order the game counts them (its GPU device row's 1 is the first), for the GPU
/// device row's labels. The launcher sets it (use_system_gpus, use_game_gpus). The game lists the cards Vulkan gives it,
/// which is usually but not always the order Windows lists them in. None: "1: Device 1" and so on, as the menu shows a card
/// it has no name for.
pub fn gpu_names() -> Option<GpuNamesFn> {
    GPU_NAMES.read().unwrap_or_else(|e| e.into_inner()).clone()
}

/// Sets gpu_names().
pub fn set_gpu_names(f: Option<GpuNamesFn>) {
    *GPU_NAMES.write().unwrap_or_else(|e| e.into_inner()) = f;
}

/// gpu_names() from this PC's display adapters (tf_logic's Gpus.List()).
pub fn use_system_gpus() {
    set_gpu_names(Some(Arc::new(system_gpu_names)));
}

fn system_gpu_names() -> Vec<String> {
    tf_logic::gpu::gpus::list().into_iter().map(|g| g.name).collect()
}

/// ((Triforce) 11-19, ticket "GPU read issue") gpu_names() as the game counts them: the game folder's triforce_gpus.txt
/// ("&lt;value&gt;\t&lt;name&gt;" lines, gpu/vk/vk_main.cpp pick_device), which the game writes at every start. Windows' order
/// of the display adapters is not Vulkan's on every PC: on a laptop with an Intel UHD 770 and an RTX 3050 the launcher's "1:
/// NVIDIA" saved the value the game reads as the Intel. Without the file (a game that has not started since v0.5.3):
/// Windows' order, as before.
pub fn use_game_gpus(game_folder: impl Fn() -> Option<PathBuf> + Send + Sync + 'static) {
    set_gpu_names(Some(Arc::new(move || {
        if let Some(g) = game_folder() {
            if let Ok(bytes) = std::fs::read(g.join(GPU_LIST_FILE)) {
                let text = String::from_utf8_lossy(&bytes);
                let mut names: Vec<String> = Vec::new();
                for line in text.split('\n') {
                    let line = line.strip_suffix('\r').unwrap_or(line);
                    if let Some(tab) = line.find('\t') {
                        if tab > 0 && line[..tab].trim().parse::<i64>().ok() == Some(names.len() as i64 + 1) {
                            names.push(line[tab + 1..].trim().to_string());
                        }
                    }
                }
                if !names.is_empty() {
                    return names;
                }
            }
        }
        system_gpu_names()
    })));
}

/// ((Triforce, options_version 8) Whose library the Low latency row is, as the game decides it by the card it runs on
/// (vk_menu.cpp latency_vendor: Reflex on an NVIDIA card, Anti-Lag 2 on an AMD one). None: NVIDIA's, the row's widest (Off,
/// On, On + Boost). The launcher sets it (use_system_latency).
pub fn latency_vendor_of() -> Option<LatencyVendorFn> {
    LATENCY_VENDOR_OF.read().unwrap_or_else(|e| e.into_inner()).clone()
}

/// Sets latency_vendor_of().
pub fn set_latency_vendor_of(f: Option<LatencyVendorFn>) {
    *LATENCY_VENDOR_OF.write().unwrap_or_else(|e| e.into_inner()) = f;
}

/// latency_vendor_of() from the card that most likely runs the game (Gpus.Main(): an NVIDIA or AMD one before an integrated
/// Intel one).
pub fn use_system_latency() {
    set_latency_vendor_of(Some(Arc::new(|| match tf_logic::gpu::gpus::main().map(|g| g.vendor) {
        Some(tf_logic::gpu::GpuVendor::Nvidia) => LatencyVendor::Nvidia,
        Some(tf_logic::gpu::GpuVendor::Amd) => LatencyVendor::Amd,
        _ => LatencyVendor::None,
    })));
}

pub(crate) fn latency_now() -> LatencyVendor {
    latency_vendor_of().map(|f| f()).unwrap_or(LatencyVendor::Nvidia)
}

/// merged_rows.h latency_hi: the Low latency row's last value for this vendor (2 Reflex's On + Boost, 1 Anti-Lag 2's On).
pub fn latency_hi(v: LatencyVendor) -> i32 {
    match v {
        LatencyVendor::Nvidia => 2,
        LatencyVendor::Amd => 1,
        LatencyVendor::None => 0,
    }
}

// ---- the keys ----

/// vk_menu.cpp ini_key: a few rows keep the keys they were first saved with (the rows renamed since, options_version 8's
/// groups among them); every other row's key is its name lower-cased, its spaces as '_', cut to 31 characters.
pub fn ini_key(name: &str) -> String {
    let fixed = match name {
        "Output resolution" => OUTPUT_RES_KEY,
        "Render resolution" => RESOLUTION_KEY,
        "Frame rate cap" => "frame_rate_cap",
        "Upscaler" => UPSCALER_KEY,
        "Start next frame early" => "tail_early",
        // ((Triforce, 12-06) "Fullscreen screen" until the options' rework
        "Fullscreen monitor" => "fullscreen_screen",
        "Aspect ratio" => "ultrawide",
        "HUD position" => "ultrawide_hud",
        "Menu sides" => "ultrawide_menus",
        "Paper white" => "hdr_paper_white",
        "Peak brightness" => "hdr_peak_brightness",
        "UI brightness" => "renodx_ui_brightness",
        "Tonemapper" => "renodx_tonemapper",
        "Gamma correction" => "renodx_gamma_correction",
        "Color space" => "renodx_color_space",
        "Exposure" => "renodx_exposure",
        "Middle gray" => "renodx_midgray",
        "Match tone slope" => "renodx_match_tone_slope",
        "Tone slope" => "renodx_tone_slope",
        "Hue clip" => "renodx_hue_clip",
        "Highlight saturation" => "renodx_highlight_saturation",
        "Blowout" => "renodx_blowout",
        "Flare" => "renodx_flare",
        "Hue correction" => "renodx_hue_correction",
        "Color grading" => "renodx_color_grading",
        "Highlights" => "renodx_highlights",
        "Shadows" => "renodx_shadows",
        "Contrast" => "renodx_contrast",
        "Saturation" => "renodx_saturation",
        "Bloom" => "renodx_bloom",
        // ((Triforce) 11-24/25: HUD placement's Custom rows, Auto (this PC), the Controller speaker rows: ini_key's table)
        "Hearts and magic across" => "hud_health_x",
        "Hearts and magic up" => "hud_health_y",
        "Hearts and magic size" => "hud_health_scale",
        "Buttons across" => "hud_buttons_x",
        "Buttons up" => "hud_buttons_y",
        "Buttons size" => "hud_buttons_scale",
        "Minimap across" => "hud_minimap_x",
        "Minimap up" => "hud_minimap_y",
        "Minimap size" => "hud_minimap_scale",
        "Auto (this PC)" => "auto_pc",
        "Speaker volume" => "pad_speaker_volume",
        "Controller sync" => "pad_speaker_sync",
        "Headphones on the controller" => "pad_speaker_headphones",
        "Headphone volume" => "pad_speaker_headphone_volume",
        "Navi's voice" => "pad_speaker_navi_voice",
        "Navi's flight sounds" => "pad_speaker_navi_sound",
        "Z-targeting" => "pad_speaker_target",
        "Ocarina" => "pad_speaker_ocarina",
        "Pick-ups" => "pad_speaker_pickup",
        "Items" => "pad_speaker_item",
        "Fairies" => "pad_speaker_fairy",
        "Interface sounds" => "pad_speaker_ui",
        "Stone of Agony" => "pad_speaker_agony",
        "Low health alarm" => "pad_speaker_low_health",
        "Fishing" => "pad_speaker_fishing",
        "Bottles" => "pad_speaker_bottle",
        _ => "",
    };
    if !fixed.is_empty() {
        return fixed.to_string();
    }
    name.chars()
        .map(|c| if c == ' ' { '_' } else if c.is_ascii_uppercase() { c.to_ascii_lowercase() } else { c })
        .take(31)
        .collect()
}

// ---- the labels (the tx_* functions) ----

fn v(o: Option<&dyn GameOptionValues>, key: &str, dflt: i32) -> i32 {
    o.map(|o| o.get(key)).unwrap_or(dflt)
}
fn pick(t: &[&str], v: i32) -> String {
    t[v.clamp(0, t.len() as i32 - 1) as usize].to_string()
}
fn or_first(t: &[&str], v: i32) -> String {
    (if v >= 0 && (v as usize) < t.len() { t[v as usize] } else { t[0] }).to_string()
}
fn pct(v: i32) -> String {
    format!("{v}%")
}
fn on_off(v: i32) -> String {
    (if v != 0 { "On" } else { "Off" }).to_string()
}

fn tx_onoff(v: i32, _: Option<&dyn GameOptionValues>) -> String {
    on_off(v)
}
fn tx_vibration(v: i32, _: Option<&dyn GameOptionValues>) -> String {
    (if v == 2 { "Off" } else if v == 1 { "Basic" } else { "Auto" }).to_string()
}
fn tx_menu_shortcut(v: i32, _: Option<&dyn GameOptionValues>) -> String {
    (match v {
        4 => "Insert, F1, Esc or touchpad",
        3 => "Insert, F1 or touchpad",
        2 => "Insert, F1 or Esc",
        0 => "Insert or F1",
        _ => "F1 only",
    })
    .to_string()
}
fn tx_hdr(v: i32) -> String {
    (if v == 1 { "Expanded" } else if v == 2 { "Native" } else { "Off" }).to_string()
}
/// tx_hdr_mode: the HDR row, opts.hdr with RenoDX HDR as its fourth value.
fn tx_hdr_mode(v: i32, _: Option<&dyn GameOptionValues>) -> String {
    if v == HDR_RENODX { "Native + RenoDX".into() } else { tx_hdr(v.clamp(0, 2)) }
}
fn tx_nits(v: i32, _: Option<&dyn GameOptionValues>) -> String {
    format!("{v} nits")
}
/// tx_fps_cap. 6, Monitor's rate, shows the display's rate in the game ("Monitor's rate (144)") once it knows it.
fn tx_fps_cap(v: i32, _: Option<&dyn GameOptionValues>) -> String {
    if v < 0 {
        return (if v == -1 { "45" } else if v == -2 { "40" } else { "30" }).into();
    }
    if v >= 7 {
        return "Uncapped".into();
    }
    if v >= 6 {
        return "Monitor's rate".into();
    }
    ["60 (the console's)", "90", "120", "144", "165", "240"][v as usize].into()
}
fn tx_steady_fps(v: i32) -> String {
    (if v == 1 { "Any rate" } else if v == 2 { "Refresh steps" } else { "Off" }).to_string()
}
/// tx_pacing: Frame pacing and Steady frame rate in one row.
fn tx_pacing(v: i32, _: Option<&dyn GameOptionValues>) -> String {
    pick(&["Off", "Even", "Steady, any rate", "Steady, refresh steps"], v)
}
/// tx_gyro without a controller's answer (the game adds "(gyro found)" and the like).
fn tx_gyro(v: i32, _: Option<&dyn GameOptionValues>) -> String {
    on_off(v)
}
fn tx_mousecam(v: i32, _: Option<&dyn GameOptionValues>) -> String {
    (if v == 2 { "Off" } else if v != 0 { "Native" } else { "As the stick" }).to_string()
}
fn tx_sens(v: i32, _: Option<&dyn GameOptionValues>) -> String {
    let a = v.unsigned_abs();
    format!("{}{}.{:02}", if v < 0 { "-" } else { "" }, a / 100, a % 100)
}
const LATENCY_NAMES: [&str; 3] = ["Off", "On", "On + Boost"];
/// tx_latency: the Low latency row by the card's maker (with DLSS frame generation the game shows Reflex's Off as On:
/// Streamline's Reflex is always on).
fn tx_latency(v: i32, _: Option<&dyn GameOptionValues>) -> String {
    LATENCY_NAMES[v.clamp(0, latency_hi(latency_now())) as usize].into()
}
const ENGINES: [&str; 10] =
    ["Game", "NVIDIA DLSS", "NVIDIA DLSS", "AMD FSR 3.1", "AMD FSR 4", "AMD FSR 4", "AMD FSR 3.1", "Off", "Intel XeSS", "Intel XeSS"];
/// tx_upscaler: the engine alone (options_version 8: DLAA and the native AAs are the Render resolution's Native (100%)); the
/// game names FSR 4 by the version AMD's library runs once it has asked ("AMD FSR 4.1").
fn tx_upscaler(v: i32, _: Option<&dyn GameOptionValues>) -> String {
    ENGINES[engine(v) as usize].into()
}
/// tx_dlss_model without RX_VK_DLSS_PRESET.
fn tx_dlss_model(v: i32, _: Option<&dyn GameOptionValues>) -> String {
    pick(&["Transformer (K)", "Transformer 2 (M)", "Transformer 2 (L)", "NVIDIA default"], v)
}
fn tx_aniso(v: i32, _: Option<&dyn GameOptionValues>) -> String {
    or_first(&["Game", "2x", "4x", "8x", "16x"], v)
}
/// ((Triforce) 11-24) the Fullscreen screen row: the game names each screen by the monitor's name and size, which the
/// launcher does not know; here they are counted in the game's order (the game also keeps fullscreen_screen_name).
fn tx_fs_screen(v: i32, _: Option<&dyn GameOptionValues>) -> String {
    if v <= 0 { "Automatic".into() } else { format!("Screen {v}") }
}
fn tx_vsync(v: i32, _: Option<&dyn GameOptionValues>) -> String {
    (if v == 2 { "Every refresh" } else if v != 0 { "On" } else { "Off" }).to_string()
}
fn tx_colour_vision(v: i32, _: Option<&dyn GameOptionValues>) -> String {
    or_first(&["Off", "Protan (red-green)", "Deutan (red-green)", "Tritan (blue-yellow)"], v)
}
fn tx_grass_distance(v: i32, _: Option<&dyn GameOptionValues>) -> String {
    or_first(&["Game's", "2x", "3x", "4x"], v)
}
fn tx_shadow_res(v: i32, _: Option<&dyn GameOptionValues>) -> String {
    or_first(&["Game's", "High", "Highest"], v)
}
/// tx_tex_detail: the game adds the level Automatic gives ("Automatic (Full)") once its first texture is made.
fn tx_tex_detail(v: i32, _: Option<&dyn GameOptionValues>) -> String {
    or_first(&["Automatic", "Full", "Reduced", "Low"], v)
}
fn tx_percent(v: i32, _: Option<&dyn GameOptionValues>) -> String {
    pct(v)
}
fn tx_rdx_tonemap(v: i32, _: Option<&dyn GameOptionValues>) -> String {
    (if v == 2 { "RenoDRT" } else if v != 0 { "PsychoV35" } else { "Vanilla" }).to_string()
}
fn tx_rdx_gamma(v: i32, _: Option<&dyn GameOptionValues>) -> String {
    (if v == 1 { "2.2" } else if v == 2 { "BT.1886 (2.4)" } else { "Off" }).to_string()
}
fn tx_rdx_midgray(v: i32, _: Option<&dyn GameOptionValues>) -> String {
    (if v == 1 { "Vanilla" } else if v == 2 { "Eye adaptation" } else { "Render" }).to_string()
}
fn tx_rdx_space(v: i32, _: Option<&dyn GameOptionValues>) -> String {
    (if v == 1 { "BT.709" } else if v == 2 { "DCI-P3" } else { "Vanilla" }).to_string()
}
fn tx_rdx_grade(v: i32, _: Option<&dyn GameOptionValues>) -> String {
    v.to_string()
}
fn tx_speed(v: i32, _: Option<&dyn GameOptionValues>) -> String {
    (if v != 0 { "Real time" } else { "Per frame" }).to_string()
}
fn tx_text_speed(v: i32, _: Option<&dyn GameOptionValues>) -> String {
    or_first(&["Normal", "2x", "4x", "Instant"], v)
}
fn tx_text_size(v: i32, _: Option<&dyn GameOptionValues>) -> String {
    or_first(&["Normal", "110%", "125%", "150%", "175%"], v)
}
fn tx_damage_taken(v: i32, _: Option<&dyn GameOptionValues>) -> String {
    ["Half", "Normal", "Double", "Quadruple"][if (0..4).contains(&v) { v as usize } else { 1 }].into()
}
/// tx_fov: percent of the game's own angle.
fn tx_fov(v: i32, _: Option<&dyn GameOptionValues>) -> String {
    if v == 100 { "100% (the game's)".into() } else { pct(v) }
}
/// ((Triforce, N64 Classic) 4:3, the row's last)
const SHAPES: [&str; 5] = ["16:9", "16:10", "21:9", "32:9", "4:3"];
/// tx_shape: the row's choice, or the shape of an Output resolution that has its own (the row then has nothing to choose)
/// with its size. (The game shows HOS_ASPECT's there while it is set.)
fn tx_ultrawide(value: i32, o: Option<&dyn GameOptionValues>) -> String {
    if !output_shaped(o) {
        return pick(&SHAPES, value);
    }
    let (w, h) = output_size_of(v(o, OUTPUT_RES_KEY, 0), o);
    format!("{} ({w}x{h})", shape_name(w as f64 / h as f64))
}
/// shape_name: one of the Ultrawide row's where it is that one, else its width for a height of 1 (2.40:1).
fn shape_name(ratio: f64) -> String {
    for row in 1..=3 {
        if (ratio / ultrawide_ratio(row) - 1.0).abs() < 0.001 {
            return SHAPES[row as usize].into();
        }
    }
    format!("{ratio:.2}:1")
}
fn tx_pixels(v: i32, _: Option<&dyn GameOptionValues>) -> String {
    v.to_string()
}
fn tx_wide_hud(v: i32, _: Option<&dyn GameOptionValues>) -> String {
    (if v != 0 { "Screen edges" } else { "Middle" }).to_string()
}
fn tx_wide_menus(v: i32, _: Option<&dyn GameOptionValues>) -> String {
    pick(&["Full width", "Centred, blurred sides", "Centred, black bars", "Extended"], v)
}
fn tx_prompts(v: i32, _: Option<&dyn GameOptionValues>) -> String {
    pick(&["Auto", "Switch", "Xbox", "PlayStation 4", "PlayStation 5", "Steam Deck", "Keyboard & mouse"], v)
}
fn tx_rumble(v: i32, _: Option<&dyn GameOptionValues>) -> String {
    if v != 0 { pct(v) } else { "Off".into() }
}
fn tx_volume(v: i32, _: Option<&dyn GameOptionValues>) -> String {
    if v != 0 { pct(v) } else { "Muted".into() }
}
fn tx_menu_sounds(v: i32, _: Option<&dyn GameOptionValues>) -> String {
    if v != 0 { pct(v) } else { "Off".into() }
}
fn tx_sprint(v: i32, _: Option<&dyn GameOptionValues>) -> String {
    (if v == 1 { "Left stick click" } else if v == 2 { "B" } else { "Off" }).to_string()
}
fn tx_sprint_mode(v: i32, _: Option<&dyn GameOptionValues>) -> String {
    (if v != 0 { "Hold" } else { "Toggle" }).to_string()
}
/// ((Triforce) the Assignable D-Pad (gpu/vk/radial_menu.cpp): up keeps Navi with three slots
fn tx_radial_dpad(v: i32, _: Option<&dyn GameOptionValues>) -> String {
    (if v == 1 { "3-Slot + Navi" } else if v == 2 { "4-Slot" } else { "Off" }).to_string()
}
/// ((Triforce, 12-05) as vk_menu.cpp tx_camera_follow)
fn tx_camera_follow(v: i32, _: Option<&dyn GameOptionValues>) -> String {
    (match v.clamp(0, 4) {
        1 => "After 1 s",
        2 => "After 2 s",
        3 => "After 3 s",
        4 => "After 5 s",
        _ => "Off (R3 or ZL)",
    })
    .to_string()
}
/// tx_own_dead_zone: -1 is XInput's own (~24%), the Default (options_version 8: the shared Stick dead zone is gone).
fn tx_own_dead_zone(v: i32, _: Option<&dyn GameOptionValues>) -> String {
    if v < 0 { "Default (24%)".into() } else { pct(v) }
}
fn tx_walk_key(v: i32, _: Option<&dyn GameOptionValues>) -> String {
    or_first(&["Off", "Caps Lock", "Shift", "Ctrl", "Tab"], v)
}
fn tx_audio_output(v: i32, _: Option<&dyn GameOptionValues>) -> String {
    or_first(&["Auto", "Stereo", "5.1", "Mono"], v)
}
fn tx_deadzone(v: i32, _: Option<&dyn GameOptionValues>) -> String {
    pick(&["Low", "Standard", "High"], v)
}
fn tx_mesh(v: i32, _: Option<&dyn GameOptionValues>) -> String {
    (if v == 1 { "Compute fallback" } else { "Auto" }).to_string()
}
// ((Triforce, 12-06) tx_foliage, tx_rain: the Scenery group's rows (vk_menu.cpp's own)
fn tx_foliage(v: i32, _: Option<&dyn GameOptionValues>) -> String {
    (match v { 1 => "Reduced", 2 => "Off", _ => "Full" }).to_string()
}
fn tx_rain(v: i32, _: Option<&dyn GameOptionValues>) -> String {
    (if v == 1 { "Off" } else { "On" }).to_string()
}
// ((Triforce) 11-24/25: the rows the game added since: tx_hud_placement, tx_fsr4_model, n64_rules.h name, reshade_menu.h
// preset_choices (reshade/fx_builtin.h's numbers, the Clarity looks last), tx_menu_lang (menu_i18n.h kLangs), and the
// Controller speaker's tx_pad_*)
fn tx_hud_placement(v: i32, _: Option<&dyn GameOptionValues>) -> String {
    (if v != 0 { "Custom" } else { "Game's" }).to_string()
}
fn tx_fsr4_model(v: i32, _: Option<&dyn GameOptionValues>) -> String {
    (if v != 0 { "Lite (INT8)" } else { "Auto (AMD's)" }).to_string()
}
fn tx_n64(v: i32, _: Option<&dyn GameOptionValues>) -> String {
    (if v == 1 { "Faithful" } else if v == 2 { "Remembered" } else { "Off" }).to_string()
}
const RESHADE_PRESETS: [&str; 27] = [
    "Off", "Warm", "Cool", "User", "HDR Vibrance", "Depth View", "Depth Haze",
    "Serfrost (Recommended)", "Serfrost (Dim Display)", "Serfrost (Bright Display)", "Bruz", "t3nka Neutral+", "Jamie",
    "Contrasty", "The Complaining Gamer", "Filmic", "CellHunter", "ViskClarity", "Survival of the Wild (Warmer)",
    "Survival of the Wild (Colder)", "Godot's Mexican", "Hexaae's Clear", "MaranBr (Little More Intense)",
    "YeMaoWuXin (Bright Colors)", "YeMaoWuXin (Vivid and Clear)", "Cobalt (Saturated & Bright)", "Clarity Base",
];
fn tx_reshade(v: i32, _: Option<&dyn GameOptionValues>) -> String {
    pick(&RESHADE_PRESETS, v)
}
const MENU_LANGUAGES: [&str; 14] = [
    "English", "Português (Brasil)", "Español (Latinoamérica)", "Español (España)", "Français", "Deutsch", "Italiano",
    "Nederlands", "Polski", "Русский", "日本語", "한국어", "简体中文", "繁體中文",
];
fn tx_menu_lang(v: i32, _: Option<&dyn GameOptionValues>) -> String {
    if v <= 0 { "Auto (game's language)".into() } else { pick(&MENU_LANGUAGES, v - 1) }
}
fn tx_pad_speaker(v: i32, _: Option<&dyn GameOptionValues>) -> String {
    (if v == 1 { "Controller only" } else if v == 2 { "Controller + TV" } else { "Off" }).to_string()
}
fn tx_pad_headphones(v: i32, _: Option<&dyn GameOptionValues>) -> String {
    (if v == 1 { "Controller sounds" } else if v == 2 { "All sound" } else { "Off" }).to_string()
}
fn tx_pad_sync(v: i32, _: Option<&dyn GameOptionValues>) -> String {
    if v < 0 {
        format!("TV waits {} ms", -(v as i64))
    } else if v > 0 {
        format!("Controller waits {v} ms")
    } else {
        "0 ms".into()
    }
}
// ((Triforce) and the levels between On and Full, saved after Full's 2: gpu/vk/fps_levels.h)
fn tx_perf(v: i32, _: Option<&dyn GameOptionValues>) -> String {
    (match v {
        1 => "On",
        2 => "Full",
        3 => "Frame time",
        4 => "Graph",
        5 => "Breakdown",
        6 => "Dev",
        _ => "Off",
    })
    .to_string()
}
/// Frame generation's method (vk_menu.cpp tx_fg_method). FSR 4 is "AMD FSR" here: its version is the game's to show.
fn tx_fg_method(v: i32, _: Option<&dyn GameOptionValues>) -> String {
    pick(&["Off", "Triforce", "AMD FSR 3.1", "AMD FSR", "NVIDIA DLSS"], v)
}
/// Its multiplier (tx_fg_mult). Where the method has none (Off, FSR 4) the row does not apply.
fn tx_fg_mult(v: i32, o: Option<&dyn GameOptionValues>) -> String {
    if o.is_some_and(|o| matches!(o.get(FRAME_GEN_KEY), FG_OFF | FG_FSR4)) {
        "Not used".into()
    } else if v <= 1 {
        "Auto".into()
    } else {
        format!("{v}x")
    }
}
/// tx_gpu: 0 "Auto", then "&lt;n&gt;: &lt;name&gt;" counted from 0 (gpu_names()), "&lt;n&gt;: Device &lt;n&gt;" without a
/// name.
fn tx_gpu(v: i32, _: Option<&dyn GameOptionValues>) -> String {
    if v <= 0 {
        return "Auto".into();
    }
    let idx = (v - 1) as usize;
    let names = gpu_names_now();
    if idx < names.len() { format!("{idx}: {}", names[idx]) } else { format!("{idx}: Device {idx}") }
}
pub(crate) fn gpu_names_now() -> Vec<String> {
    gpu_names().map(|f| f()).unwrap_or_default()
}
/// ((Triforce) 11-20) The GPU device row's card for a value, by the name the row shows for it (gpu_names()): what
/// GameOptionsFile::save writes as gpu_device_name beside the number, so that the game finds the card the player clicked
/// whatever order the list was in (gpu/vk/gpu_choice.h pick). None for Auto or a value with no name.
pub fn gpu_name_of(v: i32) -> Option<String> {
    if v <= 0 {
        return None;
    }
    let names = gpu_names_now();
    names.get((v - 1) as usize).map(|n| n.trim().to_string()).filter(|n| !n.is_empty())
}
/// tx_mic without the game's device list: Off, Default, and a device by the name the file keeps (microphone_device),
/// "Microphone" without one.
fn tx_mic(v: i32, o: Option<&dyn GameOptionValues>) -> String {
    if v <= 0 {
        return "Off".into();
    }
    if v == 1 {
        return "Default".into();
    }
    let name = o.and_then(|o| o.raw(MIC_DEVICE_KEY)).map(|raw| mic_name(&raw)).unwrap_or_default();
    if name.is_empty() { "Microphone".into() } else { name }
}
/// The microphone_device line's name as text: the file's bytes are UTF-8 (read here as Latin-1, byte for byte).
pub(crate) fn mic_name(raw: &str) -> String {
    let bytes: Vec<u8> = raw.chars().map(|c| if (c as u32) < 256 { c as u32 as u8 } else { b'?' }).collect();
    String::from_utf8_lossy(&bytes).trim().to_string()
}

// ---- the Output resolution, the picture it gives, and the Render resolution ----

/// The Output resolution's fixed sizes by their saved value (kOutputs); 6 came after the others so that saved values keep
/// their sizes. 9 is Custom, any size (gpu/vk/output_sizes.h): the size is the picture's, the game's frame 16:9 at its
/// height, and a size that is not 16:9 is a wider or narrower picture by itself. The game's menu lists the size of every
/// connected screen by its name and saves the one chosen as Custom's size, so here such a choice is Custom with that size. 8
/// is Screen, the size of the screen the game's window opens on: what an older file has, and still read; the game's menu
/// saves it as that size.
pub const OUTPUTS: [(i32, i32); 8] =
    [(2048, 1152), (2560, 1440), (3840, 2160), (1920, 1080), (5120, 1440), (5120, 2880), (5120, 2160), (1536, 864)];
/// The handheld profile's 1536x864.
pub const HANDHELD_OUTPUT: i32 = 7;
/// Screen: the size of the screen the game's window opens on.
pub const OUTPUT_SCREEN: i32 = 8;
/// Custom: any size.
pub const OUTPUT_CUSTOM: i32 = 9;
/// The order the launcher lists them in: the fixed sizes smallest to largest, then Screen and Custom. (The menu puts the
/// screens' sizes and Custom among the fixed ones by their sizes, output_entries.)
pub const OUTPUT_ORDER: [i32; 10] = [7, 3, 0, 1, 2, 4, 6, 5, OUTPUT_SCREEN, OUTPUT_CUSTOM];
fn output_choice(v: i32) -> i32 {
    if (0..=OUTPUT_CUSTOM).contains(&v) { v } else { 0 }
}

// (gpu/vk/output_sizes.h, as plain code)
const OUTPUT_MIN_W: i32 = 640;
const OUTPUT_MIN_H: i32 = 360;
const OUTPUT_MAX_W: i32 = 7680;
const OUTPUT_MAX_H: i32 = 2880;
const OUTPUT_MAX_PIXELS: f64 = 5120.0 * 2880.0;
const OUTPUT_ROW_PIXELS: f64 = 3840.0 * 2160.0;
const SHAPE_MIN: f64 = 5.0 / 4.0;
const SHAPE_MAX: f64 = 48.0 / 9.0;
fn output_frame_width(height: i32) -> i32 {
    (height * 16 + 36) / 72 * 8
}
fn shape_is_game(shape: f64) -> bool {
    !(shape > 16.0 / 9.0 * 1.01 || shape < 16.0 / 9.0 * 0.99)
}
fn size_shaped(s: (i32, i32)) -> bool {
    s.0 > 0 && s.1 > 0 && !shape_is_game(s.0 as f64 / s.1 as f64)
}
/// ultrawide_row_ratio: the Ultrawide row's shape, 0 for the game's own 16:9 (the C#'s float values, widened).
fn ultrawide_ratio(row: i32) -> f64 {
    let r: f32 = if row <= 0 {
        0.0
    } else if row == 1 {
        1.6
    } else if row >= 4 {
        (4.0f64 / 3.0) as f32
    } else if row == 2 {
        (64.0f64 / 27.0) as f32
    } else {
        (32.0f64 / 9.0) as f32
    };
    r as f64
}
/// output_width_range: the widths, whole multiples of 8, a picture of height h can have on one side of 16:9: within 5:4 to
/// 48:9 and outside the 1% beside 16:9, within the width's ends and the pixels. lo above hi: none.
fn output_width_range(h: i32, wide: bool) -> (i32, i32) {
    let game = 16.0 / 9.0;
    let h = h as f64;
    let edge = h * game * if wide { 1.01 } else { 0.99 };
    let mut least = if wide { (edge / 8.0).floor() * 8.0 + 8.0 } else { (h * SHAPE_MIN / 8.0).ceil() * 8.0 };
    let mut most = if wide { (h * SHAPE_MAX / 8.0).floor() * 8.0 } else { (edge / 8.0).ceil() * 8.0 - 8.0 };
    let pixels = (OUTPUT_MAX_PIXELS / h / 8.0).floor() * 8.0;
    least = least.max(OUTPUT_MIN_W as f64);
    most = most.min(OUTPUT_MAX_W as f64).min(pixels);
    (least as i32, if most < 0.0 { 0 } else { most as i32 })
}
/// output_size_used: a size from outside (the screen's, Custom's) as the game takes it, None for none. Its shape first (5:4
/// to 48:9), then into the limits in that shape: 7680x4320 is 5120x2880. The width is the multiple of 8 nearest the shape's
/// among those output_width_range allows, so what comes out is taken as itself when given again.
pub fn output_size_used(w: i64, h: i64) -> Option<(i32, i32)> {
    if w <= 0 || h <= 0 {
        return None;
    }
    let shape = (w as f64 / h as f64).clamp(SHAPE_MIN, SHAPE_MAX);
    if shape_is_game(shape) {
        let gh = h.clamp(OUTPUT_MIN_H as i64, OUTPUT_MAX_H as i64) as i32;
        return Some((output_frame_width(gh), gh));
    }
    let wide = shape > 16.0 / 9.0;
    let mut fh = h as f64;
    let mut scale = 1.0;
    let fw = fh * shape;
    if fh * scale > OUTPUT_MAX_H as f64 {
        scale = OUTPUT_MAX_H as f64 / fh;
    }
    if fw * scale > OUTPUT_MAX_W as f64 {
        scale = OUTPUT_MAX_W as f64 / fw;
    }
    if fw * fh * scale * scale > OUTPUT_MAX_PIXELS {
        scale = (OUTPUT_MAX_PIXELS / (fw * fh)).sqrt();
    }
    let mut uh = if scale < 1.0 {
        (fh * scale / 8.0) as i32 * 8
    } else {
        if fh < OUTPUT_MIN_H as f64 {
            fh = OUTPUT_MIN_H as f64;
        }
        if fh * shape < OUTPUT_MIN_W as f64 {
            fh = OUTPUT_MIN_W as f64 / shape;
        }
        fh.ceil() as i32
    };
    let (mut lo, mut hi) = output_width_range(uh, wide);
    if lo > hi {
        uh = (uh - 1) / 8 * 8;
        (lo, hi) = output_width_range(uh, wide);
    }
    let width = ((uh as f64 * shape / 8.0 + 0.5) as i32 * 8).max(lo).min(hi.max(lo));
    // (Math.Clamp(x, lo, hi) with lo <= hi here; kept to lo..hi as the C# does)
    Some((if lo <= hi { ((uh as f64 * shape / 8.0 + 0.5) as i32 * 8).clamp(lo, hi) } else { width }, uh))
}
/// custom_rows_read: the Output width and Output height rows' values for the file's two numbers (0: no line): a side that
/// is not a size is its default; as written where the rows can hold them, else the size the game takes.
pub fn custom_rows_read(mut w: i64, mut h: i64) -> (i32, i32) {
    if w <= 0 {
        w = 2560;
    }
    if h <= 0 {
        h = 1440;
    }
    let held = w >= OUTPUT_MIN_W as i64 && w <= OUTPUT_MAX_W as i64 && h >= OUTPUT_MIN_H as i64 && h <= OUTPUT_MAX_H as i64;
    if held { (w as i32, h as i32) } else { output_size_used(w, h).unwrap_or((2560, 1440)) }
}
/// output_picture: the picture for the frame's height and a shape, None for the game's own 16:9 picture.
#[allow(clippy::neg_cmp_op_on_partial_ord)] // !(want > 1.0) as the C# has it: a NaN is no shape either
pub fn output_picture(frame_h: i32, want: f64, sized: bool) -> Option<(i32, i32)> {
    if !(want > 1.0) || shape_is_game(want) {
        return None;
    }
    let r = want.clamp(SHAPE_MIN, SHAPE_MAX);
    let most = if sized { OUTPUT_MAX_PIXELS } else { OUTPUT_ROW_PIXELS };
    let mut oh = frame_h;
    let mut ow = (oh as f64 * r / 8.0 + 0.5) as i32 * 8;
    if ow as f64 * oh as f64 > most {
        oh = ((most / r).sqrt() / 8.0) as i32 * 8;
        ow = (oh as f64 * r / 8.0) as i32 * 8;
    }
    Some((ow, oh))
}
/// output_res_read: output_res as a file of an older options_version holds it, with its Ultrawide row. Before 8, 5120x1440
/// (4) and 5120x2160 (6) were the game's frame: with the row on another shape than theirs, the 16:9 size of their height,
/// which gives the same picture.
pub fn output_res_read(v: i32, version: i32, ultrawide: i32) -> i32 {
    if version >= 8 {
        return v;
    }
    if v == 4 && ultrawide != 0 && ultrawide != 3 {
        return 1;
    }
    if v == 6 && ultrawide != 0 && ultrawide != 2 {
        return 2;
    }
    v
}
/// row_size: the size a choice shows, None for a Screen that is not known.
fn row_size(value: i32, o: Option<&dyn GameOptionValues>) -> Option<(i32, i32)> {
    let value = output_choice(value);
    if value < OUTPUT_SCREEN {
        return Some(OUTPUTS[value as usize]);
    }
    if value == OUTPUT_SCREEN {
        return o.and_then(|o| o.screen()).and_then(|s| output_size_used(s.0 as i64, s.1 as i64));
    }
    // (under another choice with a size kept aside, Custom is that size: choosing it takes it back, as in the menu, where
    // only the kept pair is offered then, output_entries)
    if v(o, OUTPUT_RES_KEY, 0) != OUTPUT_CUSTOM {
        if let Some(entered) = o.and_then(|o| o.entered_custom_size()) {
            return output_size_used(entered.0 as i64, entered.1 as i64);
        }
    }
    output_size_used(v(o, OUTPUT_WIDTH_KEY, 2560) as i64, v(o, OUTPUT_HEIGHT_KEY, 1440) as i64)
}
/// output_size_of: the size a choice runs at (2560x1440 for a Screen that is not known, as the game).
fn output_size_of(value: i32, o: Option<&dyn GameOptionValues>) -> (i32, i32) {
    row_size(value, o).unwrap_or(OUTPUTS[1])
}
/// output_shaped: the Output resolution chosen has a shape of its own (docked), so the Ultrawide row does not apply.
pub fn output_shaped(o: Option<&dyn GameOptionValues>) -> bool {
    o.is_some() && v(o, OUTPUT_RES_KEY, 0) != HANDHELD_OUTPUT && size_shaped(output_size_of(v(o, OUTPUT_RES_KEY, 0), o))
}
/// output_picture_of: the picture the options give, the size's own or its height in the Ultrawide row's shape.
fn picture_of(o: Option<&dyn GameOptionValues>) -> (i32, i32) {
    let value = output_choice(v(o, OUTPUT_RES_KEY, 0));
    let size = output_size_of(value, o);
    let frame_h = if value == 0 { OUTPUTS[1].1 } else { size.1 };
    let sized = size_shaped(size);
    let want = if sized { size.0 as f64 / size.1 as f64 } else { ultrawide_ratio(v(o, ULTRAWIDE_KEY, 0).clamp(0, 4)) };
    match output_picture(frame_h, want, sized) {
        None => {
            if value == 0 {
                OUTPUTS[0]
            } else {
                size
            }
        }
        Some(p) => {
            if value == 0 {
                (p.0 * 4 / 5, p.1 * 4 / 5)
            } else {
                p
            }
        }
    }
}
/// tx_output_res: a fixed size, "Screen (WxH)" with the main monitor's size where the launcher knows it (the game shows the
/// monitor's it opens on), "Custom (WxH)" with the Output width and Output height rows' size as the game takes it.
fn tx_output_res(value: i32, o: Option<&dyn GameOptionValues>) -> String {
    let value = output_choice(value);
    let size = row_size(value, o);
    if value == 7 {
        return "1536x864 (handheld)".into();
    }
    if value < OUTPUT_SCREEN {
        let s = size.unwrap_or(OUTPUTS[value as usize]);
        return format!("{}x{}", s.0, s.1);
    }
    let name = if value == OUTPUT_SCREEN { "Screen" } else { "Custom" };
    match size {
        Some(s) => format!("{name} ({}x{})", s.0, s.1),
        None => name.into(),
    }
}

// (upscaler_rows.h)
const GAME: i32 = 0;
const DLSS: i32 = 1;
const DLAA: i32 = 2;
const FSR3: i32 = 3;
const FSR4: i32 = 4;
const FSR4_AA: i32 = 5;
const FSR3_AA: i32 = 6;
// ((Triforce) 11-24: 7 is Off, no upscaler) ((Triforce) Intel XeSS and its Native AA, after Off: the game offers them with
// Intel's libxess.dll beside it. Not in UPSCALER_ORDER, as Off is not: a saved one keeps its value and its name here)
const XESS: i32 = 8;
const XESS_AA: i32 = 9;
/// The engines in the order the Upscaler row shows them (kEngines): an engine's native anti-aliasing (DLAA, FSR's Native AA)
/// is the Render resolution's Native (100%) from options_version 8, its saved value as before.
pub const UPSCALER_ORDER: [i32; 4] = [GAME, DLSS, FSR3, FSR4];
/// upscaler_rows.h engine: DLAA is DLSS's, FSR 4's and FSR 3.1's native AA their own.
pub fn engine(up: i32) -> i32 {
    match up {
        DLAA => DLSS,
        FSR4_AA => FSR4,
        FSR3_AA => FSR3,
        XESS_AA => XESS,
        _ if (GAME..=XESS).contains(&up) => up,
        _ => GAME,
    }
}
/// upscaler_rows.h native_of: an engine's native anti-aliasing (the game's own has none: itself).
pub fn native_of(engine: i32) -> i32 {
    match engine {
        DLSS => DLAA,
        FSR4 => FSR4_AA,
        FSR3 => FSR3_AA,
        XESS => XESS_AA,
        _ => engine,
    }
}
/// The Render resolution row's Native (100%) with DLSS or FSR (upscaler_rows.h kNativeStep): its value here while the
/// Upscaler is an engine's native AA (GameOptionsFile::get). Chosen, the Upscaler becomes that native AA and the saved
/// resolution stays as it is.
pub const NATIVE_STEP: i32 = -1;
const PERCENTS: [i32; 7] = [0, 100, 75, 67, 50, 58, 33];
fn percent(v: i32) -> i32 {
    if v > 0 && (v as usize) < PERCENTS.len() { PERCENTS[v as usize] } else { 0 }
}
/// An engine's native anti-aliasing: the 3D at full size.
pub fn full_scale(up: i32) -> bool {
    up == DLAA || up == FSR4_AA || up == FSR3_AA || up == XESS_AA
}
fn scales_by_mode(up: i32) -> bool {
    up == DLSS || up == FSR3 || up == FSR4 || up == XESS
}
/// upscaler_rows.h native_size: the 3D at the output's full size (an engine's native AA, or the game's own at 100%).
pub fn native_size(up: i32, resolution: i32) -> bool {
    full_scale(up) || (up == GAME && percent(resolution) == 100)
}
const GAME_STEPS: [i32; 5] = [0, 1, 2, 3, 4];
const DLSS_STEPS: [i32; 5] = [0, 3, 5, 4, 6];
const TEMPORAL_STEPS: [i32; 6] = [0, NATIVE_STEP, 3, 5, 4, 6];
/// The Render resolution values the menu steps through with this Upscaler: the game's own its shares; DLSS and FSR (and
/// their native AAs) Auto, Native (100%) and their modes (upscaler_rows.h kTemporalSteps).
pub fn resolution_steps(upscaler: i32) -> &'static [i32] {
    if scales_by_mode(engine(upscaler)) { &TEMPORAL_STEPS } else { &GAME_STEPS }
}
/// upscaler_rows.h snap: v as one of the upscaler's steps, the nearest in size (the larger on a tie); Auto stays, and with a
/// full-size upscaler v is kept for the next.
pub fn snap_resolution(upscaler: i32, v: i32) -> i32 {
    if full_scale(upscaler) || percent(v) == 0 {
        return if percent(v) == 0 { 0 } else { v };
    }
    let steps: &[i32] = if scales_by_mode(upscaler) { &DLSS_STEPS } else { &GAME_STEPS };
    let (mut best, mut best_d) = (v, 1000);
    for &s in steps {
        if s == v {
            return v;
        }
        if percent(s) == 0 {
            continue;
        }
        let d = (percent(s) - percent(v)).abs();
        if d < best_d || (d == best_d && percent(s) > percent(best)) {
            best = s;
            best_d = d;
        }
    }
    best
}
fn mode_name(v: i32) -> &'static str {
    match percent(v) {
        67 => "Quality",
        58 => "Balanced",
        50 => "Performance",
        33 => "Ultra Performance",
        _ => "",
    }
}
/// tx_resolution: by the Upscaler chosen, and the size the game draws the 3D at for a fixed share of the picture (the Output
/// resolution's own, or its height in the Ultrawide row's shape; the handheld profile's 1536x864), a twelfth of it as the
/// game takes it.
fn tx_resolution(value: i32, o: Option<&dyn GameOptionValues>) -> String {
    let up = v(o, UPSCALER_KEY, 0);
    if full_scale(up) || value == NATIVE_STEP {
        return "Native (100%)".into();
    }
    let p = percent(value);
    if p == 0 {
        return "Auto (dynamic)".into();
    }
    if scales_by_mode(up) && !mode_name(value).is_empty() {
        return format!("{} ({p}%)", mode_name(value));
    }
    let (ow, oh) = if v(o, OUTPUT_RES_KEY, 0) == HANDHELD_OUTPUT { (1536, 864) } else { picture_of(o) };
    let k = ((p as f32 / 100.0f32 * 12.0f32 + 0.5f32) as i32).clamp(1, 12);
    format!("{p}% ({}x{})", (ow * k + 11) / 12, oh * k / 12)
}
const AA_NAMES: [&str; 4] = ["Game SMAA", "Off", "FXAA", "SMAA Ultra"];
/// tx_aa: the choice, or whose anti-aliasing the picture has while DLSS or FSR draws (the row does not apply).
fn tx_aa(value: i32, o: Option<&dyn GameOptionValues>) -> String {
    let up = v(o, UPSCALER_KEY, 0);
    if up == DLSS || up == DLAA {
        return "DLSS's own".into();
    }
    if up != GAME {
        return "FSR's own".into();
    }
    or_first(&AA_NAMES, value)
}

// ---- the merged rows (merged_rows.h) ----

const HDR_RENODX: i32 = 3;
/// Frame generation's saved values (merged_rows.h): the method, the multiplier, and the methods that matter here.
pub const FG_METHOD_KEY: &str = "frame_generation_method";
/// Frame generation's multiplier's key.
pub const FG_MULT_KEY: &str = "frame_generation_multiplier";
/// The method Off.
pub const FG_OFF: i32 = 0;
/// The method Triforce (the renderer's own).
pub const FG_TRIFORCE: i32 = 1;
/// The method AMD FSR 3.1.
pub const FG_FSR3: i32 = 2;
/// The method AMD FSR (FSR 4: no multiplier).
pub const FG_FSR4: i32 = 3;
/// The method NVIDIA DLSS (2x to 4x).
pub const FG_DLSS: i32 = 4;
/// The multiplier Auto.
pub const FG_MULT_AUTO: i32 = 1;
/// The multiplier's highest.
pub const FG_MULT_MAX: i32 = 8;
/// The highest multiplier under NVIDIA DLSS.
pub const FG_DLSS_MULT_MAX: i32 = 4;
/// ((Triforce) 12-02) Is a Frame generation method offered on this PC, as the game's menu offers them (vk_menu.cpp fsr4fg
/// offered, dlssg_offered): NVIDIA DLSS with an NVIDIA card and DLSS in the build, AMD's frame generation (FSR 4) with an AMD
/// card. The saved method is always offered, so the row can show it.
pub fn fg_method_offered(method: i32, now: i32, dlssg: bool, amd: bool) -> bool {
    method == now
        || match method {
            FG_DLSS => dlssg,
            FG_FSR4 => amd,
            _ => true,
        }
}
fn part_fg_method(v: i32) -> String {
    tx_fg_method(v, None)
}
fn part_fg_mult(v: i32) -> String {
    tx_fg_mult(v, None)
}

fn part_on_off(v: i32) -> String {
    on_off(v)
}
fn part_latency(v: i32) -> String {
    pick(&LATENCY_NAMES, v)
}

/// The saved values the merged rows stand for (vk_menu.cpp's TAB_HIDDEN rows), by key: each keeps its line.
pub static PARTS: [GameOptionPart; 8] = [
    GameOptionPart { key: "hdr", lo: 0, hi: 2, default: 0, label: tx_hdr },
    GameOptionPart { key: "renodx_hdr", lo: 0, hi: 1, default: 0, label: part_on_off },
    GameOptionPart { key: FG_METHOD_KEY, lo: FG_OFF, hi: FG_DLSS, default: FG_OFF, label: part_fg_method },
    GameOptionPart { key: FG_MULT_KEY, lo: FG_MULT_AUTO, hi: FG_MULT_MAX, default: FG_MULT_AUTO, label: part_fg_mult },
    GameOptionPart { key: "frame_pacing", lo: 0, hi: 1, default: 1, label: part_on_off },
    GameOptionPart { key: "steady_frame_rate", lo: 0, hi: 2, default: 0, label: tx_steady_fps },
    GameOptionPart { key: "nvidia_reflex", lo: 0, hi: 2, default: 2, label: part_latency },
    GameOptionPart { key: "amd_anti-lag_2", lo: 0, hi: 1, default: 0, label: part_on_off },
];
/// A saved value a merged row stands for, by its key; None for any other key.
pub fn part(key: &str) -> Option<&'static GameOptionPart> {
    PARTS.iter().find(|p| p.key == key)
}

fn merge_hdr_of(p: &[i32]) -> i32 {
    if p[0] == 2 && p[1] != 0 { HDR_RENODX } else { p[0].clamp(0, 2) }
}
fn merge_hdr_split(row: i32, _: &[i32]) -> Vec<i32> {
    vec![if row >= HDR_RENODX { 2 } else { row.max(0) }, if row >= HDR_RENODX { 1 } else { 0 }]
}
/// The two frame generation rows are a part each: the row is its saved value (vk_menu.cpp's TAB_HIDDEN rows).
fn merge_alone_of(p: &[i32]) -> i32 {
    p[0]
}
fn merge_alone_split(row: i32, _: &[i32]) -> Vec<i32> {
    vec![row]
}
const MERGE_ALONE: GameOptionMerge = GameOptionMerge { of: merge_alone_of, split: merge_alone_split };
fn merge_pacing_of(p: &[i32]) -> i32 {
    if p[1] == 1 {
        2
    } else if p[1] == 2 {
        3
    } else if p[0] != 0 {
        1
    } else {
        0
    }
}
fn merge_pacing_split(row: i32, _: &[i32]) -> Vec<i32> {
    vec![if row != 0 { 1 } else { 0 }, if row == 2 { 1 } else if row == 3 { 2 } else { 0 }]
}
fn merge_latency_of(p: &[i32]) -> i32 {
    match latency_now() {
        LatencyVendor::Nvidia => p[0].clamp(0, 2),
        LatencyVendor::Amd => {
            if p[1] != 0 {
                1
            } else {
                0
            }
        }
        LatencyVendor::None => 0,
    }
}
fn merge_latency_split(row: i32, now: &[i32]) -> Vec<i32> {
    match latency_now() {
        LatencyVendor::Nvidia => vec![row.clamp(0, 2), now[1]],
        LatencyVendor::Amd => vec![now[0], if row > 0 { 1 } else { 0 }],
        LatencyVendor::None => now.to_vec(),
    }
}

// ---- the rows ----

#[allow(clippy::too_many_arguments)]
fn row(
    tab: GameOptionTab, section: &'static str, name: &'static str, lo: i32, hi: i32, step: i32, dflt: i32, kind: GameOptionKind,
    format: Format, restart: bool, exempt: bool, help: &'static str,
) -> GameOptionRow {
    let key = ini_key(name);
    let choice_list = if kind == GameOptionKind::Choice {
        if key == GPU_KEY {
            ChoiceList::Gpu
        } else {
            ChoiceList::Values(match key.as_str() {
                OUTPUT_RES_KEY => OUTPUT_ORDER.to_vec(),
                UPSCALER_KEY => UPSCALER_ORDER.to_vec(),
                RESOLUTION_KEY => GAME_STEPS.to_vec(),
                MIC_KEY => vec![0, 1],
                _ => (lo..=hi).collect(),
            })
        }
    } else {
        ChoiceList::None
    };
    GameOptionRow {
        tab, section: Some(section), name, key, lo, hi, step, dflt, kind, help, restart, preset_exempt: exempt, parts: None,
        merge: None, format, choice_list,
    }
}

/// ((Triforce) 11-24) A Controller speaker row for one kind of sound: where it plays (tx_pad_speaker). ((Triforce, 12-06) each
/// with a help of its own, on the menu's DualSense speaker & headphones page)
fn pad_sound(name: &'static str, help: &'static str) -> GameOptionRow {
    row(GameOptionTab::Audio, "Where each sound plays", name, 0, 2, 1, 0, GameOptionKind::Choice, tx_pad_speaker, false, true, help)
}

/// A merged row (merged_rows.h): a Choice row with no line of its own, a view of its parts. Low latency's choices follow the
/// card's maker (latency_vendor_of).
#[allow(clippy::too_many_arguments)]
fn merged(
    tab: GameOptionTab, section: &'static str, name: &'static str, lo: i32, hi: i32, step: i32, parts: &[&str],
    merge: GameOptionMerge, format: Format, restart: bool, exempt: bool, help: &'static str,
) -> GameOptionRow {
    let key = match name {
        "HDR" => HDR_KEY,
        "Frame generation" => FRAME_GEN_KEY,
        "Frame generation multiplier" => FRAME_GEN_MULT_KEY,
        "Frame pacing" => PACING_KEY,
        _ => LATENCY_KEY,
    };
    let choice_list = if key == LATENCY_KEY { ChoiceList::Latency } else { ChoiceList::Values((lo..=hi).collect()) };
    GameOptionRow {
        tab, section: Some(section), name, key: key.to_string(), lo, hi, step, dflt: 0, kind: GameOptionKind::Choice, help, restart,
        preset_exempt: exempt, parts: Some(parts.iter().map(|k| part(k).expect("a merged row's part")).collect()), merge: Some(merge),
        format, choice_list,
    }
}

use GameOptionKind::{Choice, Slider};
use GameOptionTab::{Audio, Controls, Display, Gameplay, Graphics, Performance, System};

static ALL: LazyLock<Vec<GameOptionRow>> = LazyLock::new(|| {
    vec![
        row(Display, "Screen", "Fullscreen", 0, 1, 1, 0, Choice, tx_onoff, false, true,
            "Fills the whole screen with the game, without the window's border. F10 or Alt+Enter switches it while you play."),
        row(Display, "Screen", "Fullscreen monitor", 0, 15, 1, 0, Choice, tx_fs_screen, false, true,
            "Which monitor Fullscreen uses when you have more than one. Automatic uses the one the window is on."),
        row(Display, "Screen", "Output resolution", 0, 9, 1, 0, Choice, tx_output_res, true, false,
            "The resolution the game outputs. Pick your screen's own for the sharpest picture. Needs a restart."),
        row(Display, "Screen", "Output width", 640, 7680, 8, 2560, Slider, tx_pixels, true, false,
            "The width of a Custom resolution, in pixels. Hold Left or Right to move faster, or type a number and press Enter. Needs a restart."),
        row(Display, "Screen", "Output height", 360, 2880, 8, 1440, Slider, tx_pixels, true, false,
            "The height of a Custom resolution, in pixels. Hold Left or Right to move faster, or type a number and press Enter. Needs a restart."),
        row(Display, "Screen", "Aspect ratio", 0, 4, 1, 0, Choice, tx_ultrawide, true, false,
            "The picture's shape. Wider shapes show more at the sides, narrower ones more above and below; a screen of another shape shows black bars. Needs a restart."),
        row(Display, "Screen", "GPU device", 0, 8, 1, 0, Choice, tx_gpu, true, true,
            "Which graphics card runs the game, on a PC with more than one. Needs a restart."),
        merged(Display, "HDR", "HDR", 0, 3, 1, &["hdr", "renodx_hdr"], GameOptionMerge { of: merge_hdr_of, split: merge_hdr_split }, tx_hdr_mode, true, true,
            "HDR for an HDR screen (turn on Use HDR in Windows' display settings first). Native is the game's own HDR; Native + RenoDX adds color controls and needs a restart."),
        row(Display, "HDR", "Paper white", 80, 400, 10, 200, Slider, tx_nits, false, true,
            "How bright white is in HDR. Around 200 nits suits a normal room; go higher in a bright one."),
        row(Display, "HDR", "Peak brightness", 400, 10000, 100, 1000, Slider, tx_nits, false, true,
            "The brightest your screen can show. Set it to your screen's peak brightness, from its specs or an HDR calibration tool."),
        row(Display, "HDR", "UI brightness", 80, 400, 10, 200, Slider, tx_nits, false, true,
            "How bright the HUD and the menus are with RenoDX, apart from the scene's Paper white."),
        row(Display, "Tone mapping", "Tonemapper", 0, 2, 1, 1, Choice, tx_rdx_tonemap, false, true,
            "How bright scenes are fitted to your screen. Vanilla is the game's own; PsychoV35 keeps colors rich in the highlights; RenoDRT keeps the game's SDR look up to your peak brightness."),
        row(Display, "Tone mapping", "Gamma correction", 0, 2, 1, 0, Choice, tx_rdx_gamma, false, true,
            "Darkens the shadows to look as on a 2.2 or 2.4 gamma screen, as the game was made to be seen. Off keeps them lighter."),
        row(Display, "Tone mapping", "Color space", 0, 2, 1, 1, Choice, tx_rdx_space, false, true,
            "The range of colors used. Vanilla is the game's own and BT.709 matches the SDR picture; DCI-P3 is more saturated."),
        row(Display, "Tone mapping", "Exposure", 0, 200, 5, 100, Slider, tx_percent, false, true,
            "The scene's overall brightness. 100% is the game's."),
        row(Display, "Tone mapping", "Middle gray", 0, 2, 1, 1, Choice, tx_rdx_midgray, false, true,
            "What sets the mid-tones' brightness: Render as drawn, Vanilla as the game's own curve, Eye adaptation following what's on screen over a few seconds."),
        row(Display, "Tone mapping", "Match tone slope", 0, 1, 1, 1, Choice, tx_onoff, false, true,
            "PsychoV35: gives the mid-tones the contrast of the game's own look. Off is softer."),
        row(Display, "Tone mapping", "Tone slope", 0, 100, 1, 50, Slider, tx_rdx_grade, false, true,
            "PsychoV35: the mid-tones' contrast. 50 leaves it unchanged."),
        row(Display, "Tone mapping", "Hue clip", 0, 100, 5, 50, Slider, tx_percent, false, true,
            "PsychoV35: how far very bright colors shift toward yellow and white, as fire does in the SDR picture. 0% keeps their color."),
        row(Display, "Tone mapping", "Highlight saturation", 0, 100, 1, 50, Slider, tx_rdx_grade, false, true,
            "RenoDRT: how colorful the brightest parts are. 50 leaves them unchanged."),
        row(Display, "Tone mapping", "Blowout", 0, 100, 1, 0, Slider, tx_rdx_grade, false, true,
            "RenoDRT: turns the brightest parts toward white. 0 keeps their color."),
        row(Display, "Tone mapping", "Flare", 0, 100, 1, 0, Slider, tx_rdx_grade, false, true,
            "RenoDRT: lifts the darkest parts a little, as stray light would. 0 keeps black fully black."),
        row(Display, "Tone mapping", "Hue correction", 0, 100, 5, 100, Slider, tx_percent, false, true,
            "RenoDRT: how well bright colors keep their original hue."),
        row(Display, "Adjustments", "Color grading", 0, 100, 5, 100, Slider, tx_percent, false, true,
            "RenoDRT: how much of the game's own color grading is kept. 0% leaves it out."),
        row(Display, "Adjustments", "Highlights", 0, 100, 5, 50, Slider, tx_rdx_grade, false, true,
            "Brightens or darkens the bright parts of the scene. 50 is neutral."),
        row(Display, "Adjustments", "Shadows", 0, 100, 5, 50, Slider, tx_rdx_grade, false, true,
            "Brightens or darkens the dark parts of the scene. 50 is neutral."),
        row(Display, "Adjustments", "Contrast", 0, 100, 5, 50, Slider, tx_rdx_grade, false, true,
            "The scene's contrast. 50 is neutral."),
        row(Display, "Adjustments", "Saturation", 0, 100, 5, 50, Slider, tx_rdx_grade, false, true,
            "How colorful the scene is. 50 is neutral."),
        row(Display, "Adjustments", "Bloom", 0, 100, 5, 50, Slider, tx_rdx_grade, false, true,
            "The glow around bright things. 50 is the game's."),
        // ((Triforce) 11-24/25) the HUD's three groups moved and sized (host/hos_wide_ui.c): Custom's rows by their own keys
        row(Display, "HUD layout", "HUD placement", 0, 1, 1, 0, Choice, tx_hud_placement, false, true,
            "Game's keeps the hearts, buttons and minimap where the game puts them; Custom lets you move and resize each one below."),
        row(Display, "Hearts and magic", "Hearts and magic across", -15, 15, 1, 0, Slider, tx_percent, false, true,
            "Moves the hearts and the magic meter left or right."),
        row(Display, "Hearts and magic", "Hearts and magic up", -15, 15, 1, 0, Slider, tx_percent, false, true,
            "Moves the hearts and the magic meter down or up."),
        row(Display, "Hearts and magic", "Hearts and magic size", 75, 125, 1, 100, Slider, tx_percent, false, true,
            "Makes the hearts and the magic meter smaller or larger."),
        row(Display, "Buttons", "Buttons across", -15, 15, 1, 0, Slider, tx_percent, false, true,
            "Moves the action and item buttons left or right."),
        row(Display, "Buttons", "Buttons up", -15, 15, 1, 0, Slider, tx_percent, false, true,
            "Moves the action and item buttons down or up."),
        row(Display, "Buttons", "Buttons size", 75, 125, 1, 100, Slider, tx_percent, false, true,
            "Makes the action and item buttons smaller or larger."),
        row(Display, "Minimap", "Minimap across", -15, 15, 1, 0, Slider, tx_percent, false, true,
            "Moves the minimap left or right."),
        row(Display, "Minimap", "Minimap up", -15, 15, 1, 0, Slider, tx_percent, false, true,
            "Moves the minimap down or up."),
        row(Display, "Minimap", "Minimap size", 75, 125, 1, 100, Slider, tx_percent, false, true,
            "Makes the minimap smaller or larger."),
        row(Display, "Interface", "HUD position", 0, 1, 1, 0, Choice, tx_wide_hud, false, true,
            "On a picture wider than 16:9: keeps the HUD in the middle, or moves it out to the screen's corners."),
        row(Display, "Interface", "Menu sides", 0, 3, 1, 1, Choice, tx_wide_menus, false, false,
            "On a picture wider than 16:9: what fills the sides of the pause, item and map menus and of loading screens."),
        row(Display, "Interface", "Text size", 0, 4, 1, 0, Choice, tx_text_size, false, true,
            "How large the text of dialogue, Navi and signs is."),
        row(Display, "Interface", "FPS counter", 0, 6, 1, 0, Choice, tx_perf, false, true,
            "Shows the frame rate in the top right corner. The higher levels add frame times, a graph and a full performance panel."),
        row(Display, "Accessibility", "Color vision correction", 0, 3, 1, 0, Choice, tx_colour_vision, false, true,
            "Recolors the picture for red-green or blue-yellow color blindness, keeping its brightness. It doesn't work with HDR Native."),
        // ((Triforce, 11-23) Evil HD, the game's first Graphics row: gpu/vk/evil_hd.h, saved as evil_hd)
        row(Graphics, "Quality", "Evil HD", 0, 1, 1, 0, Choice, tx_onoff, false, true,
            "The best picture the game can give, for a powerful PC: sharper edges and textures, ambient occlusion, and plants drawn farther away. F2 switches it; your own settings come back when it's off."),
        // ((Triforce) Auto (this PC): auto_settings.h; its state is auto_tune and auto_for, kept keys)
        row(Graphics, "Quality", "Auto (this PC)", 0, 1, 1, 0, Choice, tx_onoff, false, true,
            "Sets the upscaler, render resolution, texture detail, shadows and grass for this PC, then fine-tunes them in your first minutes of play to hold the frame rate cap. Changing one yourself turns it off."),
        row(Graphics, "Resolution", "Render resolution", 0, 6, 1, 0, Choice, tx_resolution, false, false,
            "The resolution the 3D is drawn at before it is upscaled. Lower is faster but softer. Takes effect after Apply."),
        row(Graphics, "Resolution", "Upscaler", 0, 9, 1, 0, Choice, tx_upscaler, false, false,
            "What scales the 3D up to the output resolution: the game's own, or DLSS, FSR or XeSS where your graphics card supports them. Takes effect after Apply."),
        row(Graphics, "Resolution", "DLSS model", 0, 3, 1, 0, Choice, tx_dlss_model, false, true,
            "Which model NVIDIA's DLSS uses. Transformer (K) is the most tested."),
        row(Graphics, "Resolution", "FSR 4 model", 0, 1, 1, 0, Choice, tx_fsr4_model, false, true,
            "Which model AMD's FSR 4 uses. Lite is faster on a weaker card."),
        row(Graphics, "Resolution", "Sharpness", 0, 100, 10, 0, Slider, tx_percent, false, false,
            "Sharpens the picture after upscaling. 0 is off; too much shows halos around edges."),
        row(Graphics, "Resolution", "Upscale before bloom", 0, 1, 1, 0, Choice, tx_onoff, false, true,
            "Upscales the scene before the game's glow and lighting, which are then drawn at full resolution. Evil HD's ambient occlusion and light shafts are off with it. Takes effect after Apply."),
        row(Graphics, "Detail", "Anti-aliasing", 0, 3, 1, 0, Choice, tx_aa, false, true,
            "Smooths the jagged edges of the 3D: the game's own SMAA, FXAA or SMAA Ultra, or None for the sharpest picture."),
        row(Graphics, "Detail", "Texture filtering", 0, 4, 1, 0, Choice, tx_aniso, false, false,
            "Keeps the ground and walls sharp as they slope away from the camera. 16x is the sharpest, at a small cost."),
        row(Graphics, "Detail", "Texture detail", 0, 3, 1, 0, Choice, tx_tex_detail, true, false,
            "How much texture detail is kept in video memory. Automatic picks by your graphics card. Needs a restart."),
        row(Graphics, "Detail", "Shadow resolution", 0, 2, 1, 0, Choice, tx_shadow_res, false, false,
            "Sharper sun shadows on thin things like fences, chains and leaves, for more video memory."),
        row(Graphics, "Detail", "Grass distance", 0, 3, 1, 0, Choice, tx_grass_distance, false, false,
            "How far away the short grass and moss are drawn. Farther takes a little more graphics card time."),
        row(Graphics, "Detail", "Foliage", 0, 2, 1, 0, Choice, tx_foliage, true, false,
            "The grass, bushes, ferns, moss and small stones. Reduced thins them and Off leaves them out, for a slower PC. Needs a restart."),
        row(Graphics, "Detail", "Rain", 0, 1, 1, 0, Choice, tx_rain, true, false,
            "Rain and wet ground in rainy weather. Off is lighter on a slower PC. Needs a restart."),
        // ((Triforce, N64 Classic) the row; its Remembered page's rows (n64_rem_*) are kept keys, set in the game)
        row(Graphics, "Looks", "N64 Classic", 0, 2, 1, 0, Choice, tx_n64, false, true,
            "Makes the game look like the 1998 cartridge on an old TV. F7 switches it on and off."),
        // ((Triforce) 11-24) the ReShade presets (reshade/fx_builtin.h); the User preset file is the game's to list
        row(Graphics, "Looks", "ReShade preset", 0, 26, 1, 0, Choice, tx_reshade, false, true,
            "Adds a ReShade filter over the picture: a built-in look, or your own preset. Off runs nothing."),
        row(Graphics, "Advanced", "Mesh shaders", 0, 1, 1, 0, Choice, tx_mesh, true, false,
            "Leave it on Auto. If walls glow or the game crashes on an AMD graphics card, try Compute fallback. Needs a restart."),
        row(Performance, "Frame rate", "Frame rate cap", -3, 7, 1, 0, Choice, tx_fps_cap, false, true,
            "The highest frame rate the game runs at. 60 is safest; above it a few cutscenes and bosses can act oddly."),
        row(Performance, "Frame rate", "VSync", 0, 2, 1, 1, Choice, tx_vsync, false, true,
            "Shows each frame at your screen's refresh, so the picture doesn't tear. Off has slightly less delay but can tear."),
        merged(Performance, "Frame rate", "Frame pacing", 0, 3, 1, &["frame_pacing", "steady_frame_rate"], GameOptionMerge { of: merge_pacing_of, split: merge_pacing_split }, tx_pacing, false, false,
            "Spaces frames evenly for smoother motion. Steady also holds a frame rate your PC can keep up where you are."),
        merged(Performance, "Frame rate", "Low latency", 0, 2, 1, &["nvidia_reflex", "amd_anti-lag_2"], GameOptionMerge { of: merge_latency_of, split: merge_latency_split }, tx_latency, false, false,
            "Lowers input delay: NVIDIA Reflex on an NVIDIA card, AMD Anti-Lag 2 on an AMD card."),
        merged(Performance, "Frame generation", "Frame generation", FG_OFF, FG_DLSS, 1, &[FG_METHOD_KEY], MERGE_ALONE, tx_fg_method, true, true,
            "Adds generated frames between the game's for smoother motion, with a little more input delay. Fast motion can show artifacts."),
        merged(Performance, "Frame generation", "Frame generation multiplier", FG_MULT_AUTO, FG_MULT_MAX, 1, &[FG_MULT_KEY], MERGE_ALONE, tx_fg_mult, true, true,
            "How many frames are generated for each of the game's. Auto fits your screen's refresh rate; a higher fixed number wastes frames."),
        row(Audio, "Volume", "Master volume", 0, 100, 5, 100, Slider, tx_volume, false, true,
            "The game's overall volume."),
        row(Audio, "Volume", "Menu sounds", 0, 100, 5, 80, Slider, tx_menu_sounds, false, true,
            "How loud these menus' own sounds are."),
        row(Audio, "Volume", "Mute in background", 0, 1, 1, 0, Choice, tx_onoff, false, true,
            "Silences the game while another window is in front."),
        row(Audio, "Output", "Audio output", 0, 3, 1, 0, Choice, tx_audio_output, true, true,
            "The speaker setup the game mixes its sound for. Needs a restart, except between Stereo and Mono."),
        row(Audio, "Microphone", "Microphone", 0, 18, 1, 1, Choice, tx_mic, false, true,
            "Which microphone the ocarina listens to when the game's own microphone option is on, so you can hum or play an instrument."),
        row(Audio, "Microphone", "Microphone gain", 25, 400, 25, 100, Slider, tx_percent, false, true,
            "Boosts the microphone. Raise it if your notes aren't heard."),
        // ((Triforce) 11-24) a DualSense's own speaker and headphones (host/pad_speaker.c)
        row(Audio, "Speaker & headphones", "Speaker volume", 0, 200, 10, 100, Slider, tx_percent, false, true,
            "How loud the controller's speaker plays. A short tone plays on it when you change this."),
        row(Audio, "Speaker & headphones", "Controller sync", -100, 150, 10, 0, Slider, tx_pad_sync, false, true,
            "Lines up sounds that play on both the controller and the TV. Controller late: go below 0. TV late: go above 0."),
        row(Audio, "Speaker & headphones", "Headphones on the controller", 0, 2, 1, 0, Choice, tx_pad_headphones, false, true,
            "What plays in headphones plugged into the controller."),
        row(Audio, "Speaker & headphones", "Headphone volume", 0, 100, 10, 80, Slider, tx_percent, false, true,
            "How loud headphones in the controller's jack play."),
        pad_sound("Navi's voice",
            "Navi's calls: \"Hey!\", \"Listen!\" and \"Watch out!\""),
        pad_sound("Navi's flight sounds",
            "Navi's wings and the little sounds she makes as she flies."),
        pad_sound("Z-targeting",
            "The sounds of locking on to a target and letting go."),
        pad_sound("Ocarina",
            "The ocarina's notes and songs."),
        pad_sound("Pick-ups",
            "Rupees, hearts, keys, magic jars and Gold Skulltula tokens."),
        pad_sound("Items",
            "Items in use: bombs, the boomerang, the slingshot, the bow and the like."),
        pad_sound("Fairies",
            "The sounds of fairies."),
        pad_sound("Interface sounds",
            "Menu, cursor and message sounds."),
        pad_sound("Stone of Agony",
            "The Stone of Agony's signal near a hidden secret."),
        pad_sound("Low health alarm",
            "The beeping when Link's hearts run low."),
        pad_sound("Fishing",
            "The reel, the lure, and a fish biting or hooked."),
        pad_sound("Bottles",
            "Using a bottle: catching a bug, a fish or a Poe, or drinking a potion."),
        row(Controls, "Controls", "Button prompts", 0, 6, 1, 0, Choice, tx_prompts, true, true,
            "The button icons in the game's text and menus: a controller's, or the keyboard and mouse's. Needs a restart."),
        row(Controls, "Buttons", "Sprint button", 0, 2, 1, 0, Choice, tx_sprint, false, true,
            "Sprint without rolling first, with the left stick's click or with B while moving. With the game's Swap Jump Controls B jumps, so use the stick."),
        row(Controls, "Buttons", "Sprint mode", 0, 1, 1, 0, Choice, tx_sprint_mode, false, true,
            "Toggle: press to start sprinting, press again or stop to end it. Hold: sprint while the button is held."),
        row(Controls, "Hold to toggle", "Toggle ZL", 0, 1, 1, 0, Choice, tx_onoff, false, true,
            "One press of ZL holds it down, the next lets go. Opening a menu or pressing Plus or Minus lets go too."),
        row(Controls, "Hold to toggle", "Toggle ZR", 0, 1, 1, 0, Choice, tx_onoff, false, true,
            "One press of ZR holds it down, the next lets go. Opening a menu or pressing Plus or Minus lets go too."),
        row(Controls, "Hold to toggle", "Toggle L", 0, 1, 1, 0, Choice, tx_onoff, false, true,
            "One press of L holds it down, the next lets go. Opening a menu or pressing Plus or Minus lets go too."),
        row(Controls, "Hold to toggle", "Toggle R", 0, 1, 1, 0, Choice, tx_onoff, false, true,
            "One press of R holds it down, the next lets go. Opening a menu or pressing Plus or Minus lets go too."),
        row(Controls, "Hold to toggle", "Toggle A", 0, 1, 1, 0, Choice, tx_onoff, false, true,
            "One press of A holds it down, the next lets go. Opening a menu or pressing Plus or Minus lets go too."),
        row(Controls, "Hold to toggle", "Toggle B", 0, 1, 1, 0, Choice, tx_onoff, false, true,
            "One press of B holds it down, the next lets go. Opening a menu or pressing Plus or Minus lets go too."),
        row(Controls, "Hold to toggle", "Toggle X", 0, 1, 1, 0, Choice, tx_onoff, false, true,
            "One press of X holds it down, the next lets go. Opening a menu or pressing Plus or Minus lets go too."),
        row(Controls, "Hold to toggle", "Toggle Y", 0, 1, 1, 0, Choice, tx_onoff, false, true,
            "One press of Y holds it down, the next lets go. Opening a menu or pressing Plus or Minus lets go too."),
        row(Controls, "Hold to toggle", "Toggle LS", 0, 1, 1, 0, Choice, tx_onoff, false, true,
            "One press of the left stick's click holds it down, the next lets go. Opening a menu or pressing Plus or Minus lets go too."),
        row(Controls, "Hold to toggle", "Toggle RS", 0, 1, 1, 0, Choice, tx_onoff, false, true,
            "One press of the right stick's click holds it down, the next lets go. Opening a menu or pressing Plus or Minus lets go too."),
        // ((Triforce) the radial menus and the Assignable D-Pad (gpu/vk/radial_menu.cpp, host/radial_menu_game.c): vk_menu.cpp's
        // two rows in the Buttons group, off by default
        row(Controls, "Buttons", "Radial menus", 0, 1, 1, 0, Choice, tx_onoff, false, true,
            "Hold R while playing for a wheel of your items, or L for your swords, tunics and shields. The game waits while it's open: point the right stick and let go of the button to use or wear it. ZL and ZR switch bombs and bombchus, or arrows."),
        row(Controls, "Buttons", "Assignable D-Pad", 0, 2, 1, 0, Choice, tx_radial_dpad, false, true,
            "Put your own items and gear on the D-pad: press a direction on the pause menu's Items or Equipment page, or with a wheel open. 3-Slot + Navi keeps Up for Navi; Off is the game's own D-pad."),
        row(Controls, "Sticks & camera", "Left stick dead zone", -1, 50, 1, -1, Slider, tx_own_dead_zone, false, true,
            "How far the left stick moves before the game reacts. Lower suits a precise stick; raise it if the stick drifts."),
        row(Controls, "Sticks & camera", "Right stick dead zone", -1, 50, 1, -1, Slider, tx_own_dead_zone, false, true,
            "How far the right stick moves before the game reacts. Lower suits a precise stick; raise it if the stick drifts."),
        row(Controls, "Sticks & camera", "Camera speed", 25, 300, 5, 100, Slider, tx_sens, true, true,
            "How fast the right stick turns the camera. Needs a restart."),
        row(Controls, "Sticks & camera", "Invert camera X", 0, 1, 1, 0, Choice, tx_onoff, false, true,
            "Swaps left and right for the right stick's camera."),
        row(Controls, "Sticks & camera", "Invert camera Y", 0, 1, 1, 0, Choice, tx_onoff, false, true,
            "Swaps up and down for the right stick's camera."),
        row(Controls, "Sticks & camera", "Camera centering", 0, 1, 1, 1, Choice, tx_onoff, false, true,
            "Lets the camera swing behind Link as he moves. Off leaves it where you put it, which suits a mouse."),
        // ((Triforce, 12-05) the game's row since 12-04 (vk_menu.cpp tx_camera_follow), missing here: the launcher showed no way to set it)
        row(Controls, "Sticks & camera", "Camera follows again", 0, 4, 1, 0, Choice, tx_camera_follow, false, true,
            "After you turn the camera with the right stick, when it goes back to following Link. Off waits for R3 or ZL, as the game does."),
        row(Controls, "Mouse & keyboard", "Mouse camera", 0, 2, 1, 0, Choice, tx_mousecam, false, true,
            "How the mouse turns the camera."),
        row(Controls, "Mouse & keyboard", "Mouse sensitivity", 10, 500, 10, 100, Slider, tx_sens, false, true,
            "How far the camera turns when you move the mouse. The - and = keys change it while you play too."),
        row(Controls, "Mouse & keyboard", "Invert mouse vertical", 0, 1, 1, 0, Choice, tx_onoff, false, true,
            "Swaps up and down for the mouse."),
        row(Controls, "Mouse & keyboard", "Invert mouse horizontal", 0, 1, 1, 0, Choice, tx_onoff, false, true,
            "Swaps left and right for the mouse."),
        row(Controls, "Mouse & keyboard", "Mouse turns items", 0, 1, 1, 1, Choice, tx_onoff, false, true,
            "While L or R shows the row of items, moving the captured mouse left or right turns it, one item at a time. Needs Mouse camera on Native or As the stick."),
        row(Controls, "Mouse & keyboard", "Walk key", 0, 4, 1, 0, Choice, tx_walk_key, false, true,
            "A key to hold so the movement keys make Link walk instead of run. While it's chosen, that key does nothing else."),
        row(Controls, "Mouse & keyboard", "Walk scale", 20, 90, 1, 51, Slider, tx_sens, false, true,
            "How fast Link walks while the Walk key is held."),
        row(Controls, "Mouse & keyboard", "Menu shortcut", 0, 4, 1, 0, Choice, tx_menu_shortcut, false, true,
            "Which keys open these options from anywhere. F1 always does; Esc or a PlayStation controller's touchpad can too."),
        row(Controls, "Vibration", "Rumble strength", 0, 300, 25, 100, Slider, tx_rumble, false, true,
            "How strongly the controller vibrates. Off turns vibration off."),
        // ((Triforce) 11-24) the Insert menu's Vibration and DualSense HD Haptics (host/vibration.h, host/rumble_renhdrum.c)
        row(Controls, "Vibration", "Vibration", 0, 2, 1, 0, Choice, tx_vibration, false, true,
            "How the controller vibrates: Auto uses the best your controller can do, Basic only its motors, Off none. The line below says what your last-used controller plays."),
        row(Controls, "Vibration", "Vibration curve", 20, 150, 5, 100, Slider, tx_sens, false, true,
            "Shapes the vibration: lower makes light rumbles easier to feel, higher quiets them. 1.00 is the game's; a Switch controller's HD rumble is not changed."),
        row(Controls, "Vibration", "Trigger vibration", 0, 1, 1, 0, Choice, tx_onoff, false, true,
            "Lets the motors in the triggers of Xbox One and Series controllers vibrate too."),
        row(Controls, "Vibration", "DualSense HD Haptics", 0, 1, 1, 1, Choice, tx_onoff, false, true,
            "With RenHDrum, a DualSense also taps its speaker and pushes back on L2 and R2 for heavy hits. Off: its fine haptics alone."),
        row(Controls, "Motion", "Motion controls", 0, 1, 1, 1, Choice, tx_gyro, false, true,
            "Aim and look by tilting the controller where the game uses motion, as on the Switch."),
        row(Controls, "Motion", "Motion sensitivity X", 10, 600, 10, 100, Slider, tx_percent, false, true,
            "How far the aim moves left and right as you turn the controller. 100% is the console's."),
        row(Controls, "Motion", "Motion sensitivity Y", 10, 300, 10, 100, Slider, tx_percent, false, true,
            "How far the aim moves up and down as you tilt the controller. 100% is the console's."),
        row(Controls, "Motion", "Invert motion X", 0, 1, 1, 0, Choice, tx_onoff, false, true,
            "Swaps left and right for motion aiming."),
        row(Controls, "Motion", "Invert motion Y", 0, 1, 1, 0, Choice, tx_onoff, false, true,
            "Swaps up and down for motion aiming."),
        row(Controls, "Motion", "Motion deadzone", 0, 2, 1, 1, Choice, tx_deadzone, false, true,
            "How small a movement is ignored. Standard is the console's; High steadies a jittery controller, Low keeps the smallest moves."),
        row(Controls, "Motion", "Controller in background", 0, 1, 1, 0, Choice, tx_onoff, false, false,
            "Lets the controller keep playing while another window is in front."),
        row(Gameplay, "Game", "Game speed", 0, 1, 1, 1, Choice, tx_speed, false, false,
            "When your PC can't hold 60 fps: Per frame slows the game down with it, like the console; Real time keeps it at full speed."),
        row(Gameplay, "Game", "Text speed", 0, 3, 1, 0, Choice, tx_text_speed, false, false,
            "How fast dialogue and messages appear."),
        row(Gameplay, "Game", "Field of view", 50, 150, 5, 100, Slider, tx_fov, false, true,
            "How wide the camera's view is while you play, the same on any screen shape. Cutscenes keep their own."),
        row(Gameplay, "Game", "Damage taken", 0, 3, 1, 1, Choice, tx_damage_taken, false, true,
            "How much of Link's hearts each hit takes. Healing is unchanged."),
        row(Gameplay, "Game", "Autosave", 0, 1, 1, 1, Choice, tx_onoff, false, true,
            "Saves for you as you go from one area to another. Saving from the pause menu always works."),
        row(Gameplay, "Game", "Skip title screen", 0, 1, 1, 0, Choice, tx_onoff, false, true,
            "Starts straight into your newest save, unless you press a button first. From the next start."),
        row(Gameplay, "Game", "Skip opening", 0, 1, 1, 0, Choice, tx_onoff, false, true,
            "A new game starts without the opening movie and Navi waking Link. Later cutscenes play as usual."),
        // ((Triforce) 11-23) the Achievements group (host/achievements.c): the Gameplay tab's since 12-06, the System tab's before
        row(Gameplay, "Achievements", "Achievements", 0, 1, 1, 1, Choice, tx_onoff, false, true,
            "Earn achievements as you play. Off stops new ones; the ones you've earned are kept."),
        row(Gameplay, "Achievements", "Achievement notices", 0, 1, 1, 1, Choice, tx_onoff, false, true,
            "Shows a notice and plays a sound when you earn one. Off: they're still earned."),
        row(Gameplay, "amiibo", "Unlimited amiibo uses", 0, 1, 1, 0, Choice, tx_onoff, false, true,
            "Lets a figure give its reward every time instead of once a day. Pick it again in Scan amiibo for each scan."),
        row(System, "Language", "Menu language", 0, 14, 1, 1, Choice, tx_menu_lang, false, true,
            "The language of this menu."),
        row(System, "Online", "Discord status", 0, 1, 1, 1, Choice, tx_onoff, false, true,
            "Shows \"Playing Triforce\" and your play time in your Discord status while Discord runs on this PC."),
    ]
});

static BY_KEY: LazyLock<HashMap<&'static str, usize>> =
    LazyLock::new(|| all().iter().enumerate().map(|(i, r)| (r.key.as_str(), i)).collect());
static BY_NAME: LazyLock<HashMap<&'static str, usize>> = LazyLock::new(|| all().iter().enumerate().map(|(i, r)| (r.name, i)).collect());

/// Every row, in the menu's order (as vk_menu.cpp's table has them since 12-06: Display, its Color & tone and HUD layout pages'
/// rows after their rows; Graphics, Performance, Audio with its DualSense page's rows, Controls with Button prompts, the Hold to
/// toggle page and the Motion page in their places, Gameplay, System).
pub fn all() -> &'static [GameOptionRow] {
    &ALL
}

/// The row's place in all() (keys are unique).
pub(crate) fn index_of(key: &str) -> Option<usize> {
    BY_KEY.get(key).copied()
}

/// The row of a key (a triforce_options.ini key, exact as the game compares them, or a merged row's own '@' key), None for
/// any other key. A merged row's parts' keys are no row's: part() has them.
pub fn by_key(key: &str) -> Option<&'static GameOptionRow> {
    index_of(key).map(|i| &all()[i])
}
/// The row of a key; KeyNotFound for a key no row has.
pub fn get(key: &str) -> Result<&'static GameOptionRow, KeyNotFound> {
    by_key(key).ok_or_else(|| KeyNotFound(key.to_string()))
}
/// The row by its name as the menu shows it.
pub fn by_name(name: &str) -> Option<&'static GameOptionRow> {
    BY_NAME.get(name).map(|&i| &all()[i])
}
/// A tab's rows, in order.
pub fn rows_of(tab: GameOptionTab) -> Vec<&'static GameOptionRow> {
    all().iter().filter(|r| r.tab == tab).collect()
}
/// A tab's sections that have rows here, in order.
pub fn sections(tab: GameOptionTab) -> Vec<&'static str> {
    let mut o: Vec<&'static str> = Vec::new();
    for s in rows_of(tab).into_iter().filter_map(|r| r.section) {
        if !o.contains(&s) {
            o.push(s);
        }
    }
    o
}
/// A key the launcher reads and writes as a value of its own line: a row's (not a merged row's), or a merged row's part.
pub fn is_value_key(key: &str) -> bool {
    by_key(key).is_some_and(|r| !r.is_merged()) || part(key).is_some()
}
/// The row a file key belongs to: its own row, or the merged row a part is of (None for any other key).
pub fn row_of_line(key: &str) -> Option<&'static GameOptionRow> {
    match by_key(key) {
        Some(r) if !r.is_merged() => Some(r),
        _ => all().iter().find(|m| m.parts.as_ref().is_some_and(|p| p.iter().any(|p| p.key == key))),
    }
}

// ---- the keys of the file that are not rows here ----

/// The file's keys the launcher knowingly leaves as they are (GameOptionsFile keeps their lines, in order), and why. Besides
/// these: every pad_* and key_* line (KEPT_PREFIXES).
pub static KEPT_KEYS: &[(&str, &str)] = &[
    (VERSION_KEY, "the file's format: the rules the game reads an older file by (GameOptionsFile.Save writes 8 when it brings an older file up to date)"),
    (MIC_DEVICE_KEY, "the Microphone row's device, by its name: the game's to choose from the devices it lists"),
    (GPU_NAME_KEY, "the GPU device row's card by its name (11-20): Save writes it with the row; the game finds the card by it first"),
    (CUSTOM_SIZE_KEY, "the Custom size entered before a screen's size was chosen in the game's Output resolution row: the game's to keep; GameOptionsFile empties it when it writes another Custom size, and takes it back into the rows when the Output resolution is changed"),
    ("fullscreen_screen_name", "the Fullscreen screen row's screen by its name and size (11-24): the game finds the screen by it first, so a choice of the row here holds where the file has no such line"),
    ("layout_preset", "the Controls page's Layout preset: choosing one in the game rebinds the pad_ lines, which a changed value alone would not do"),
    ("debug_tools", "the Debug tab (not ported)"),
    ("descriptor_reuse", "the Debug tab's Developer rows (not ported)"),
    ("fast_pipeline_link", "the Debug tab's Developer rows (not ported)"),
    ("sampler_cache", "the Debug tab's Developer rows (not ported)"),
    ("lazy_write-back", "the Debug tab's Developer rows (not ported)"),
    ("replay_helper_threads", "the Debug tab's Developer rows (not ported)"),
    ("tail_early", "the Debug tab's Start next frame early (not ported)"),
    ("opaque_textures_as_bc1", "the Debug tab's Developer rows (not ported)"),
    ("robust_buffers", "the Debug tab's Developer rows from options_version 8, the Graphics tab's before (not ported)"),
    ("quality_preset", "a row gone in options_version 8 (merged_rows.h kDropped: its memory limits are the card's own): the game reads nothing from it and drops the line at its next save"),
    ("upscaling", "the Window scaling filter, gone in options_version 8 (the sizes choose the filter: upscaler_rows.h auto_filter): dropped at the game's next save"),
    ("reflex_frame_limit", "a row gone in options_version 8 (off, its old default): dropped at the game's next save"),
    ("handheld_profile", "a row gone in options_version 8: a file before 8 with it on gets the Output resolution's 1536x864 (handheld) once (GameOptionsFile), then the game drops the line"),
    ("stick_dead_zone", "a row gone in options_version 8: a file before 8 gets its share in each stick's own dead zone that had none (GameOptionsFile), then the game drops the line"),
    ("frame_generation", "Frame generation's old key (PR 3: frame_generation_method and frame_generation_multiplier): read to convert a file that has neither new key (GameOptionsFile), left as it is; the game drops it at its next save"),
    ("frame_generation_by", "Frame generation by's old key: read to convert, like frame_generation; left as it is"),
    ("dlss_frame_generation", "the old NVIDIA DLSS frame generation key: read to convert, like frame_generation; left as it is"),
    ("menu_size", "the old Menu size row, gone from the menu (the game's menus have one size): the game keeps the line and reads nothing from it"),
    ("dynamic_resolution", "the Render resolution's old key: read once by the game where the file has no resolution line"),
    ("debug_tab", "an old line (Alt+G's Debug tab): the game drops it at its next save"),
    ("rivatuner_limit", "an old test builds' line: the game drops it at its next save"),
    ("discord_app_id", "the Discord status's application, for a test application (host/discord_rpc.c): no row"),
    ("discord_text", "the Discord status's text, the player's template (host/discord_activity.c): no row"),
    ("discord_image", "the Discord status's picture, an art asset's key or an https:// link (host/discord_activity.c): no row"),
    ("discord_image_text", "the Discord status's picture's hover text, a template (host/discord_activity.c): no row"),
    // ((Triforce) 11-24/25: the game's own state and its pages' rows, set in the game)
    ("auto_tune", "Auto (this PC)'s tuning state (auto_settings.h): the game's own"),
    ("auto_for", "the hardware Auto (this PC) chose for (auto_settings.h): the game's own"),
    ("n64_classic_last", "the preset F7 turns N64 Classic on to (n64_rules.h Toggle): the game's own"),
    ("n64_rem_fps", "N64 Classic's Remembered page (n64_rules.h kSpec): set in the game"),
    ("n64_rem_lines", "N64 Classic's Remembered page (n64_rules.h kSpec): set in the game"),
    ("n64_rem_colour", "N64 Classic's Remembered page (n64_rules.h kSpec): set in the game"),
    ("n64_rem_dither", "N64 Classic's Remembered page (n64_rules.h kSpec): set in the game"),
    ("n64_rem_blur", "N64 Classic's Remembered page (n64_rules.h kSpec): set in the game"),
    ("n64_rem_tv", "N64 Classic's Remembered page (n64_rules.h kSpec): set in the game"),
    ("n64_rem_scanlines", "N64 Classic's Remembered page (n64_rules.h kSpec): set in the game"),
    ("n64_rem_mask", "N64 Classic's Remembered page (n64_rules.h kSpec): set in the game"),
    ("n64_rem_mask_strength", "N64 Classic's Remembered page (n64_rules.h kSpec): set in the game"),
    ("n64_rem_bleed", "N64 Classic's Remembered page (n64_rules.h kSpec): set in the game"),
    ("n64_rem_glow", "N64 Classic's Remembered page (n64_rules.h kSpec): set in the game"),
    ("n64_rem_curvature", "N64 Classic's Remembered page (n64_rules.h kSpec): set in the game"),
    ("n64_rem_saturation", "N64 Classic's Remembered page (n64_rules.h kSpec): set in the game"),
    ("use_global_multipliers", "the Simulated turf page's (sim_turf_settings.h; its own file now): an older build's line"),
    ("fade_start_multiplier", "the Simulated turf page's (sim_turf_settings.h; its own file now): an older build's line"),
    ("turf_density_multiplier", "the Simulated turf page's (sim_turf_settings.h; its own file now): an older build's line"),
    ("minimum_blades_multiplier", "the Simulated turf page's (sim_turf_settings.h; its own file now): an older build's line"),
    ("far_power_multiplier", "the Simulated turf page's (sim_turf_settings.h; its own file now): an older build's line"),
    ("fade_start", "the Simulated turf page's (sim_turf_settings.h; its own file now): an older build's line"),
    ("turf_density", "the Simulated turf page's (sim_turf_settings.h; its own file now): an older build's line"),
    ("minimum_blades", "the Simulated turf page's (sim_turf_settings.h; its own file now): an older build's line"),
    ("far_power", "the Simulated turf page's (sim_turf_settings.h; its own file now): an older build's line"),
    ("user_preset_file", "the ReShade User preset file row: the game's list of the files in its reshade folder (reshade/selected.txt)"),
    ("compile_shaders", "the Debug tab's Developer rows (not ported)"),
    ("threaded_rendering", "the Debug tab's Developer rows (not ported)"),
];
/// Why a key is a kept one (KEPT_KEYS), None for a key that is not.
pub fn kept_key(key: &str) -> Option<&'static str> {
    KEPT_KEYS.iter().find(|(k, _)| *k == key).map(|(_, why)| *why)
}
/// The binding lines of the Controls page's grid: pad_&lt;button&gt;=&lt;input&gt; and key_&lt;button&gt;=&lt;key&gt;,&lt;key&gt;.
pub const KEPT_PREFIXES: [&str; 2] = ["pad_", "key_"];
/// A key that is not a value here but is known (KEPT_KEYS, KEPT_PREFIXES): kept in the file as it is.
pub fn is_kept(key: &str) -> bool {
    kept_key(key).is_some() || KEPT_PREFIXES.iter().any(|p| key.starts_with(p))
}

/// merged_rows.h kSharedZone: the old shared Stick dead zone's shares in percent, by its saved value (-1 XInput's own, each
/// stick's Default), for a file before options_version 8.
pub const SHARED_ZONE: [i32; 6] = [-1, 5, 10, 15, 20, 30];
