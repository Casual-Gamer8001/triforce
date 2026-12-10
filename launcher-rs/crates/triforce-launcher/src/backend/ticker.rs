//! A repeating timer on a thread of its own (C#: System.Threading.Timer as the Backend used it): `f` after `first`, then
//! every `every`, until the ticker is dropped or stopped.
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Condvar, Mutex};
use std::time::Duration;

pub struct Ticker {
    stop: Arc<(Mutex<bool>, Condvar)>,
    stopped: Arc<AtomicBool>,
}

impl Ticker {
    pub fn start(first: Duration, every: Duration, mut f: impl FnMut() + Send + 'static) -> Ticker {
        let stop = Arc::new((Mutex::new(false), Condvar::new()));
        let stopped = Arc::new(AtomicBool::new(false));
        let (s, st) = (stop.clone(), stopped.clone());
        std::thread::spawn(move || {
            let mut wait = first;
            loop {
                let (lock, cv) = &*s;
                let guard = lock.lock().unwrap_or_else(|e| e.into_inner());
                let (guard, _) = cv.wait_timeout_while(guard, wait, |stop| !*stop).unwrap_or_else(|e| e.into_inner());
                if *guard {
                    return;
                }
                drop(guard);
                if st.load(Ordering::SeqCst) {
                    return;
                }
                f();
                wait = every;
            }
        });
        Ticker { stop, stopped }
    }

    /// No more ticks (one already running finishes).
    pub fn stop(&self) {
        self.stopped.store(true, Ordering::SeqCst);
        let (lock, cv) = &*self.stop;
        *lock.lock().unwrap_or_else(|e| e.into_inner()) = true;
        cv.notify_all();
    }
}

impl Drop for Ticker {
    fn drop(&mut self) {
        self.stop();
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::sync::atomic::AtomicUsize;

    #[test]
    fn ticks_until_dropped() {
        let n = Arc::new(AtomicUsize::new(0));
        let n2 = n.clone();
        let t = Ticker::start(Duration::from_millis(10), Duration::from_millis(10), move || {
            n2.fetch_add(1, Ordering::SeqCst);
        });
        std::thread::sleep(Duration::from_millis(120));
        drop(t);
        let seen = n.load(Ordering::SeqCst);
        assert!(seen >= 3, "{seen}");
        std::thread::sleep(Duration::from_millis(60));
        assert!(n.load(Ordering::SeqCst) <= seen + 1);
    }
}
