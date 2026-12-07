"""(Triforce) Builds the gameplay features' texts into a game: texts/ in every language's archive, from that game's own files.

    python text_tweak.py <game folder> [--romfs <the game's romfs>]

Writes <game>/text_tweak/romfs with its size table; host/mods.c serves it in every mode, under the mods' own (a mod's texts are
its own). Under each label in texts/: [New] the text of a label the game has none of (made), or [Add] a line under the game's
own text. The game's own text is never in texts/: it is read from each player's game here.

The tools beside this one are the text tools every text builder uses (scripts/vr_text's too): mals_dump.py (the game's texts
dumped to search), mals_edit.py (a text archive with labels changed or added), byml_dump.py, ctrlguide.py (the HUD hints'
table), evfl_params.py, inspect_romfs.py.
"""
import argparse
import collections
import os
import re
import struct
import subprocess
import sys
import zlib

import zstandard

HERE = os.path.dirname(os.path.abspath(__file__))
TEXTS = os.path.join(HERE, "texts")
BLOCK = re.compile(r"(?m)^(?==== .+ ===$)")
sys.path.insert(0, HERE)
import mals_dump  # noqa: E402
from mals_edit import encode  # noqa: E402


def section(b, tag):
    m = re.search(r"^\[%s\]\n(.*?)(?=^\[(?:Original|VR|VR2|VR icon|VR2 icon|New|Add)\]|\Z)" % tag, b, re.S | re.M)
    return m.group(1).strip("\n") if m else ""


def text_files(root):
    """(file, its MSBT) for each text file of the four folders (the MSBT on their first line) and the tutorial pop-ups'"""
    for grp in ("dialogue", "ui", "items", "other"):
        d = os.path.join(root, grp)
        for fn in sorted(os.listdir(d)) if os.path.isdir(d) else []:
            if fn.endswith(".txt"):
                p = os.path.join(d, fn)
                yield p, open(p, encoding="utf-8").readline()[2:].strip()
    d = os.path.join(root, "prompts", "tutorial_popups")
    for fn in sorted(os.listdir(d)) if os.path.isdir(d) else []:
        if fn.endswith(".txt"):
            yield os.path.join(d, fn), "LayoutMsg/ActionGuide_00.msbt"


def join_lines(lines):
    return "\\n".join(line.rstrip() for line in lines)


def game_texts(game, lang, romfs=None):
    """(msbt, label) -> the game's text as mals_edit.py writes it, from the archive mals_edit.py starts from"""
    romfs = romfs or os.path.join(game, "romfs")
    name = next(n for n in os.listdir(os.path.join(romfs, "Mals")) if n.lower().startswith(lang.lower() + "."))
    built = os.path.join(game, "prompts", "mals", name.lower())
    if os.path.exists(built):
        base = zstandard.ZstdDecompressor().decompressobj().decompress(open(built, "rb").read())
    else:
        base = mals_dump.unzs(os.path.join(romfs, "Mals", name), mals_dump.zs_dicts(romfs)["zs.zsdic"])
    files = mals_dump.sarc_files(base)
    cache = {}

    def get(msbt, label):
        if msbt not in cache:
            s, e = files[msbt]
            enc, _, labels, tx, _ = mals_dump.msbt(base[s:e])
            tags = collections.defaultdict(lambda: [0, ""])
            cache[msbt] = {}
            for i, t in enumerate(tx):
                cache[msbt][labels.get(i, "#%d" % i)] = (mals_dump.render(t, enc, tags, msbt), bytes(t), enc)
        r, raw, enc = cache[msbt][label]
        assert encode(r, enc) == raw, (msbt, label)   # (written back, the game's own bytes)
        return r
    return get


def edits(originals):
    """texts/'s texts for one language: [(msbt, label, text)], a [New] label's as "+label" (mals_edit.py makes it)"""
    out = []
    for path, msbt in text_files(TEXTS):
        for b in BLOCK.split(open(path, encoding="utf-8").read())[1:]:
            label = re.match(r"=== (.+?) ===", b).group(1).strip()
            new, add = section(b, "New").strip("\n"), section(b, "Add").strip("\n")
            if new:
                out.append((msbt, "+" + label, join_lines(new.split("\n"))))
            elif add:
                out.append((msbt, label, originals(msbt, label) + "\\n" + join_lines(add.split("\n"))))
    return out


