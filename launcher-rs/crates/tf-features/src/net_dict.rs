// A map that lists its keys as .NET's Dictionary&lt;TKey, TValue&gt; enumerates them: in the order they were added, a key added after
// a removal taking the last freed place (its free list), so a file the C# wrote from one keeps its keys' order here.

/// .NET's Dictionary, by its enumeration order.
#[derive(Clone, Debug, Default)]
pub struct NetDict<V> {
    entries: Vec<Option<(String, V)>>,
    free: Vec<usize>,
}

impl<V: PartialEq> PartialEq for NetDict<V> {
    fn eq(&self, other: &Self) -> bool {
        self.len() == other.len() && self.iter().all(|(k, v)| other.get(k) == Some(v))
    }
}

impl<V> NetDict<V> {
    /// An empty map.
    pub fn new() -> Self {
        Self { entries: Vec::new(), free: Vec::new() }
    }

    fn slot(&self, key: &str) -> Option<usize> {
        self.entries.iter().position(|e| e.as_ref().is_some_and(|(k, _)| k == key))
    }

    /// The value of a key.
    pub fn get(&self, key: &str) -> Option<&V> {
        self.slot(key).and_then(|i| self.entries[i].as_ref()).map(|(_, v)| v)
    }

    /// The value of a key, to change.
    pub fn get_mut(&mut self, key: &str) -> Option<&mut V> {
        let i = self.slot(key)?;
        self.entries[i].as_mut().map(|(_, v)| v)
    }

    /// Has it the key?
    pub fn contains_key(&self, key: &str) -> bool {
        self.slot(key).is_some()
    }

    /// d[key] = value: a key there keeps its place, a new one takes the last freed place or goes at the end.
    pub fn insert(&mut self, key: impl Into<String>, value: V) {
        let key = key.into();
        if let Some(i) = self.slot(&key) {
            self.entries[i] = Some((key, value));
        } else if let Some(i) = self.free.pop() {
            self.entries[i] = Some((key, value));
        } else {
            self.entries.push(Some((key, value)));
        }
    }

    /// The value of a key, added (with f's value) when it is not there.
    pub fn entry_or_insert_with(&mut self, key: &str, f: impl FnOnce() -> V) -> &mut V {
        if !self.contains_key(key) {
            self.insert(key, f());
        }
        self.get_mut(key).expect("just added")
    }

    /// Remove(key): its place freed; true when it was there.
    pub fn remove(&mut self, key: &str) -> bool {
        match self.slot(key) {
            Some(i) => {
                self.entries[i] = None;
                self.free.push(i);
                true
            }
            None => false,
        }
    }

    /// Clear().
    pub fn clear(&mut self) {
        self.entries.clear();
        self.free.clear();
    }

    /// Count.
    pub fn len(&self) -> usize {
        self.entries.iter().filter(|e| e.is_some()).count()
    }

    /// No keys.
    pub fn is_empty(&self) -> bool {
        self.len() == 0
    }

    /// The keys and values in the dictionary's order.
    pub fn iter(&self) -> impl Iterator<Item = (&str, &V)> {
        self.entries.iter().filter_map(|e| e.as_ref().map(|(k, v)| (k.as_str(), v)))
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn freed_places_are_taken_again() {
        let mut d = NetDict::new();
        d.insert("a", 1);
        d.insert("b", 2);
        d.insert("c", 3);
        d.remove("a");
        d.insert("d", 4);
        d.insert("b", 5);
        assert_eq!(d.iter().map(|(k, v)| format!("{k}{v}")).collect::<Vec<_>>(), ["d4", "b5", "c3"]);
    }
}
