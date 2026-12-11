//! Cancellation, as the C#'s CancellationToken was used: a shared flag that a Stop button sets, and the work polls; what must
//! happen at once when it is set (kill the build's process tree) is registered as a callback.

use std::fmt;
use std::sync::atomic::{AtomicBool, AtomicU64, Ordering};
use std::sync::{Arc, Mutex};
use std::time::{Duration, Instant};

type Callback = Box<dyn FnOnce() + Send>;

#[derive(Default)]
struct Inner {
    flag: AtomicBool,
    next: AtomicU64,
    callbacks: Mutex<Vec<(u64, Callback)>>,
}

/// A cancellation flag shared by the one who stops and the work that is stopped (clone it: the clones are the same flag).
#[derive(Clone, Default)]
pub struct Cancel(Arc<Inner>);

/// The error of work that was stopped (OperationCanceledException): `anyhow::Error::downcast_ref::<Cancelled>()` tells it
/// apart from a failure.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Cancelled;

impl fmt::Display for Cancelled {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.write_str("The operation was canceled.")
    }
}

impl std::error::Error for Cancelled {}

/// A callback registered with [`Cancel::register`]: dropping it unregisters the callback (the C#'s `using (token.Register(..))`).
pub struct Registration {
    cancel: Cancel,
    id: u64,
}

impl Drop for Registration {
    fn drop(&mut self) {
        if let Ok(mut list) = self.cancel.0.callbacks.lock() {
            list.retain(|(id, _)| *id != self.id);
        }
    }
}

impl Cancel {
    /// A flag not set yet.
    pub fn new() -> Self {
        Self::default()
    }

    /// A flag that is never set (CancellationToken.None).
    pub fn none() -> Self {
        Self::default()
    }

    /// Sets the flag and runs the registered callbacks (on this thread, once each).
    pub fn cancel(&self) {
        self.0.flag.store(true, Ordering::SeqCst);
        let list: Vec<(u64, Callback)> = match self.0.callbacks.lock() {
            Ok(mut l) => l.drain(..).collect(),
            Err(_) => Vec::new(),
        };
        for (_, f) in list {
            f();
        }
    }

    /// Has it been set?
    pub fn is_cancelled(&self) -> bool {
        self.0.flag.load(Ordering::SeqCst)
    }

    /// `ThrowIfCancellationRequested`: Err([`Cancelled`]) once it is set.
    pub fn check(&self) -> anyhow::Result<()> {
        if self.is_cancelled() {
            Err(Cancelled.into())
        } else {
            Ok(())
        }
    }

    /// Runs `f` when the flag is set (at once when it is set already), unless the registration has been dropped by then.
    pub fn register(&self, f: impl FnOnce() + Send + 'static) -> Registration {
        let id = self.0.next.fetch_add(1, Ordering::SeqCst);
        if self.is_cancelled() {
            f();
        } else if let Ok(mut l) = self.0.callbacks.lock() {
            l.push((id, Box::new(f)));
        }
        Registration { cancel: self.clone(), id }
    }

    /// Waits up to `d`, waking early when the flag is set; true when it was set (Task.Delay with a token).
    pub fn sleep(&self, d: Duration) -> bool {
        let until = Instant::now() + d;
        while Instant::now() < until {
            if self.is_cancelled() {
                return true;
            }
            std::thread::sleep(Duration::from_millis(20).min(until.saturating_duration_since(Instant::now())));
        }
        self.is_cancelled()
    }
}

/// Is this error a cancellation (anywhere in its chain)?
pub fn is_cancelled(e: &anyhow::Error) -> bool {
    e.chain().any(|c| c.downcast_ref::<Cancelled>().is_some())
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::sync::atomic::AtomicUsize;

    #[test]
    fn callbacks_once_and_unregistered() {
        let c = Cancel::new();
        let n = Arc::new(AtomicUsize::new(0));
        let n1 = n.clone();
        let _r = c.register(move || {
            n1.fetch_add(1, Ordering::SeqCst);
        });
        let n2 = n.clone();
        drop(c.register(move || {
            n2.fetch_add(10, Ordering::SeqCst);
        }));
        c.cancel();
        c.cancel();
        assert_eq!(n.load(Ordering::SeqCst), 1);
        assert!(c.check().is_err());
        assert!(is_cancelled(&c.check().unwrap_err()));
    }
}