def size_table(game, romfs, langs, over=None, game_romfs=None):
    """the mod's own ResourceSizeTable: Triforce's (prompts/rsizetable.zs, the game's with room for the button prompts' font;
    or the one in the romfs folder over, whose archives this one's are served over) with each text archive's entry raised to
    fit the mod's archive. The game loads the texts at its start, before Triforce's own per-file room (host/mods.c
    hos_mods_table_size) applies, so without this a larger archive does not fit"""
    game_romfs = game_romfs or os.path.join(game, "romfs")
    mals = os.path.join(romfs, "Mals")
    game_name = next(n for n in os.listdir(os.path.join(game_romfs, "System", "Resource")) if n.endswith(".rsizetable.zs"))
    src = os.path.join(over, "System", "Resource", game_name) if over else ""
    if not os.path.exists(src):
        src = os.path.join(game, "add_anims", "romfs", "System", "Resource", game_name)   # (the added animations' room)
    if not os.path.exists(src):
        src = os.path.join(game, "prompts", "rsizetable.zs")
    if not os.path.exists(src):
        src = os.path.join(game_romfs, "System", "Resource", game_name)
    b = bytearray(zstandard.ZstdDecompressor().decompressobj().decompress(open(src, "rb").read()))
    assert b[:6] == b"RESTBL", b[:6]
    _, strsz, ncrc, nname = struct.unpack_from("<IIII", b, 6)
    for lang in langs:
        name = next(n for n in os.listdir(mals) if n.lower().startswith(lang.lower() + "."))
        real = zstandard.ZstdDecompressor().decompressobj().decompress(open(os.path.join(mals, name), "rb").read())
        key = name[:-3].encode()   # (the table names the unpacked file: Mals/USen.Product.110.sarc)
        want = len(real) + (64 << 10)
        crc, at, done = zlib.crc32(b"Mals/" + key), 22, 0
        for i in range(ncrc):
            h, s = struct.unpack_from("<II", b, at + 8 * i)
            if h == crc:
                struct.pack_into("<I", b, at + 8 * i + 4, max(s, want))
                done = 1
                print("text_tweak: size table: Mals/%s %d -> %d" % (key.decode(), s, max(s, want)))
        if not done:
            raise SystemExit("text_tweak: the size table has no Mals/%s" % key.decode())
    dest = os.path.join(romfs, "System", "Resource", game_name)
    os.makedirs(os.path.dirname(dest), exist_ok=True)
    with open(dest, "wb") as f:
        f.write(zstandard.ZstdCompressor(level=19, write_content_size=True).compress(bytes(b)))
    print("text_tweak: %s" % dest)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("game")
    ap.add_argument("--romfs", help="the game's romfs (default: <game folder>/romfs)")
    a = ap.parse_args()
    game_romfs = a.romfs or os.path.join(a.game, "romfs")
    romfs = os.path.join(a.game, "text_tweak", "romfs")
    mals = os.path.join(game_romfs, "Mals")
    langs = sorted(n.split(".")[0] for n in os.listdir(mals) if n.endswith(".sarc.zs"))
    tsv = os.path.join(HERE, "text_tweak_edits.tsv")
    for lang in langs:
        e = edits(game_texts(a.game, lang, game_romfs))
        with open(tsv, "w", encoding="utf-8") as f:
            f.write("# made by text_tweak.py from texts/: MSBT, label, text\n")
            f.writelines("%s\t%s\t%s\n" % x for x in e)
        name = next(n for n in os.listdir(mals) if n.lower().startswith(lang.lower() + "."))
        subprocess.run([sys.executable, "-I", os.path.join(HERE, "mals_edit.py"), "--game", a.game, "--romfs", game_romfs,
                        "--lang", lang, "--edits", tsv, "--out", os.path.join(romfs, "Mals", name)], check=True)
    size_table(a.game, romfs, langs, game_romfs=game_romfs)
    print("text_tweak: %d language(s) -> %s" % (len(langs), romfs))


if __name__ == "__main__":
    main()
