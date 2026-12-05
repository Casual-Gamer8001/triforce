"""BFRES (Switch) _DIC: the Patricia trie nodes for a list of keys, ported from BfresLibrary's ResDictUpdate (MIT).
nodes(keys) -> [(reference, left, right, key)] with the root first (key '')."""
def _data(name):
    return int.from_bytes(name.encode('utf-8'), 'big') if name else 0
def _bit(n, b): return (n >> b) & 1 if b >= 0 else 0
def _bitlen(n): return max(1, n.bit_length())
def _first1(n):
    for i in range(_bitlen(n)):
        if (n >> i) & 1: return i
    raise ValueError('no set bit')
def _mismatch(a, b):
    for i in range(max(_bitlen(a), _bitlen(b))):
        if ((a >> i) & 1) != ((b >> i) & 1): return i
    return -1
class _Node:
    def __init__(self, data, idx, parent):
        self.data, self.idx, self.parent = data, idx, parent
        self.child = [self, self]
class _Tree:
    def __init__(self):
        self.root = _Node(0, -1, None); self.root.parent = self.root
        self.entries = {}; self.order = []
        self._add(0, self.root)
    def _add(self, data, node):
        if data not in self.entries: self.order.append(data)
        self.entries[data] = node
    def _search(self, data, prev):
        if self.root.child[0] is self.root: return self.root
        node = self.root.child[0]; p = node
        while True:
            p = node
            node = node.child[_bit(data, node.idx)]
            if node.idx <= p.idx: break
        return p if prev else node
    def insert(self, name):
        data = _data(name)
        cur = self._search(data, True)
        bi = _mismatch(cur.data, data)
        while bi < cur.parent.idx: cur = cur.parent
        if bi < cur.idx:
            n = _Node(data, bi, cur.parent)
            n.child[_bit(data, bi) ^ 1] = cur
            cur.parent.child[_bit(data, cur.parent.idx)] = n
            cur.parent = n
            self._add(data, n)
        elif bi > cur.idx:
            n = _Node(data, bi, cur)
            n.child[_bit(data, bi) ^ 1] = cur if _bit(cur.data, bi) == (_bit(data, bi) ^ 1) else self.root
            cur.child[_bit(data, cur.idx)] = n
            self._add(data, n)
        else:
            nb = _first1(data)
            if cur.child[_bit(data, bi)] is not self.root: nb = _mismatch(cur.child[_bit(data, bi)].data, data)
            n = _Node(data, nb, cur)
            n.child[_bit(data, nb) ^ 1] = cur.child[_bit(data, bi)]
            cur.child[_bit(data, bi)] = n
            self._add(data, n)
def nodes(keys):
    t = _Tree()
    for k in keys: t.insert(k)
    index = {d: i for i, d in enumerate(t.order)}
    out = []
    for d in t.order:
        n = t.entries[d]
        ref = 0xffffffff if n.idx < 0 else ((n.idx // 8) << 3) | (n.idx - 8 * (n.idx // 8))
        key = n.data.to_bytes((n.data.bit_length() + 7) // 8, 'big').decode('utf-8') if n.data else ''
        out.append((ref, index[n.child[0].data], index[n.child[1].data], key))
    return out
