//! Ports `launcher/Logic/Platform/PlatformBase.cs`: what both platforms share: the environment (with a test's own values
//! first), TRIFORCE_TEST_ROOT, notifications.

use std::collections::HashMap;
use std::path::{Path, PathBuf};
use std::sync::{Arc, Mutex};

use crate::paths;
use crate::platform::i_platform::{LauncherNotification, NotificationHandler, Platform};

/// A test's own environment: a name with Some(value) is that value, with None is unset, and a name not in it is the process's.
pub type EnvOverrides = HashMap<String, Option<String>>;

/// What both platforms share.
pub struct PlatformBase {
    env: Option<EnvOverrides>,
    test_root: Option<PathBuf>,
    handlers: Mutex<Vec<NotificationHandler>>,
}

impl PlatformBase {
    /// The environment as given (None: the process's own), and TRIFORCE_TEST_ROOT from it, as a full path.
    pub fn new(env: Option<EnvOverrides>) -> Self {
        let mut b = Self { env, test_root: None, handlers: Mutex::new(Vec::new()) };
        // (old Setup.cs Install.TestRoot: TRIFORCE_TEST_ROOT=<folder> keeps a whole install inside that folder)
        b.test_root = match b.env("TRIFORCE_TEST_ROOT") {
            Some(t) if !t.is_empty() => Some(paths::full_path_or_same(Path::new(&t))),
            _ => None,
        };
        b
    }

    /// TRIFORCE_TEST_ROOT, as a full path, or None.
    pub fn test_root(&self) -> Option<&Path> {
        self.test_root.as_deref()
    }

    /// An environment variable: a test's own value first, else the process's.
    pub fn env(&self, name: &str) -> Option<String> {
        if let Some(e) = &self.env {
            if let Some(v) = e.get(name) {
                return v.clone();
            }
        }
        std::env::var_os(name).map(|v| v.to_string_lossy().into_owned())
    }

    /// NotificationRequested += handler.
    pub fn add_notification_handler(&self, handler: NotificationHandler) {
        if let Ok(mut h) = self.handlers.lock() {
            h.push(handler);
        }
    }

    /// NotificationRequested?.Invoke(...).
    pub fn notify(&self, title: &str, text: &str) {
        let list: Vec<NotificationHandler> = self.handlers.lock().map(|h| h.clone()).unwrap_or_default();
        let n = LauncherNotification { title: title.to_string(), text: text.to_string() };
        for h in list {
            h(&n);
        }
    }
}

/// The platform this program runs on (PlatformBase.Create).
pub fn create(env: Option<EnvOverrides>) -> Arc<dyn Platform> {
    #[cfg(windows)]
    {
        Arc::new(crate::platform::windows_platform::WindowsPlatform::new(env))
    }
    #[cfg(not(windows))]
    {
        Arc::new(crate::platform::linux_platform::LinuxPlatform::new(env))
    }
}
