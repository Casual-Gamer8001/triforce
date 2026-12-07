"""Animations added to Link, made at build time from this game's own clips: python add_anims.py <out> --romfs <romfs>

Each to_inject/*.json is a recipe holding only our numbers: per age, the game clip it starts from ("source") and the bones held
at one pose on every frame ("hold": rotate = euler XYZ radians, translate; their curves are dropped). Every clip of an age goes
into Model/Triforce_<Age>_Animation.anim.bfres.zs, registered last in Link's AnimationParam, and its name is added to his ASB's
string pool so the command graph can be pointed at it. A recipe named as one of the game's clips replaces that clip: the game
plays the last project's clip of a name. Output: <out>/add_anims/romfs (host/mods.c serves it)."""
import argparse
import bisect
import glob
import json
import os
import shutil
import struct
import sys
import zlib

import zstandard

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path[:0] = [HERE, os.path.join(ROOT, "nx2"), os.path.join(ROOT, "scripts", "text_tweak")]
import prompt_assets  # noqa: E402
import resdict  # noqa: E402
from mals_edit import sarc_rebuild  # noqa: E402

PARAM_DIR = "Component/AnimationParam/"
EMPTY_EVENTS = ("Enemy_Poe_Animation", "Enemy_DungeonBoss_Twinrova_Animation")
CURVE_BITS = 0xFFC0
ROTATE_ZERO, TRANSLATE_ZERO = 1 << 26, 1 << 27


def fail(msg):
    raise SystemExit("add_anims: " + msg)


class Romfs:
    def __init__(self, path):
        self.path = path
        self.dicts = {}

    def read(self, rel, which=b"zs.zsdic"):
        if which not in self.dicts:
            self.dicts[which] = prompt_assets.zs_dictionary(self.path, which)
        return prompt_assets.read_zs(self.path, rel, self.dicts[which])


def pack(b):
    return zstandard.ZstdCompressor(level=19, write_content_size=True).compress(bytes(b))


class Bfres:
    """a game BFRES 10.4: its clips by name, and where each pointed-at piece ends (the next pointed-at place)"""

    def __init__(self, d):
        self.d = d
        q = self.q
        rlt, = struct.unpack_from("<I", d, 0x18)
        ns, = struct.unpack_from("<I", d, rlt + 8)
        n = sum(struct.unpack_from("<i", d, rlt + 0x10 + 0x18 * i + 0x14)[0] for i in range(ns))
        ends = {rlt, len(d), struct.unpack_from("<Q", d, 0xD0)[0] - 0x14}
        at = rlt + 0x10 + 0x18 * ns
        for k in range(n):
            pos, sc, oc, pad = struct.unpack_from("<IHBB", d, at + 8 * k)
            for s in range(sc):
                for o in range(oc):
                    v = q(pos + s * (oc + pad) * 8 + 8 * o)
                    if v:
                        ends.add(v)
        self.ends = sorted(ends)
        arr, dic = q(0x58), q(0x60)
        count = struct.unpack_from("<i", d, dic + 4)[0] if dic else 0
        self.clips = {self.text(q(arr + 0x50 * k + 8)): arr + 0x50 * k for k in range(count)}

    def q(self, a):
        return struct.unpack_from("<Q", self.d, a)[0]

    def text(self, a):
        return self.d[a + 2:a + 2 + struct.unpack_from("<H", self.d, a)[0]].decode()

    def piece(self, a):
        end = self.ends[bisect.bisect_right(self.ends, a)]
        if end - a > 0x10000:
            fail("a curve's data at %#x runs %#x bytes: not where it should end" % (a, end - a))
        return self.d[a:end]


class Writer:
    def __init__(self):
        self.b = bytearray()
        self.ptrs = []
        self.strs = []

    def put(self, data, align=8):
        self.b += b"\0" * (-len(self.b) % align)
        at = len(self.b)
        self.b += data
        return at

    def ptr(self, at, target):
        struct.pack_into("<Q", self.b, at, target)
        self.ptrs.append(at)

    def str(self, at, s):
        self.strs.append((at, s))


