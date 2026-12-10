"""The player's romfs folder mirrored into the game folder (nx2/make_game.py mirror_romfs, the AMD fixes package's docs/rust-launcher.md S2). Game-free.

  - with triforce-tool (HOOKSHOT_NATIVE_TOOL names it: make_game.native_tool): its mirror, on the build's jobs, its
    "progress" lines moved onto the read's bar and not printed; beside the lift (beside=True) below the lift's priority and
    with no progress of its own; a failure named "triforce-tool mirror";
  - without it, switched off ("0") or not there: link_or_copy, as before, its bar moved only when not beside the lift;
  - a .nup is never given to the tool: nup.py unpacks it, measured faster under Windows Defender (S1).

    python -I -B tests/test_romfs_mirror.py
"""
import contextlib
import importlib.util
import io
import os
import sys
import tempfile
import unittest
from unittest import mock

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "nx2"))
spec = importlib.util.spec_from_file_location("make_game_under_test", os.path.join(ROOT, "nx2", "make_game.py"))
make_game = importlib.util.module_from_spec(spec)
spec.loader.exec_module(make_game)


class Mirror(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(prefix="romfs-mirror-")
        self.addCleanup(self.tmp.cleanup)
        self.src = os.path.join(self.tmp.name, "romfs")
        os.makedirs(os.path.join(self.src, "Model"))
        with open(os.path.join(self.src, "Model", "a.bfres.zs"), "wb") as f:
            f.write(b"(zstd)")
        self.dst = os.path.join(self.tmp.name, "game", "romfs")
        self.tool = os.path.join(self.tmp.name, "triforce-tool.exe")
        with open(self.tool, "wb"):
            pass

    def mirror(self, beside=False, tool=None):
        calls, said = [], []

        def run(cmd, on_line=None, show=None, name=None, **kw):
            calls.append((cmd, name))
            for line in ("progress 0.000", "progress 0.500", "a line of its own", "progress 1.000"):
                shown = show(line)
                self.assertEqual(shown, None if line.startswith("progress ") else line)
                on_line(line)
        env = {"HOOKSHOT_NATIVE_TOOL": tool} if tool is not None else {}
        with mock.patch.dict(os.environ, env), mock.patch.object(make_game, "run", side_effect=run), \
                mock.patch.object(make_game, "say", side_effect=lambda *w: said.append(w)):
            if tool is None:
                os.environ.pop("HOOKSHOT_NATIVE_TOOL", None)
            make_game.mirror_romfs(self.src, self.dst, 12, beside=beside)
        return calls, said

    def test_the_tool_mirrors_with_the_builds_jobs(self):
        calls, said = self.mirror(tool=self.tool)
        (cmd, name), = calls
        self.assertEqual(cmd[:2], [self.tool, "mirror"])
        self.assertEqual(cmd[2:4], [make_game.long_path(self.src), make_game.long_path(self.dst)])
        self.assertEqual(cmd[cmd.index("--jobs") + 1], "12")
        self.assertIn("--progress", cmd)
        self.assertNotIn("--background", cmd)
        self.assertEqual(name, "triforce-tool mirror")
        self.assertEqual(said, [("progress", "0.000"), ("progress", "0.500"), ("progress", "1.000")])

    def test_beside_the_lift_no_bar_and_a_lower_priority(self):
        calls, said = self.mirror(beside=True, tool=self.tool)
        (cmd, _), = calls
        self.assertIn("--background", cmd)
        self.assertNotIn("--progress", cmd)
        self.assertEqual(said, [])

    def test_without_the_tool_link_or_copy(self):
        for tool in (None, "0", os.path.join(self.tmp.name, "not-there.exe")):
            for beside in (False, True):
                with self.subTest(tool=tool, beside=beside):
                    calls, said = self.mirror(beside=beside, tool=tool)
                    self.assertEqual(calls, [])
                    with open(os.path.join(self.dst, "Model", "a.bfres.zs"), "rb") as f:
                        self.assertEqual(f.read(), b"(zstd)")
                    self.assertTrue(os.path.samefile(os.path.join(self.src, "Model", "a.bfres.zs"),
                                                     os.path.join(self.dst, "Model", "a.bfres.zs")))
                    self.assertEqual(bool(said), not beside, "the read's bar moved beside the lift")

    def test_a_package_is_not_given_to_the_tool(self):
        with open(os.path.join(ROOT, "nx2", "make_game.py"), encoding="utf-8") as f:
            src = f.read()
        body = src[src.index("def main("):]
        nup = body[body.index("    elif a.nup:"):body.index("\n    else:\n        check_cache_paths(out, (kept, romfs))")]
        self.assertNotIn("native_tool()", nup)
        self.assertIn('extract = PY + ["nx2/nup.py", a.nup, "--extract", game]', nup)

    def test_a_failure_is_named(self):
        with contextlib.redirect_stdout(io.StringIO()) as out, self.assertRaises(SystemExit):
            make_game.run([sys.executable, "-c", "import sys; print('OSError: [WinError 5] Access is denied'); sys.exit(1)"],
                          name="triforce-tool mirror")
        self.assertIn("triforce-tool mirror stopped (exit status 1): OSError: [WinError 5] Access is denied", out.getvalue())


if __name__ == "__main__":
    unittest.main()
