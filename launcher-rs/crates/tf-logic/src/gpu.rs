//! Ports `launcher/Logic/Gpu.cs`: the graphics cards of this PC (read only): for NVIDIA DLSS (offered on NVIDIA cards only,
//! DESIGN 6) and the shader step's honest time (DESIGN 6 Build: "About 13 min on an RTX 4070"; "1 to 2 hours on an RX 6800
//! XT").

use std::fmt;
use std::path::Path;

use anyhow::Result;

use crate::game::Game;
use crate::paths;
use crate::triforce_context::TriforceContext;

/// A graphics card's maker.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
pub enum GpuVendor {
    /// NVIDIA.
    Nvidia,
    /// AMD.
    Amd,
    /// Intel.
    Intel,
    /// Anyone else.
    Other,
}

impl fmt::Display for GpuVendor {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.write_str(match self {
            GpuVendor::Nvidia => "Nvidia",
            GpuVendor::Amd => "Amd",
            GpuVendor::Intel => "Intel",
            GpuVendor::Other => "Other",
        })
    }
}

/// A graphics card: its maker and its name.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct GpuInfo {
    /// Its maker.
    pub vendor: GpuVendor,
    /// Its name.
    pub name: String,
}

/// Gpus: the display adapters of this PC.
pub mod gpus {
    use super::*;

    fn vendor_of(text: &str, id: Option<u32>) -> GpuVendor {
        let has = |s: &str| paths::contains_ignore_case(text, s);
        if id == Some(0x10DE) || has("NVIDIA") {
            return GpuVendor::Nvidia;
        }
        if id == Some(0x1002) || has("AMD") || has("Radeon") || has("Advanced Micro Devices") {
            return GpuVendor::Amd;
        }
        if id == Some(0x8086) || has("Intel") {
            return GpuVendor::Intel;
        }
        GpuVendor::Other
    }

    /// The display adapters: Windows from the display class's driver keys (HKLM, read only), Linux from /sys/class/drm.
    pub fn list() -> Vec<GpuInfo> {
        #[cfg(windows)]
        {
            windows()
        }
        #[cfg(not(windows))]
        {
            linux()
        }
    }

    #[cfg(windows)]
    fn windows() -> Vec<GpuInfo> {
        use crate::platform::settings::reg;
        let class = r"SYSTEM\CurrentControlSet\Control\Class\{4d36e968-e325-11ce-bfc1-08002be10318}";
        let mut found: Vec<GpuInfo> = Vec::new();
        for sub in reg::subkeys(reg::Root::LocalMachine, class) {
            if sub.chars().count() != 4 || !sub.chars().all(|c| c.is_ascii_digit()) {
                continue;
            }
            let key = format!("{class}\\{sub}");
            let Some(name) = reg::read_string(reg::Root::LocalMachine, &key, "DriverDesc") else { continue };
            if name.trim().is_empty() {
                continue;
            }
            let provider = reg::read_string(reg::Root::LocalMachine, &key, "ProviderName").unwrap_or_default();
            let v = vendor_of(&format!("{name} {provider}"), None);
            if v == GpuVendor::Other && (paths::contains_ignore_case(&name, "Basic") || paths::contains_ignore_case(&name, "Remote")) {
                continue;
            }
            if found.iter().all(|g| g.name != name) {
                found.push(GpuInfo { vendor: v, name });
            }
        }
        found
    }

    #[cfg_attr(windows, allow(dead_code))]
    fn linux() -> Vec<GpuInfo> {
        let mut found: Vec<GpuInfo> = Vec::new();
        let Ok(dirs) = std::fs::read_dir("/sys/class/drm") else { return found };
        let mut cards: Vec<_> = dirs.flatten().map(|d| d.path()).filter(|p| paths::file_name(p).starts_with("card")).collect();
        cards.sort();
        for card in cards {
            if paths::file_name(&card).contains('-') {
                continue; // (card0-DP-1: a connector)
            }
            let Ok(vendor) = std::fs::read_to_string(card.join("device").join("vendor")) else { continue };
            let device = std::fs::read_to_string(card.join("device").join("device")).map(|d| d.trim().to_string()).unwrap_or_default();
            let Ok(id) = u32::from_str_radix(&vendor.trim().replace("0x", ""), 16) else { continue };
            let v = vendor_of("", Some(id));
            found.push(GpuInfo { vendor: v, name: format!("{v} {device}") });
        }
        if found.iter().all(|g| g.vendor != GpuVendor::Nvidia) && Path::new("/proc/driver/nvidia/version").is_file() {
            found.push(GpuInfo { vendor: GpuVendor::Nvidia, name: "NVIDIA".into() });
        }
        found
    }