def base_layout(flags):
    out, at = {}, 0
    for bit, key, n in ((0x08, "scale", 3), (0x10, "rotate", 4), (0x20, "translate", 3)):
        if flags & bit:
            out[key] = (at, n)
            at += 4 * n
    return out, at


def build_bfres(name, clips):
    """one BFRES 10.4 holding clips [(clip name, Bfres, FSKA offset, hold)] (the layout of the game's own small archives)"""
    w = Writer()
    w.put(bytes(0xF0))
    w.b[0:16] = b"FRES    " + struct.pack("<IHBB", 0x000A0400, 0xFEFF, 3, 0)
    arr = w.put(bytes(0x50 * len(clips)))
    nodes = resdict.nodes([c[0] for c in clips])
    dic = w.put(struct.pack("<Ii", 0, len(clips)) + bytes(16 * len(nodes)))
    for i, (ref, left, right, key) in enumerate(nodes):
        at = dic + 8 + 16 * i
        struct.pack_into("<IHH", w.b, at, ref, left, right)
        w.str(at + 8, key)
    w.ptr(0x58, arr)
    w.ptr(0x60, dic)
    struct.pack_into("<H", w.b, 0xE2, len(clips))
    for k, (clip, src, fska, hold) in enumerate(clips):
        d, at = src.d, arr + 0x50 * k
        flags, = struct.unpack_from("<I", d, fska + 4)
        frames, _, baked, nb = struct.unpack_from("<iiIH", d, fska + 0x40)
        w.b[at:at + 8] = b"FSKA" + struct.pack("<I", flags)
        w.str(at + 0x08, clip)
        w.str(at + 0x10, "")
        w.ptr(at + 0x20, w.put(d[src.q(fska + 0x20):src.q(fska + 0x20) + 2 * nb]))
        bones = w.put(bytes(0x38 * nb))
        w.ptr(at + 0x28, bones)
        src_bones = src.q(fska + 0x28)
        seen, total, held = {}, 0, set()
        for j in range(nb):
            sb, ob = src_bones + 0x38 * j, bones + 0x38 * j
            w.b[ob:ob + 0x38] = d[sb:sb + 0x38]
            bone = src.text(src.q(sb))
            w.str(ob, bone)
            if src.q(sb + 0x18) or src.q(sb + 0x20):
                fail("%s %s: a bone with data this tool does not know" % (clip, bone))
            bflags, = struct.unpack_from("<I", d, sb + 0x28)
            ncurves = d[sb + 0x2E]
            layout, size = base_layout(bflags)
            base = bytearray(d[src.q(sb + 0x10):src.q(sb + 0x10) + size]) if size else None
            pose = hold.get(bone)
            if pose is not None:
                held.add(bone)
                for key, vals in (("rotate", list(pose["rotate"]) + [1.0]), ("translate", pose["translate"])):
                    if key not in layout:
                        fail("%s %s: no base %s to hold" % (clip, bone, key))
                    struct.pack_into("<%df" % len(vals), base, layout[key][0], *vals)
                if any(pose["rotate"]):
                    bflags &= ~ROTATE_ZERO
                if any(pose["translate"]):
                    bflags &= ~TRANSLATE_ZERO
                bflags &= ~CURVE_BITS
                ncurves = 0
            struct.pack_into("<I", w.b, ob + 0x28, bflags)
            w.b[ob + 0x2E] = ncurves
            struct.pack_into("<i", w.b, ob + 0x30, total)
            total += ncurves
            struct.pack_into("<Q", w.b, ob + 0x08, 0)
            struct.pack_into("<Q", w.b, ob + 0x10, 0)
            if base is not None:
                w.ptr(ob + 0x10, w.put(bytes(base)))
            if not ncurves:
                continue
            sc = src.q(sb + 0x08)
            curves = w.put(d[sc:sc + 0x30 * ncurves])
            w.ptr(ob + 0x08, curves)
            for c in range(ncurves):
                for o in (0, 8):
                    a = src.q(sc + 0x30 * c + o)
                    if not a:
                        continue
                    if a not in seen:
                        seen[a] = w.put(src.piece(a))
                    w.ptr(curves + 0x30 * c + o, seen[a])
        if held != set(hold):
            fail("%s: no bones named %s" % (clip, ", ".join(sorted(set(hold) - held))))
        struct.pack_into("<iiIHH", w.b, at + 0x40, frames, total, baked, nb, 0)
    w.str(0x20, name + ".anim")
    strs = [""] + sorted({s for _, s in w.strs} - {""})
    blk = w.put(b"_STR" + bytes(12) + struct.pack("<I", len(strs) - 1), 16)
    where = {}
    for s in strs:
        e = s.encode()
        w.b += b"\0" * (len(w.b) & 1)
        where[s] = len(w.b)
        w.b += struct.pack("<H", len(e)) + e + b"\0"
    w.b += b"\0" * (len(w.b) & 1)
    size = len(w.b) - blk
    struct.pack_into("<I", w.b, blk + 8, size)
    for at, s in w.strs:
        w.ptr(at, where[s])
    w.ptr(0xD0, where[""])
    struct.pack_into("<Q", w.b, 0xD8, size)
    struct.pack_into("<I", w.b, 0x10, where[name + ".anim"] + 2)
    struct.pack_into("<H", w.b, 0x16, blk & 0xFFFF)
    runs = []
    for p in sorted(w.ptrs):
        if runs and runs[-1][0] + 8 * runs[-1][1] == p and runs[-1][1] < 255:
            runs[-1][1] += 1
        else:
            runs.append([p, 1])
    rlt = w.put(b"_RLT")
    w.b += struct.pack("<III", rlt, 6, 0)
    w.b += struct.pack("<QIIii", 0, 0, rlt, 0, len(runs))
    for _ in range(5):
        w.b += struct.pack("<QIIii", 0, rlt, 0, len(runs), 0)
    for p, n in runs:
        w.b += struct.pack("<IHBB", p, 1, n, 0)
    struct.pack_into("<II", w.b, 0x18, rlt, len(w.b))
    return bytes(w.b)


