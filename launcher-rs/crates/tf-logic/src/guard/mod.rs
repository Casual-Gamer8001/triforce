//! What keeps a run of the launcher from damaging an install (`launcher/Logic/Guard`, old setup/Guard.cs). Nothing here needs
//! a window.

pub mod download;
pub mod instance;
pub mod partial;
pub mod report;
pub mod save_lock;
pub mod space;

pub use download::{DownloadProgress, Downloader, HttpRequestError};
pub use instance::{handover, InstanceLock};
pub use partial::Partial;
pub use space::{CutOff, NoRelease, NoRoom, NotStarted};
