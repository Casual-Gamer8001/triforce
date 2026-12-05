"""SARC: read one's files, and write a new one as the game's own packs are made (names hashed with key 0x65 and the nodes in
hash order, the data from a 0x20 boundary, each file on an 8-byte boundary)."""
import struct

KEY = 0x65


def name_hash(name):
    h = 0
    for c in name.encode():
        h = (h * KEY + c) & 0xFFFFFFFF
    return h


def files(b):
    """{name: bytes} of a SARC"""
    hl, = struct.unpack_from("<H", b, 4)
    data_at, = struct.unpack_from("<I", b, 12)
    n, = struct.unpack_from("<H", b, hl + 6)
    nodes, names = hl + 12, hl + 12 + 16 * n + 8
    out = {}
    for i in range(n):
        _, attr, start, end = struct.unpack_from("<IIII", b, nodes + 16 * i)
        o = names + (attr & 0xFFFFFF) * 4
        out[b[o:b.index(b"\0", o)].decode()] = b[data_at + start:data_at + end]
    return out


def build(entries):
    """a SARC holding {name: bytes}"""
    order = sorted(entries, key=name_hash)
    if len({name_hash(n) for n in order}) != len(order):
        raise ValueError("two names with one hash: this writer does not handle it")
    names, at = bytearray(), {}
    for n in order:
        at[n] = len(names)
        names += n.encode() + b"\0"
        names += b"\0" * (-len(names) % 4)
    head = 0x14 + 0xC + 16 * len(order) + 8 + len(names)
    data_at = (head + 0x1F) & ~0x1F
    data, spans = bytearray(), []
    for n in order:
        data += b"\0" * (-len(data) % 8)
        spans.append((len(data), len(data) + len(entries[n])))
        data += entries[n]
    out = bytearray(b"SARC" + struct.pack("<HHIIHH", 0x14, 0xFEFF, data_at + len(data), data_at, 0x100, 0))
    out += b"SFAT" + struct.pack("<HHI", 0xC, len(order), KEY)
    for n, (s, e) in zip(order, spans):
        out += struct.pack("<IIII", name_hash(n), 0x01000000 | (at[n] // 4), s, e)
    out += b"SFNT" + struct.pack("<HH", 8, 0) + names
    out += b"\0" * (data_at - len(out))
    return bytes(out + data)