def byml_strings(b, off):
    n = struct.unpack_from("<I", b, off)[0] >> 8
    return [b[off + v:b.index(b"\0", off + v)].decode() for v in struct.unpack_from("<%dI" % n, b, off + 4)]


def byml_read(b):
    """a BYML v7 (little-endian) of dictionaries, arrays and strings only"""
    if b[:2] != b"YB":
        fail("the AnimationParam is not a little-endian BYML")
    keys_off, strs_off, root = struct.unpack_from("<III", b, 4)
    keys, strs = byml_strings(b, keys_off), byml_strings(b, strs_off) if strs_off else []

    def value(t, raw):
        if t == 0xA0:
            return strs[raw]
        if t in (0xC0, 0xC1):
            return node(raw)
        fail("the AnimationParam holds a value of type %#x this tool does not write" % t)

    def node(off):
        t, n = b[off], struct.unpack_from("<I", b, off)[0] >> 8
        if t == 0xC0:
            vals = off + 4 + ((n + 3) & ~3)
            return [value(b[off + 4 + i], struct.unpack_from("<I", b, vals + 4 * i)[0]) for i in range(n)]
        out = {}
        for i in range(n):
            k, v = struct.unpack_from("<II", b, off + 4 + 8 * i)
            out[keys[k & 0xFFFFFF]] = value(k >> 24, v)
        return out
    return node(root), struct.unpack_from("<H", b, 2)[0]


