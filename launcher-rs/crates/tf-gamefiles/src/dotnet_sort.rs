//! .NET's `Array.Sort` / `List<T>.Sort` (the introspective sort of `ArraySortHelper`), step for step. It is not stable:
//! where the C# sorts items with equal keys (AstcEncode's quick scores, NupSource's titles), the order they come out in
//! decides what is written, so the same sort is used here. (Not a C# file: .NET's runtime, ported.)

use std::cmp::Ordering;

/// Sorts `keys` as .NET's `IntrospectiveSort` with a comparison does (for a key/item pair sorted by key, the pair's
/// comparison is the key's).
pub(crate) fn sort_by<T, F: FnMut(&T, &T) -> Ordering>(keys: &mut [T], mut cmp: F) {
    if keys.len() > 1 {
        let depth = 2 * ((keys.len() as u32).ilog2() as i32 + 1);
        intro_sort(keys, depth, &mut cmp);
    }
}

const INTROSORT_SIZE_THRESHOLD: usize = 16;

fn intro_sort<T, F: FnMut(&T, &T) -> Ordering>(keys: &mut [T], mut depth_limit: i32, cmp: &mut F) {
    let mut partition_size = keys.len();
    while partition_size > 1 {
        if partition_size <= INTROSORT_SIZE_THRESHOLD {
            if partition_size == 2 {
                swap_if_greater(keys, cmp, 0, 1);
                return;
            }
            if partition_size == 3 {
                swap_if_greater(keys, cmp, 0, 1);
                swap_if_greater(keys, cmp, 0, 2);
                swap_if_greater(keys, cmp, 1, 2);
                return;
            }
            insertion_sort(&mut keys[..partition_size], cmp);
            return;
        }
        if depth_limit == 0 {
            heap_sort(&mut keys[..partition_size], cmp);
            return;
        }
        depth_limit -= 1;
        let p = pick_pivot_and_partition(&mut keys[..partition_size], cmp);
        intro_sort(&mut keys[p + 1..partition_size], depth_limit, cmp);
        partition_size = p;
    }
}

fn swap_if_greater<T, F: FnMut(&T, &T) -> Ordering>(keys: &mut [T], cmp: &mut F, i: usize, j: usize) {
    if cmp(&keys[i], &keys[j]) == Ordering::Greater {
        keys.swap(i, j);
    }
}

fn pick_pivot_and_partition<T, F: FnMut(&T, &T) -> Ordering>(keys: &mut [T], cmp: &mut F) -> usize {
    let hi = keys.len() - 1;
    let middle = hi >> 1;
    swap_if_greater(keys, cmp, 0, middle);
    swap_if_greater(keys, cmp, 0, hi);
    swap_if_greater(keys, cmp, middle, hi);
    // (the pivot is kept at hi - 1 while the rest is partitioned around it)
    keys.swap(middle, hi - 1);
    let pivot = hi - 1;
    let (mut left, mut right) = (0usize, hi - 1);
    while left < right {
        loop {
            left += 1;
            if cmp(&keys[left], &keys[pivot]) != Ordering::Less {
                break;
            }
        }
        loop {
            right -= 1;
            if cmp(&keys[pivot], &keys[right]) != Ordering::Less {
                break;
            }
        }
        if left >= right {
            break;
        }
        keys.swap(left, right);
    }
    if left != hi - 1 {
        keys.swap(left, hi - 1);
    }
    left
}

fn heap_sort<T, F: FnMut(&T, &T) -> Ordering>(keys: &mut [T], cmp: &mut F) {
    let n = keys.len();
    let mut i = n >> 1;
    while i >= 1 {
        down_heap(keys, i, n, cmp);
        i -= 1;
    }
    let mut i = n;
    while i > 1 {
        keys.swap(0, i - 1);
        down_heap(keys, 1, i - 1, cmp);
        i -= 1;
    }
}

/// (.NET moves the element down holding it aside; swapping it down step by step leaves the same order)
fn down_heap<T, F: FnMut(&T, &T) -> Ordering>(keys: &mut [T], mut i: usize, n: usize, cmp: &mut F) {
    while i <= n >> 1 {
        let mut child = 2 * i;
        if child < n && cmp(&keys[child - 1], &keys[child]) == Ordering::Less {
            child += 1;
        }
        if cmp(&keys[i - 1], &keys[child - 1]) != Ordering::Less {
            break;
        }
        keys.swap(i - 1, child - 1);
        i = child;
    }
}

fn insertion_sort<T, F: FnMut(&T, &T) -> Ordering>(keys: &mut [T], cmp: &mut F) {
    for i in 0..keys.len().saturating_sub(1) {
        let mut j = i as isize;
        // (the element at i + 1 moves left past every larger one)
        while j >= 0 && cmp(&keys[j as usize + 1], &keys[j as usize]) == Ordering::Less {
            keys.swap(j as usize, j as usize + 1);
            j -= 1;
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn sorts_like_a_sort() {
        let mut seed = 12345u32;
        for n in [0usize, 1, 2, 3, 5, 16, 17, 40, 300, 5000] {
            let mut v: Vec<(i64, i32)> = (0..n as i32)
                .map(|i| {
                    seed = seed.wrapping_mul(1103515245).wrapping_add(12345);
                    (((seed >> 16) % 50) as i64, i)
                })
                .collect();
            sort_by(&mut v, |a, b| a.0.cmp(&b.0));
            assert!(v.windows(2).all(|w| w[0].0 <= w[1].0), "sorted at {n}");
            let mut items: Vec<i32> = v.iter().map(|p| p.1).collect();
            items.sort();
            assert_eq!(items, (0..n as i32).collect::<Vec<_>>(), "a permutation at {n}");
        }
    }

    #[test]
    fn insertion_sort_is_stable_for_small_runs() {
        // (16 or fewer items: .NET's insertion sort keeps equal keys in order)
        let mut v: Vec<(i64, i32)> = vec![(3, 0), (1, 1), (3, 2), (1, 3), (2, 4), (3, 5), (0, 6)];
        sort_by(&mut v, |a, b| a.0.cmp(&b.0));
        assert_eq!(v, vec![(0, 6), (1, 1), (1, 3), (2, 4), (3, 0), (3, 2), (3, 5)]);
    }
}
