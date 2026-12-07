"""(Triforce VR) Khronos's OpenXR loader for the Windows game (scripts/openxr_loader.py, nx2/make_game.py).

Without the network: a stand-in for Khronos's release hands out a zip this test makes, and the script's pins are
pointed at it.
- the loader and its license text are taken out of the zip into the folder; a second fetch downloads nothing; a damaged
  file is fetched again;
- a zip of another size or SHA-256, or one whose loader is not the pinned file, stops the fetch and leaves nothing behind;
- the game folder gets the loader and its license text beside the exe;
- the pins are of the headers' release, and make_game.py places the loader on every Windows build.

python -I -B tests/test_openxr_loader.py
"""
import hashlib
import importlib.util
import io
import tempfile
import unittest
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location("openxr_loader", ROOT / "scripts" / "openxr_loader.py")
oxr = importlib.util.module_from_spec(spec)
spec.loader.exec_module(oxr)

DLL_BODY = b"Khronos's loader\n" * 400
LICENSE_BODY = b"Apache License 2.0\n" * 50


def make_zip(dll=DLL_BODY, license=LICENSE_BODY):
    out = io.BytesIO()
    with zipfile.ZipFile(out, "w") as z:
        z.writestr("x64/bin/openxr_loader.dll", dll)
        z.writestr("Win32/bin/openxr_loader.dll", b"32-bit, not taken")
        z.writestr("share/doc/openxr/LICENSE", license)
    return out.getvalue()


class OpenXrLoaderTest(unittest.TestCase):
    def setUp(self):
        self.saved = (oxr.FILES, oxr.ZIP_SIZE, oxr.ZIP_SHA256)
        self.zip = make_zip()
        oxr.ZIP_SIZE, oxr.ZIP_SHA256 = len(self.zip), hashlib.sha256(self.zip).hexdigest()
        oxr.FILES = [(oxr.DLL, "x64/bin/openxr_loader.dll", len(DLL_BODY), hashlib.sha256(DLL_BODY).hexdigest()),
                     (oxr.LICENSE_NAME, "share/doc/openxr/LICENSE", len(LICENSE_BODY), hashlib.sha256(LICENSE_BODY).hexdigest())]
        self.tmp = tempfile.TemporaryDirectory(prefix="openxr-loader-")
        self.dir = Path(self.tmp.name)
        self.asked, self.said = [], []

    def tearDown(self):
        oxr.FILES, oxr.ZIP_SIZE, oxr.ZIP_SHA256 = self.saved
        self.tmp.cleanup()

    def get(self, url):
        self.asked.append(url)
        return self.zip

    def test_fetch(self):
        folder = self.dir / "loader"
        oxr.fetch(str(folder), say=self.said.append, get=self.get)
        self.assertTrue(oxr.complete(str(folder)))
        self.assertEqual(self.asked, [oxr.URL])
        self.assertEqual((folder / oxr.DLL).read_bytes(), DLL_BODY)   # (the x64 one, not Win32's)
        oxr.fetch(str(folder), say=self.said.append, get=self.get)
        self.assertEqual(len(self.asked), 1)
        self.assertIn("already", self.said[-1])
        (folder / oxr.DLL).write_bytes(b"damaged")
        self.assertEqual(oxr.missing(str(folder)), [oxr.DLL])
        oxr.fetch(str(folder), say=self.said.append, get=self.get)
        self.assertEqual(len(self.asked), 2)
        self.assertTrue(oxr.complete(str(folder)))

    def test_another_zip_refused(self):
        folder = self.dir / "loader"
        self.zip = make_zip() + b"!"
        with self.assertRaises(ValueError):
            oxr.fetch(str(folder), say=self.said.append, get=self.get)
        self.assertFalse(folder.exists() and any(folder.iterdir()))

    def test_another_loader_refused(self):
        folder = self.dir / "loader"
        self.zip = make_zip(dll=b"not Khronos's")
        oxr.ZIP_SIZE, oxr.ZIP_SHA256 = len(self.zip), hashlib.sha256(self.zip).hexdigest()
        with self.assertRaises(ValueError):
            oxr.fetch(str(folder), say=self.said.append, get=self.get)
        self.assertFalse(folder.exists() and any(folder.iterdir()))

    def test_install(self):
        folder, game = self.dir / "loader", self.dir / "game"
        game.mkdir()
        oxr.fetch(str(folder), say=self.said.append, get=self.get)
        placed = oxr.install_runtime(str(folder), str(game))
        self.assertEqual(sorted(Path(p).name for p in placed), sorted([oxr.DLL, oxr.LICENSE_NAME]))
        self.assertEqual((game / oxr.DLL).read_bytes(), DLL_BODY)
        self.assertEqual((game / oxr.LICENSE_NAME).read_bytes(), LICENSE_BODY)
        oxr.install_runtime(str(folder), str(game))   # (again: the same files, nothing broken)
        self.assertEqual((game / oxr.DLL).read_bytes(), DLL_BODY)

    def test_pins_and_build(self):
        provenance = (ROOT / "third_party" / "openxr" / "PROVENANCE.md").read_text(encoding="utf-8")
        self.assertIn("release-%s" % oxr.VERSION, provenance)   # (the loader of the headers' release)
        self.assertTrue(self.saved[0][0][1].startswith("x64/"))
        self.assertTrue(oxr.URL.startswith("https://github.com/KhronosGroup/"))
        make_game = (ROOT / "nx2" / "make_game.py").read_text(encoding="utf-8")
        self.assertIn("place_openxr_loader(out, work)", make_game)
        # (fetched with the build's setup, never at the finish: tests/test_finish_*.py run the finish with no network)
        self.assertIn("fetch_openxr_loader(work)", make_game)
        place = make_game.split("def place_openxr_loader", 1)[1].split("\ndef ", 1)[0]
        self.assertNotIn("fetch(", place)
        # (the game opens the loader beside its exe by this name first)
        xr = (ROOT / "gpu" / "vk" / "vk_xr.cpp").read_text(encoding="utf-8")
        self.assertIn('"%s"' % oxr.DLL, xr)


if __name__ == "__main__":
    unittest.main()