def byml_write(root, version):
    keys, strs = set(), set()

    def walk(v):
        if isinstance(v, dict):
            for k, x in v.items():
                keys.add(k)
                walk(x)
        elif isinstance(v, list):
            for x in v:
                walk(x)
        else:
            strs.add(v)
    walk(root)
    keys, strs = sorted(keys, key=str.encode), sorted(strs, key=str.encode)

    def table(names):
        enc = [s.encode() + b"\0" for s in names]
        head = 4 + 4 * (len(enc) + 1)
        offs, at = [], head
        for e in enc:
            offs.append(at)
            at += len(e)
        offs.append(at)
        t = struct.pack("<I", 0xC2 | len(enc) << 8) + struct.pack("<%dI" % len(offs), *offs) + b"".join(enc)
        return t + b"\0" * (-len(t) % 4)
    kt, st = table(keys), table(strs) if strs else b""
    out = bytearray(b"YB" + struct.pack("<HIII", version, 0x10, 0x10 + len(kt) if st else 0, 0))
    out += kt + st
    ki, si = {k: i for i, k in enumerate(keys)}, {s: i for i, s in enumerate(strs)}

    def node(v):
        at = len(out)
        if isinstance(v, dict):
            items = sorted(v.items(), key=lambda kv: ki[kv[0]])
            out.extend(bytes(4 + 8 * len(items)))
            struct.pack_into("<I", out, at, 0xC1 | len(items) << 8)
            for i, (k, x) in enumerate(items):
                t, raw = cell(x)
                struct.pack_into("<II", out, at + 4 + 8 * i, ki[k] | t << 24, raw)
        else:
            pad = (len(v) + 3) & ~3
            out.extend(bytes(4 + pad + 4 * len(v)))
            struct.pack_into("<I", out, at, 0xC0 | len(v) << 8)
            for i, x in enumerate(v):
                t, raw = cell(x)
                out[at + 4 + i] = t
                struct.pack_into("<I", out, at + 4 + pad + 4 * i, raw)
        return at

    def cell(x):
        if isinstance(x, str):
            return 0xA0, si[x]
        return (0xC1 if isinstance(x, dict) else 0xC0), node(x)
    struct.pack_into("<I", out, 12, node(root))
    return bytes(out)


def register(pack_bytes, project, age):
    """Link's actor pack with project added to his AnimationParam's AnimationResources (the one listing his own clips); and that
    file's name in the pack and how many bytes it grew (the game reads it into a heap its size table entry sizes: size_table)"""
    hl, = struct.unpack_from("<H", pack_bytes, 4)
    data_at, = struct.unpack_from("<I", pack_bytes, 12)
    n, = struct.unpack_from("<H", pack_bytes, hl + 6)
    names = hl + 12 + 16 * n + 8
    found = []
    for i in range(n):
        _, attr, start, end = struct.unpack_from("<IIII", pack_bytes, hl + 12 + 16 * i)
        o = names + (attr & 0xFFFFFF) * 4
        name = pack_bytes[o:pack_bytes.index(b"\0", o)].decode()
        if name.startswith(PARAM_DIR):
            root, version = byml_read(pack_bytes[data_at + start:data_at + end])
            res = root.get("AnimationResources")
            if isinstance(res, list) and {"ModelProjectName": "Player_%s_01_Animation" % age} in res:
                found.append((name, root, version, res, end - start))
    if len(found) != 1:
        fail("Link's %s pack has %d AnimationParams listing his clips, not one" % (age, len(found)))
    name, root, version, res, old_size = found[0]
    if not any(isinstance(r, dict) and r.get("ModelProjectName") == project for r in res):
        res.append({"ModelProjectName": project})   # (last: of clips with one name, the last project's plays)
    new = byml_write(root, version)
    if byml_read(new)[0] != root:
        fail("the AnimationParam did not read back as written")
    return sarc_rebuild(pack_bytes, {name: new}), name, len(new) - old_size


