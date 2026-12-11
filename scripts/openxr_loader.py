"""(Triforce VR) Khronos's OpenXR loader for the Windows game (gpu/vk/vk_xr.cpp), so that VR needs no install of its own.

The game opens openxr_loader.dll from beside its exe first (vk_xr.cpp init). SteamVR, Meta's runtime and the others do
not put a loader where a game finds it by name, so without this VR said "no OpenXR loader: VR off" on a Windows PC until
the player found one. This fetches Khronos's own build, from the OpenXR SDK release the headers in third_party/openxr
are of, from Khronos's GitHub release, and checks it against its SHA-256 at each step:
  - openxr_loader_windows-<version>.zip (the release's file, about 30 MB)
  - x64/bin/openxr_loader.dll out of it (about 2.5 MB), and share/doc/openxr/LICENSE, its license text
The loader is Khronos's, under the Apache License 2.0. Only the DLL and its license text are kept and put beside the
game; nothing is committed. Which runtime it then opens (SteamVR, Meta's, Virtual Desktop's ...) is the one the PC has
made active, as for every OpenXR game.

Not required: a download that fails is said, and the game is built as before (VR off on a PC with no loader of its own).
HOOKSHOT_OPENXR_LOADER=<folder> keeps the two files there instead of the work folder's openxr-loader; a folder that
already has the pinned two (copied by hand on a PC without a connection) is used as it is.

Usage:  python -I scripts/openxr_loader.py [--game <game folder>] [<folder>]
  <folder>: where the two files are kept between builds; default work/openxr-loader
  --game: put beside the game's exe too (nx2/make_game.py does the same for every Windows build)
Windows only: on Linux the game opens the system's libopenxr_loader.so.1 (the AppImage carries one).
"""
import argparse
import hashlib
import io
import os
import shutil
import sys
import urllib.request
import zipfile

VERSION = "1.1.61"   # (the headers' release: third_party/openxr/PROVENANCE.md)
ZIP_NAME = "openxr_loader_windows-%s.zip" % VERSION
URL = "https://github.com/KhronosGroup/OpenXR-SDK-Source/releases/download/release-%s/%s" % (VERSION, ZIP_NAME)
ZIP_SIZE, ZIP_SHA256 = 30931875, "cfdca34b8cb4c2bef6dea05273daff987e58c97d5767c04f0a20b1029eaabe7f"
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

DLL = "openxr_loader.dll"
LICENSE_NAME = "openxr-loader-LICENSE.txt"
# (the name kept and put beside the game, its path in the release's zip, its size, its SHA-256)
FILES = [
    (DLL, "x64/bin/openxr_loader.dll", 2669568, "0c262c9384be6bc82634e03a324e2344cdff41a4140fa8935891666184e8c596"),
    (LICENSE_NAME, "share/doc/openxr/LICENSE", 11560, "3ddf9be5c28fe27dad143a5dc76eea25222ad1dd68934a047064e56ed2fa40c5"),
]

NOTICE = ("VR: Khronos's OpenXR loader %s (Apache License 2.0), from Khronos's release: "
          "github.com/KhronosGroup/OpenXR-SDK-Source" % VERSION)


def sha256_bytes(data):
    return hashlib.sha256(data).hexdigest()


def sha256_file(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest()


def missing(folder):
    """The files that are not in folder, or are other files than the pinned ones"""
    return [name for name, _, _, digest in FILES
            if not os.path.isfile(os.path.join(folder, name)) or sha256_file(os.path.join(folder, name)) != digest]


def complete(folder):
    return bool(folder) and os.path.isdir(folder) and not missing(folder)


def download(url):
    request = urllib.request.Request(url, headers={"User-Agent": "openxr-loader-fetch"})
    with urllib.request.urlopen(request, timeout=300) as r:
        return r.read()


def fetch(folder, say=print, get=download):
    """The pinned files into folder when any is missing. Raises OSError or ValueError; a file that is not the pinned one
    is never left in folder"""
    if complete(folder):
        say("the OpenXR loader is in %s already" % folder)
        return
    say("VR: the OpenXR loader %s (%.1f MB) from Khronos's release" % (VERSION, ZIP_SIZE / 1048576.0))
    data = get(URL)
    got = sha256_bytes(data)
    if len(data) != ZIP_SIZE or got != ZIP_SHA256:
        raise ValueError("%s is not the pinned file (it has %d bytes and the SHA-256 %s; pinned: %d bytes, %s)"
                         % (ZIP_NAME, len(data), got, ZIP_SIZE, ZIP_SHA256))
    with zipfile.ZipFile(io.BytesIO(data)) as z:
        taken = {}
        for name, member, size, digest in FILES:
            body = z.read(member)
            if len(body) != size or sha256_bytes(body) != digest:
                raise ValueError("%s in %s is not the pinned file (%d bytes, SHA-256 %s)"
                                 % (member, ZIP_NAME, len(body), sha256_bytes(body)))
            taken[name] = body
    os.makedirs(folder, exist_ok=True)
    for name, body in taken.items():
        tmp = os.path.join(folder, name + ".part")
        with open(tmp, "wb") as f:
            f.write(body)
        os.replace(tmp, os.path.join(folder, name))


def install_runtime(folder, game):
    """The loader and its license text from folder beside the game's exe. Returns what was placed"""
    placed = []
    for name, _, _, _ in FILES:
        dst = os.path.join(game, name)
        src = os.path.join(folder, name)
        if not (os.path.isfile(dst) and sha256_file(dst) == sha256_file(src)):   # (not rewritten while the game has it open)
            shutil.copyfile(src, dst)
        placed.append(dst)
    return placed


def main():
    p = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    p.add_argument("folder", nargs="?", default=os.environ.get("HOOKSHOT_OPENXR_LOADER", "") or
                   os.path.join(ROOT, "work", "openxr-loader"))
    p.add_argument("--game")
    a = p.parse_args()
    print(NOTICE)
    try:
        fetch(a.folder)
    except (OSError, ValueError) as e:
        print("the OpenXR loader could not be had: %s" % e, file=sys.stderr)
        return 1
    if a.game:
        for path in install_runtime(a.folder, a.game):
            print("placed %s" % path)
    return 0


if __name__ == "__main__":
    sys.exit(main())
