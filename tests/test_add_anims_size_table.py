"""scripts/add_anims size_table: the size table entry of a file grown inside a pack gets more room.

add_anims adds its project to Link's AnimationParam in his pack (the child's: 380 -> 424 bytes). The game reads that file into
a heap its own size table entry sizes (6008 bytes), and the one project added overran it: a 0x50-byte allocation after it
failed and loading his pack crashed at the start (a write to guest 0x10 in GeneralFormatAsync_; the adult's fitted). The
entry of each file grown in a pack now gets max(4 KB, 16 x the growth) more, whether the table keeps it by its CRC or in its
own list of names; the files served whole keep the room they had.

Game-free: a size table written here.

    python -I -B tests/test_add_anims_size_table.py
"""
import struct
import sys
import tempfile
import zlib
from pathlib import Path

RUN_ALL_MODULES = ["zstandard"]

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts" / "add_anims"))
NAME = "ResourceSizeTable.Product.111.Nin_Ounce_NVN2.rsizetable.zs"


def check(cond, what):
    if not cond:
        raise SystemExit("FAIL: " + what)


def table(crcs, named, strsz=160):
    b = bytearray(b"RESTBL") + struct.pack("<IIII", 1, strsz, len(crcs), len(named))
    for h, size in sorted(crcs):
        b += struct.pack("<II", h, size)
    for name, size in named:
        b += name.encode().ljust(strsz, b"\0") + struct.pack("<I", size)
    return bytes(b)


def read(data):
    _, strsz, ncrc, nname = struct.unpack_from("<IIII", data, 6)
    crcs = dict(struct.unpack_from("<II", data, 22 + 8 * i) for i in range(ncrc))
    named, at = {}, 22 + 8 * ncrc
    for j in range(nname):
        o = at + j * (strsz + 4)
        named[data[o:o + strsz].split(b"\0")[0].decode()] = struct.unpack_from("<I", data, o + strsz)[0]
    return crcs, named


def crc(key):
    return zlib.crc32(key.encode())


def main():
    import zstandard
    import add_anims
    child = "Component/AnimationParam/Player_Child.engine__component__AnimationParam.bgyml"
    adult = "Component/AnimationParam/Player.engine__component__AnimationParam.bgyml"
    other = "Pack/Actor/Npc_Somebody.pack"
    with tempfile.TemporaryDirectory() as tmp:
        romfs = Path(tmp, "romfs")
        folder = romfs / "System" / "Resource"
        folder.mkdir(parents=True)
        (folder / NAME).write_bytes(zstandard.ZstdCompressor().compress(table([(crc(child), 6008), (crc(other), 5000)], [(adult, 6280)])))
        rel, out = add_anims.size_table(tmp, str(romfs), {}, {child: 44, adult: 300})
        check(rel == "System/Resource/" + NAME, "the table's name: %s" % rel)
        crcs, named = read(out)
        check(crcs[crc(child)] == 6008 + 4096, "the child's AnimationParam (by CRC, 44 bytes grown): %d, not 6008 + 4 KB" % crcs[crc(child)])
        check(named[adult] == 6280 + 16 * 300, "the adult's (in the list of names, 300 bytes grown): %d, not 6280 + 16 x 300" % named[adult])
        check(crcs[crc(other)] == 5000, "an entry nothing grew changed: %d" % crcs[crc(other)])
        rel, out = add_anims.size_table(tmp, str(romfs), {"Model/Thing.anim.bfres.zs": b"x" * 1000}, {})
        crcs, named = read(out)
        check(crcs.get(crc("Model/Thing.anim.bfres")) == 1000 + (128 << 10) + (64 << 10), "a file served whole: not the room it had")
        check(crcs[crc(child)] == 6008 and named[adult] == 6280, "with nothing grown the entries changed")
    src = (ROOT / "scripts" / "add_anims" / "add_anims.py").read_text(encoding="utf-8")
    check("new_pack, param, growth = register(" in src and "size_table(a.out, a.romfs, tables, grown)" in src,
          "main no longer gives size_table the AnimationParam register() grew")
    print("ok: the grown AnimationParams' entries raised (by CRC and by name), the others as they were")


if __name__ == "__main__":
    main()