def add_names(asb, names):
    """the ASB with names added to its string pool (the pool is the file's last section)"""
    b = bytearray(asb)
    if b[:8] != b"ASB \x1b\x04\0\0":
        fail("Link's ASB is not version 0x41b")
    pool, size = struct.unpack_from("<I", b, 0x3C)[0], struct.unpack_from("<I", b, 0x60)[0]
    if pool + size != len(b):
        fail("Link's ASB string pool is not its last section")
    for n in names:
        if b.find(b"\0" + n.encode() + b"\0", pool - 1) < 0:
            b += n.encode() + b"\0"
    struct.pack_into("<I", b, 0x60, len(b) - pool)
    return bytes(b)


def empty_events(rom):
    """an animation project's event file with no events (each project the player lists needs one): the game's own empty one"""
    for name in EMPTY_EVENTS:
        rel = "AnimationEvent/Animation/%s.anim.baev.zs" % name
        if os.path.exists(os.path.join(rom.path, rel)):
            b = rom.read(rel)
            if b[:4] == b"BFFH" and len(b) == 0x131:
                return b
    fail("the game has none of its empty animation event files")


def room(size):
    """the size-table room for a file of size bytes: an eighth more (128 KB at least, 2 MB at most) and 64 KB, as the host's"""
    return size + max(min(size // 8, 2 << 20), 128 << 10) + (64 << 10)


def restbl_raise(b, sizes, grown=None):
    """a ResourceSizeTable (unpacked) with each {path without .zs: size} entry raised to at least that size, or added; and
    each {path: bytes it grew} given max(4 KB, 16 x the growth) more: a file grown inside a pack (Link's AnimationParam with
    add_anims' project: the game reads it into a heap its own entry sizes, which the child's overran, 380 -> 424 bytes against
    6008, and loading his pack crashed at the start)"""
    if b[:6] != b"RESTBL":
        fail("the size table is not a RESTBL")
    ver, strsz, ncrc, nname = struct.unpack_from("<IIII", b, 6)
    crcs = [struct.unpack_from("<II", b, 22 + 8 * i) for i in range(ncrc)]
    names = bytearray(b[22 + 8 * ncrc:])
    listed = {bytes(names[i:i + strsz]).split(b"\0")[0] for i in range(0, nname * (strsz + 4), strsz + 4)}
    for key, want in sizes.items():
        if key.encode() in listed:
            fail("the size table names %s in its own list: not handled" % key)
        h = zlib.crc32(key.encode())
        i = bisect.bisect_left(crcs, (h, 0))
        if i < len(crcs) and crcs[i][0] == h:
            crcs[i] = (h, max(crcs[i][1], want))
        else:
            crcs.insert(i, (h, want))
    for key, growth in (grown or {}).items():
        extra = max(4 << 10, 16 * growth)
        h = zlib.crc32(key.encode())
        i = bisect.bisect_left(crcs, (h, 0))
        if i < len(crcs) and crcs[i][0] == h:
            crcs[i] = (h, crcs[i][1] + extra)
            continue
        for o in range(0, nname * (strsz + 4), strsz + 4):   # (a name the table keeps in its own list)
            if names[o:o + strsz].split(b"\0")[0] == key.encode():
                struct.pack_into("<I", names, o + strsz, struct.unpack_from("<I", names, o + strsz)[0] + extra)
                break
    out = bytearray(b[:22])
    struct.pack_into("<IIII", out, 6, ver, strsz, len(crcs), nname)
    for h, size in crcs:
        out += struct.pack("<II", h, size)
    return bytes(out + names)


def restbl_entry(b, key):
    """a ResourceSizeTable's entry for a path (without .zs), 0 none"""
    ver, strsz, ncrc, nname = struct.unpack_from("<IIII", b, 6)
    h = zlib.crc32(key.encode())
    lo, hi = 0, ncrc
    while lo < hi:
        mid = (lo + hi) // 2
        c, size = struct.unpack_from("<II", b, 22 + 8 * mid)
        if c == h:
            return size
        lo, hi = (mid + 1, hi) if c < h else (lo, mid)
    return 0


def size_table_base(game, romfs, under=()):
    """(the table's name, its bytes unpacked) to build on: the first of the folders under that has one, else Triforce's prompts/
    copy, else the game's"""
    folder = os.path.join(romfs, "System", "Resource")
    name = next(n for n in os.listdir(folder) if n.endswith(".rsizetable.zs"))
    for src in [os.path.join(u, "System", "Resource", name) for u in under] + [os.path.join(game, "prompts", "rsizetable.zs"),
                                                                                 os.path.join(folder, name)]:
        if os.path.exists(src):
            with open(src, "rb") as f:
                return name, zstandard.ZstdDecompressor().decompressobj().decompress(f.read())
    fail("no size table")


def size_table(game, romfs, files, grown=None):
    """the size table with room for each file served here: the host's own per-file room (host/mods.c hos_mods_table_size)
    does not reach every loader (Link's pack, a new file name); and more for each file grown inside a pack (restbl_raise)"""
    name, b = size_table_base(game, romfs)
    sizes = {(rel[:-3] if rel.endswith(".zs") else rel): room(len(data)) for rel, data in files.items()}
    return "System/Resource/" + name, restbl_raise(b, sizes, grown)


def main():
    a = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    a.add_argument("out")
    a.add_argument("--romfs", required=True)
    a = a.parse_args()
    recipes = []
    for p in sorted(glob.glob(os.path.join(HERE, "to_inject", "*.json"))):
        with open(p, encoding="utf-8") as f:
            recipes.append(json.load(f))
    rom = Romfs(a.romfs)
    out = os.path.join(a.out, "add_anims", "romfs")
    shutil.rmtree(os.path.join(a.out, "add_anims"), ignore_errors=True)
    tables = {}
    grown = {}
    for age in ("Adult", "Child"):
        wanted = [(r["name"], r[age]) for r in recipes if age in r]
        if not wanted:
            continue
        project = "Triforce_%s_Animation" % age
        pack_rel = "Pack/Actor/Player_%s.pack.zs" % age
        pack_bytes = rom.read(pack_rel, b"pack.zsdic")
        loaded, clips = {}, []
        for name, r in wanted:
            src = None
            for path in sorted(glob.glob(os.path.join(a.romfs, "Model", "Player_%s_*_Animation.anim.bfres.zs" % age))):
                if path not in loaded:
                    loaded[path] = Bfres(rom.read(os.path.relpath(path, a.romfs)))
                if r["source"] in loaded[path].clips:
                    src = loaded[path]
                    break
            if src is None:
                fail("%s %s: no clip %s in the game" % (age, name, r["source"]))
            clips.append((name, src, src.clips[r["source"]], r.get("hold", {})))
        new_pack, param, growth = register(pack_bytes, project, age)
        if growth > 0:
            grown[param] = growth
        files = {
            "Model/%s.anim.bfres.zs" % project: build_bfres(project, clips),
            pack_rel: new_pack,
            "AnimationEvent/Animation/%s.anim.baev.zs" % project: empty_events(rom),
            "AS/Player_%s.root.asb.zs" % age: add_names(rom.read("AS/Player_%s.root.asb.zs" % age), [n for n, _ in wanted]),
        }
        tables.update(files)
        for rel, data in files.items():
            dst = os.path.join(out, *rel.split("/"))
            os.makedirs(os.path.dirname(dst), exist_ok=True)
            with open(dst, "wb") as f:
                f.write(pack(data))
            if os.environ.get("ADD_ANIMS_RAW"):
                with open(dst[:-3], "wb") as f:
                    f.write(data)
        print("add_anims: %s: %s" % (age, ", ".join(n for n, _ in wanted)), flush=True)
    if tables:
        rel, data = size_table(a.out, a.romfs, tables, grown)
        dst = os.path.join(out, *rel.split("/"))
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        with open(dst, "wb") as f:
            f.write(pack(data))


if __name__ == "__main__":
    main()
