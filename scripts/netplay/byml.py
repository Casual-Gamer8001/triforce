"""BYML v7 (little-endian), read and written with every value's type kept: dictionaries, arrays, strings, bools, ints
(Int), unsigned ints (UInt), floats (F32, their bits kept exactly). Equal containers are written once, as the game's own
tables are, and the key and string tables are sorted by their bytes."""
import struct


class Int(int):
    pass


class UInt(int):
    pass


class F32:
    __slots__ = ("bits",)

    def __init__(self, bits):
        self.bits = bits & 0xFFFFFFFF

    @classmethod
    def of(cls, value):
        return cls(struct.unpack("<I", struct.pack("<f", value))[0])

    @property
    def value(self):
        return struct.unpack("<f", struct.pack("<I", self.bits))[0]

    def __eq__(self, other):
        return isinstance(other, F32) and other.bits == self.bits

    def __hash__(self):
        return hash(("F32", self.bits))

    def __repr__(self):
        return "F32(%r)" % self.value


def _strings(b, off, e="<"):
    n = struct.unpack_from(e + "I", b, off)[0] >> 8 if e == "<" else struct.unpack_from(">I", b, off)[0] & 0xFFFFFF
    offs = struct.unpack_from(e + "%dI" % n, b, off + 4)
    return [b[off + o:b.index(b"\0", off + o)].decode("utf-8") for o in offs]


class I64(int):
    pass


class U64(int):
    pass


class F64(float):
    pass


def read(b):
    """the root and the version; a big-endian file ("BY") is read too (written back only as little-endian)"""
    if b[:2] not in (b"YB", b"BY"):
        raise ValueError("not a BYML")
    e = "<" if b[:2] == b"YB" else ">"
    version = struct.unpack_from(e + "H", b, 2)[0]
    keys_off, strs_off, root = struct.unpack_from(e + "III", b, 4)
    keys = _strings(b, keys_off, e) if keys_off else []
    strs = _strings(b, strs_off, e) if strs_off else []
    u32 = lambda o: struct.unpack_from(e + "I", b, o)[0]

    def head(off):   # (type, count)
        w = u32(off)
        return (w & 0xFF, w >> 8) if e == "<" else (w >> 24, w & 0xFFFFFF)

    def value(t, raw):
        if t == 0xA0:
            return strs[raw]
        if t == 0xD0:
            return bool(raw)
        if t == 0xD1:
            return Int(struct.unpack("<i", struct.pack("<I", raw))[0])
        if t == 0xD2:
            return F32(raw)
        if t == 0xD3:
            return UInt(raw)
        if t == 0xD4:
            return I64(struct.unpack_from(e + "q", b, raw)[0])
        if t == 0xD5:
            return U64(struct.unpack_from(e + "Q", b, raw)[0])
        if t == 0xD6:
            return F64(struct.unpack_from(e + "d", b, raw)[0])
        if t == 0xA1:
            return bytes(b[raw + 4:raw + 4 + u32(raw)])
        if t == 0xFF:
            return None
        if t in (0xC0, 0xC1):
            return node(raw)
        raise ValueError("a BYML value of type %#x this reader does not take" % t)

    def node(off):
        t, n = head(off)
        if t == 0xC0:
            vals = off + 4 + ((n + 3) & ~3)
            return [value(b[off + 4 + i], u32(vals + 4 * i)) for i in range(n)]
        if t == 0xC1:
            out = {}
            for i in range(n):
                k, v = u32(off + 4 + 8 * i), u32(off + 8 + 8 * i)
                ki, kt = (k & 0xFFFFFF, k >> 24) if e == "<" else (k >> 8, k & 0xFF)
                out[keys[ki]] = value(kt, v)
            return out
        raise ValueError("a BYML container of type %#x this reader does not take" % t)

    return node(root), version


def _freeze(v):
    if isinstance(v, dict):
        return ("d", tuple(sorted((k, _freeze(x)) for k, x in v.items())))
    if isinstance(v, list):
        return ("a", tuple(_freeze(x) for x in v))
    return (type(v).__name__, v.bits if isinstance(v, F32) else v)


def write(root, version=7):
    keys, strs = set(), set()

    def walk(v):
        if isinstance(v, dict):
            for k, x in v.items():
                keys.add(k)
                walk(x)
        elif isinstance(v, list):
            for x in v:
                walk(x)
        elif isinstance(v, str):
            strs.add(v)
    walk(root)
    keys = sorted(keys, key=str.encode)
    strs = sorted(strs, key=str.encode)

    def table(names):
        enc = [s.encode() + b"\0" for s in names]
        offs, at = [], 4 + 4 * (len(enc) + 1)
        for e in enc:
            offs.append(at)
            at += len(e)
        offs.append(at)
        t = struct.pack("<I", 0xC2 | len(enc) << 8) + struct.pack("<%dI" % len(offs), *offs) + b"".join(enc)
        return t + b"\0" * (-len(t) % 4)

    kt = table(keys)
    st = table(strs) if strs else b""
    out = bytearray(b"YB" + struct.pack("<HIII", version, 0x10, 0x10 + len(kt) if st else 0, 0))
    out += kt + st
    ki = {k: i for i, k in enumerate(keys)}
    si = {s: i for i, s in enumerate(strs)}
    written = {}

    def cell(x):
        if isinstance(x, bool):
            return 0xD0, int(x)
        if isinstance(x, str):
            return 0xA0, si[x]
        if isinstance(x, UInt):
            return 0xD3, int(x) & 0xFFFFFFFF
        if isinstance(x, int):
            return 0xD1, int(x) & 0xFFFFFFFF
        if isinstance(x, F32):
            return 0xD2, x.bits
        if isinstance(x, float):
            return 0xD2, F32.of(x).bits
        if isinstance(x, (dict, list)):
            return (0xC1 if isinstance(x, dict) else 0xC0), node(x)
        raise ValueError("a value this writer does not take: %r" % (x,))

    def node(v):
        frozen = _freeze(v)
        if frozen in written:
            return written[frozen]
        cells = [cell(x) for x in (v.values() if isinstance(v, dict) else v)]   # (children first: written once each)
        at = len(out)
        written[frozen] = at
        if isinstance(v, dict):
            items = sorted(zip(v.keys(), cells), key=lambda kc: ki[kc[0]])
            out.extend(struct.pack("<I", 0xC1 | len(items) << 8))
            for k, (t, raw) in items:
                out.extend(struct.pack("<II", ki[k] | t << 24, raw))
        else:
            pad = (len(v) + 3) & ~3
            out.extend(struct.pack("<I", 0xC0 | len(v) << 8))
            out.extend(bytes(t for t, _ in cells) + b"\0" * (pad - len(v)))
            for _, raw in cells:
                out.extend(struct.pack("<I", raw))
        return at

    t, raw = cell(root)
    struct.pack_into("<I", out, 12, raw)
    return bytes(out)
