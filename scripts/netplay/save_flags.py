"""NetPlay: the shared list's flags in saves (progress.sav: <user>/save/<uid>/slot_NN/, one user folder per save file:
user, user-2, user-3), for lowered_flags.txt: python save_flags.py <sync.bin> <new.sav> <later.sav>...
<new.sav> is a save just past the intro; each later one (the same file later on, or another player's 100%) is compared
with it: the flags on in the new save and off in the later one (down candidates, as lowered_flags.txt lines) and how
many of the list's flags each has on.

progress.sav: u32 0x01020304, u32 version, u32 the data area's offset, then from 0x20 {u32 hash, u32 value} to it, kind
by kind, each kind's run after a {0, kind} pair (the Bools first, their value inline); the last pair's value is where
the Bool64bitKeys that are set start, u64 each to the file's end."""
import struct
import sys


def read_save(path):
    with open(path, "rb") as f:
        d = f.read()
    magic, _, end = struct.unpack_from("<3I", d, 0)
    if magic != 0x01020304:
        raise SystemExit("%s: not a save" % path)
    on, o = set(), 0x20
    while o < end:
        h, v = struct.unpack_from("<II", d, o)
        o += 8
        if h == 0 and v != 0:
            break
        if h and v & 1:
            on.add(h)
    keys_at = struct.unpack_from("<I", d, end - 4)[0]
    keys = set(struct.unpack_from("<%dQ" % ((len(d) - keys_at) // 8), d, keys_at))
    return on, keys


def read_list(path):
    with open(path, "rb") as f:
        d = f.read()
    _, _, nb, nk = struct.unpack_from("<4s3I", d)
    return set(struct.unpack_from("<%dI" % nb, d, 16)), set(struct.unpack_from("<%dQ" % nk, d, 16 + 4 * nb))


def main():
    if len(sys.argv) < 4:
        raise SystemExit(__doc__)
    bools, keys = read_list(sys.argv[1])
    new_b, new_k = read_save(sys.argv[2])
    print("# %s: %d of the list's flags on, %d keys" % (sys.argv[2], len(new_b & bools), len(new_k & keys)))
    for path in sys.argv[3:]:
        b, k = read_save(path)
        print("# %s: %d of the list's flags on, %d keys" % (path, len(b & bools), len(k & keys)))
        for h in sorted((new_b - b) & bools):
            print("down b 0x%08x  # on in the new save, off in %s" % (h, path))


if __name__ == "__main__":
    main()
