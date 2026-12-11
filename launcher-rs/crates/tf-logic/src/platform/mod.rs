//! What differs between Windows and Linux, behind one face (`launcher/Logic/Platform`).

pub mod i_platform;
pub mod linux_platform;
pub mod platform_base;
pub mod settings;
#[cfg(windows)]
pub mod windows_platform;
