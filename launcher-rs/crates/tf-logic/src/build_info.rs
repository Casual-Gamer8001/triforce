//! Ports `launcher/Logic/BuildInfo.cs`: what this launcher is and where Triforce lives on the internet. VERSION comes from
//! the TRIFORCE_VERSION variable at compile time (the release tag exactly, "v0.5.2"), "dev" for a local build.

/// The release tag this launcher is, or "dev" (TRIFORCE_VERSION when it was compiled).
pub const VERSION: &str = match option_env!("TRIFORCE_VERSION") {
    Some(v) if !v.is_empty() => v,
    _ => "dev",
};

/// A local build: never replaces itself from a release (old Setup.cs SetupNewer: Program.Version != "dev").
pub fn is_dev() -> bool {
    VERSION == "dev"
}

// (11-13: Triforce's own home. Releases are published in triforce/downloads on its Forgejo; the list is asked on the main
// domain, which passes /api/v1 on, so the address outlives whatever answers behind it. Forgejo's list has GitHub's
// names (tag_name, assets[].name / browser_download_url / size) and takes limit= where GitHub took per_page=.
// Up to v0.3.5 this was api.github.com/repos/ruckus7382sfgsgdf/CBeta0.2: those builds ask there and nowhere else)
/// Triforce's own home.
pub const HOME: &str = "https://triforceproject.com";
/// The newest release, as Forgejo lists it.
pub const RELEASE_API: &str = "https://triforceproject.com/api/v1/repos/triforce/downloads/releases?limit=1";
/// The Forgejo downloads repository (Linux: releases/download/<tag>/triforce-linux.txt).
pub const DOWNLOADS: &str = "https://git.triforceproject.com/triforce/downloads";

/// The app itself. Every install, shortcut, Apps-list entry and every built game's triforce_version.txt builder= line names
/// this file: it must keep this name (research/02 2.8 point 7).
pub const SETUP_ASSET: &str = "TriforceSetup.exe";
/// The tools in one zip (older Setups and a first install).
pub const TOOLS_ASSET: &str = "Triforce-Tools.zip";
// ((Triforce, 11-18) the tools in two parts (setup/pack_tools.ps1): the base, which does not change from one release to the
// next (the compiler, Python, the libraries: 95 % of the zip), and the code, with the base's list (Tools.BaseList). An update
// fetches the code and keeps the base it has: 12 MB instead of 284. Triforce-Tools.zip stays for older Setups and a first install)
/// The tools' code part.
pub const TOOLS_CODE_ASSET: &str = "Triforce-Tools-code.zip";
/// The tools' base part.
pub const TOOLS_BASE_ASSET: &str = "Triforce-Tools-base.zip";
/// The Linux parts list (builder/linux/linux_update.py LIST_NAME).
pub const LINUX_LIST_ASSET: &str = "triforce-linux.txt";
/// The app's name.
pub const APP_NAME: &str = "Triforce";
/// ((Triforce, 11-25) Evil HD's texture pack: its manifest.json and parts, in an R2 bucket of their own, apart from the
/// release's files (TexturePack; TRIFORCE_TEXPACK_URL goes over it for a test).
pub const TEXTURE_PACK_BASE: &str = "https://hd.triforceproject.com";

/// The User-Agent every request to the release server carries (old Shell.cs Http).
pub fn user_agent() -> String {
    format!("TriforceSetup/{VERSION}")
}

#[cfg(test)]
mod tests {
    #[test]
    fn release_api_is_home_based() {
        assert_eq!(super::RELEASE_API, format!("{}/api/v1/repos/triforce/downloads/releases?limit=1", super::HOME));
        assert!(super::user_agent().starts_with("TriforceSetup/"));
    }
}
