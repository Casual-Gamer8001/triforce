//! `Parallel.For` as the C# uses it here: rows of a texture handed out to every core, each thread with its own working
//! memory. (Not a C# file: the helper the ports of Astc, AstcEncode, TextureRecolor and GameMedia share.)

use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::Mutex;

/// The threads to use: one per core.
pub(crate) fn threads() -> usize {
    std::thread::available_parallelism().map(|n| n.get()).unwrap_or(1)
}

/// `f(state, index, chunk)` for every `chunk`-long piece of `data` (the last may be shorter), on all cores; `init` makes
/// each thread's state. Pieces are handed out one at a time, so a slow row does not hold up the rest. The first error stops
/// the others from starting new pieces and is returned.
pub(crate) fn for_each_chunk<T, S, I, F>(data: &mut [T], chunk: usize, init: I, f: F) -> anyhow::Result<()>
where
    T: Send,
    I: Fn() -> S + Sync,
    F: Fn(&mut S, usize, &mut [T]) -> anyhow::Result<()> + Sync,
{
    if data.is_empty() || chunk == 0 {
        return Ok(());
    }
    let count = data.len().div_ceil(chunk);
    let workers = threads().min(count);
    if workers <= 1 {
        let mut state = init();
        for (i, c) in data.chunks_mut(chunk).enumerate() {
            f(&mut state, i, c)?;
        }
        return Ok(());
    }
    let queue = Mutex::new(data.chunks_mut(chunk).enumerate());
    let failed = AtomicBool::new(false);
    let first: Mutex<Option<anyhow::Error>> = Mutex::new(None);
    std::thread::scope(|scope| {
        for _ in 0..workers {
            scope.spawn(|| {
                let mut state = init();
                loop {
                    if failed.load(Ordering::Relaxed) {
                        return;
                    }
                    let next = queue.lock().unwrap_or_else(|p| p.into_inner()).next();
                    let Some((i, c)) = next else { return };
                    if let Err(e) = f(&mut state, i, c) {
                        failed.store(true, Ordering::Relaxed);
                        first.lock().unwrap_or_else(|p| p.into_inner()).get_or_insert(e);
                        return;
                    }
                }
            });
        }
    });
    match first.into_inner().unwrap_or_else(|p| p.into_inner()) {
        Some(e) => Err(e),
        None => Ok(()),
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn every_chunk_once() {
        let mut v = vec![0u32; 1001];
        for_each_chunk(&mut v, 10, || 0usize, |seen, i, c| {
            *seen += 1;
            for x in c.iter_mut() {
                *x += i as u32 + 1;
            }
            Ok(())
        })
        .unwrap();
        for (k, x) in v.iter().enumerate() {
            assert_eq!(*x, (k / 10) as u32 + 1);
        }
        let e = for_each_chunk(&mut v, 10, || (), |_, i, _| if i == 50 { anyhow::bail!("stop") } else { Ok(()) });
        assert_eq!(e.unwrap_err().to_string(), "stop");
    }
}