    /// The card that most likely runs the game: an NVIDIA or AMD one before an integrated Intel one.
    pub fn main() -> Option<GpuInfo> {
        let all = list();
        all.iter()
            .find(|g| g.vendor == GpuVendor::Nvidia)
            .or_else(|| all.iter().find(|g| g.vendor == GpuVendor::Amd))
            .or_else(|| all.first())
            .cloned()
    }

    /// Is NVIDIA DLSS worth offering here: an NVIDIA card.
    pub fn has_nvidia() -> bool {
        list().iter().any(|g| g.vendor == GpuVendor::Nvidia)
    }
}

/// NVIDIA DLSS in the game that is built: NVIDIA's files come under NVIDIA's own licences, so the choice holds only once they
/// are accepted (old Shell.cs:246-260, 1017-1029; hookshot_builder.py DLSS_LICENSE). Kept as Dlss=1: an update builds with it
/// again; an update of a folder built with DLSS keeps it whatever the setting says.
pub struct Dlss {
    ctx: TriforceContext,
}

/// The licence's button.
pub const ACCEPT_LABEL: &str = "I accept";

impl Dlss {
    /// DLSS of a context.
    pub fn new(ctx: &TriforceContext) -> Self {
        Self { ctx: ctx.clone() }
    }

    /// Show the DLSS row at all (an NVIDIA card).
    pub fn available(&self) -> bool {
        gpus::has_nvidia()
    }

    /// Is it chosen?
    pub fn chosen(&self) -> bool {
        self.ctx.settings().dlss()
    }

    /// The licence question, in the old words (11-15: the tick brings DLSS frame generation too: NVIDIA's Streamline (MIT) and
    /// nvngx_dlssg.dll, under the NVIDIA RTX SDKs License as DLSS itself).
    pub fn license_text(&self) -> String {
        if self.ctx.is_windows() {
            "NVIDIA DLSS and DLSS frame generation are NVIDIA's, under NVIDIA's own licenses (github.com/NVIDIA/DLSS, LICENSE.txt; \
             github.com/NVIDIA-RTX/Streamline, license.txt). Their files are downloaded to this PC; a game folder built with them \
             must not be shared. Do you accept NVIDIA's licenses?"
                .to_string()
        } else {
            "NVIDIA DLSS is NVIDIA's, not Triforce's. With it ticked, the build downloads NVIDIA's DLSS SDK (release v310.9.16) from \
             github.com/NVIDIA/DLSS, under NVIDIA's own license, the NVIDIA RTX SDKs license:\n\n\
             https://github.com/NVIDIA/DLSS/blob/9981c6350dc58c0ce21f024fd65e31e851c31689/LICENSE.txt\n\n\
             Its files stay on this PC (in the builder's ngx-sdk folder, and libnvidia-ngx-dlss.so in the game folder's ngx folder). \
             Triforce never includes or shares them: never share a game folder built with them.\n\n\
             Do you accept NVIDIA's license?"
                .to_string()
        }
    }

    /// "I accept": DLSS on, kept.
    pub fn accept(&self) -> Result<()> {
        self.ctx.settings().set_dlss(true)
    }

    /// The box un-ticked.
    pub fn turn_off(&self) -> Result<()> {
        self.ctx.settings().set_dlss(false)
    }

    /// Does a build use DLSS: the setting, or (an update) a folder built with it, which then stores the choice again
    /// (#bug-tracker 11-18 "Update & merge removes NVIDIA DLSS").
    pub fn for_build(&self, update_folder: Option<&Path>) -> bool {
        if self.ctx.settings().dlss() {
            return true;
        }
        if let Some(f) = update_folder {
            if Game::new(&self.ctx).has_dlss(f) {
                let _ = self.ctx.settings().set_dlss(true);
                self.ctx.log().write("update: the folder was built with NVIDIA DLSS: updated with it");
                return true;
            }
        }
        false
    }
}

#[cfg(test)]
mod tests {
    #[test]
    fn license_words() {
        let root = std::env::temp_dir().join(format!("tf-gpu-{}", std::process::id()));
        let mut env = crate::platform::platform_base::EnvOverrides::new();
        env.insert("TRIFORCE_TEST_ROOT".into(), Some(root.to_string_lossy().into_owned()));
        let ctx = crate::TriforceContext::create(Some(env), Some(&root.join("TriforceSetup.exe")));
        let d = super::Dlss::new(&ctx);
        assert!(d.license_text().contains("NVIDIA"));
        assert!(!d.chosen());
        let _ = super::gpus::main();
    }
}
