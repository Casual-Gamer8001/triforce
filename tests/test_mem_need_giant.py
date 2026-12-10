"""The memory gate counts a file with giant functions for what its compiler really takes (nx2/build.py mem_need).

Measured with HOOKSHOT_MEM_LOG on a build of v0.4.0 (clang 23.1.5): a chunk that is one 5 MB function took 6.2 GB and was
counted at 1.9; chunks holding functions of 2 to 3.6 MB took 3.1 and 3.7 GB, counted at 1.4 and 1.5; the hot pieces that
hold functions near 2 MB took 2.5 to 2.7 GB, counted at 1.5. Started beside the others on a PC without that much memory,
Windows pages and Linux stops the compiler. A function of GIANT_BYTES or more is now counted by the square of its size.

Authored files of the measured shapes (no game code): the estimate must cover what was measured, and must not grow for
the ordinary chunks, where it was right.

    python -I -B tests/test_mem_need_giant.py
"""
import importlib.util
import os
from pathlib import Path
import sys
import tempfile
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "nx2"))
sys.path.insert(0, str(ROOT / "third_party/a64-kit/tools"))
os.environ.setdefault("OOT_WORK", tempfile.gettempdir())
spec = importlib.util.spec_from_file_location("build_mem_need_giant", ROOT / "nx2/build.py")
build = importlib.util.module_from_spec(spec)
spec.loader.exec_module(build)

MB = 1 << 20


def lifted(folder, name, functions):
    """A file of lifted functions of these sizes (MB each), as the lift writes their heads"""
    path = os.path.join(folder, name)
    with open(path, "wb") as f:
        for i, size in enumerate(functions):
            head = b"\nvoid f_%08x(Ctx *__restrict A64_NOESC c) {\n" % (0x80000000 + i)
            f.write(head + b" " * (int(size * MB) - len(head) - 2) + b"}\n")
    return path


class GiantFunctions(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix="mem-need-")
        self.folder = self.temp.name
        build._giants = True   # (a PC short of memory: giants_counted, tested below)

    def tearDown(self):
        self.temp.cleanup()

    def need(self, name, functions):
        return build.mem_need(lifted(self.folder, name, functions))

    def test_the_measured_giants_are_covered(self):
        # (name, the functions' sizes as measured, what its compiler took, what it was counted at before)
        for name, functions, took, before in (
                ("code_023.c", [5.05] + [0.00005] * 1000, 6209, 1918),            # one function is the whole chunk
                ("code_023_1.c", [3.58] + [0.00002] * 1000, 3088, 1475),
                ("code_022_1.c", [2.91, 1.5, 0.9] + [0.004] * 240, 3707, 1443),
                ("code_021_1.c", [1.83, 1.6, 1.3] + [0.014] * 12, 2465, 1101)):
            got = self.need(name, functions)
            self.assertGreaterEqual(got, took - 250, "%s: counted %d MB, took %d" % (name, got, took))
            self.assertGreater(got, before, name)

    def test_a_hot_piece_with_functions_near_2_mb(self):
        self.assertGreaterEqual(self.need("code_hot_4.c", [1.96, 1.2, 0.6] + [0.0006] * 4200), 2730 - 250)
        # (and one without any: the flat count, as before)
        self.assertEqual(self.need("code_hot_2.c", [0.65, 0.5] + [0.003] * 3900), build.COMPILER_MB)

    def test_ordinary_chunks_are_counted_as_before(self):
        # (24 MB of functions under the giant size: 1.46 to 1.5 GB measured, counted 1.6 to 1.8 before and now)
        got = self.need("code_028.c", [0.31] + [0.0026] * 9300)
        self.assertTrue(1500 <= got <= 1800, got)
        got = self.need("code_015.c", [1.1, 0.9] + [0.0034] * 6350)   # (large functions, none a giant)
        self.assertTrue(1500 <= got <= 2100, got)

    def test_only_where_memory_is_short(self):
        # (with memory to spare the giants are counted as before: counting them in full there halved the compilers at once)
        said = __import__("io").StringIO()
        with __import__("contextlib").redirect_stdout(said):
            for free, env, want in ((21000, None, False), (9000, None, True), (None, None, False), (9000, "0", False), (64000, "1", True)):
                build._giants = None
                build.free_mb = lambda free=free: free
                if env is None:
                    os.environ.pop("HOOKSHOT_MEM_GIANT", None)
                else:
                    os.environ["HOOKSHOT_MEM_GIANT"] = env
                self.assertEqual(build.giants_counted(), want, (free, env))
                self.assertEqual(build.giants_counted(), want)   # (decided once)
        os.environ.pop("HOOKSHOT_MEM_GIANT", None)
        self.assertEqual(said.getvalue().count("the memory gate: giant functions"), 5)
        build._giants = False
        self.assertEqual(self.need("code_023.c", [5.05] + [0.00005] * 1000), int(400 + 50 * 5.1 + 250 * 5.05))
        self.assertEqual(self.need("code_hot_4.c", [1.96, 1.2, 0.6] + [0.0006] * 4200), build.COMPILER_MB)

    def test_the_other_files(self):
        self.assertEqual(build.mem_need(os.path.join(self.folder, "vk_draw.cpp")), 1000)
        self.assertEqual(build.mem_need(os.path.join(self.folder, "hos_main.c")), 400)


class CutGiants(unittest.TestCase):
    """((Triforce, 12-05, the AMD fixes package's docs/rust-launcher.md S3) a file compiled with its giants cut (HOOKSHOT_SPLIT_GIANTS, on by default)
    is counted by what such files took: measured with HOOKSHOT_MEM_LOG on a cold build of v0.9.2 (clang 23, Windows), they
    took 60 to 62 MB per MB of C, counted 350 MB over at the median before. Where memory is short, and for a file with a
    giant left whole, as before."""

    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix="mem-need-cut-")
        self.folder = self.temp.name
        build._giants = False   # (memory not short: giants_counted)

    def tearDown(self):
        self.temp.cleanup()
        build._giants = None

    def cut_copy(self, path, cut_giants):
        """The copy split_giants.compile_copy writes: the pieces s_<addr>_<n> of each giant cut"""
        copy = path[:-2] + ".split.c"
        with open(path, "rb") as f, open(copy, "wb") as out:
            out.write(f.read())
            for g in cut_giants:
                out.write(b"static __attribute__((noinline)) s_%x_CC uintptr_t s_%x_0(s_%x_ARGS) {}\n" % (g, g, g))
        return copy

    def test_the_measured_files_are_covered(self):
        # (name, the functions' sizes in MB, what its compiler took; the count before was 1.05 to 1.85 GB)
        now, then = 0, 0
        for name, functions, took in (
                ("code_026.c", [0.17] + [0.0026] * 9400, 1493),          # (24.6 MB, no function past MIN_KB)
                ("code_039.c", [0.17] + [0.0026] * 9240, 1493),
                ("code_022.c", [0.23] + [0.0026] * 6100, 989),
                ("code_051.c", [0.15] + [0.0026] * 4170, 670),
                ("code_023.c", [0.27] + [0.0025] * 9580, 1513),          # (24.2 MB, one giant of 0.27 MB cut)
                ("code_002.c", [0.5, 0.3, 0.3] + [0.0026] * 9780, 1543),
                ("code_020.c", [1.38, 1.2, 1.0, 0.9] + [0.0026] * 2160, 1173),   # (10.1 MB, mostly giants)
                ("code_019.c", [1.41, 1.3, 1.2, 1.1, 0.99], 1017),
                ("code_hot_0.c", [1.85, 1.0, 0.6] + [0.0024] * 4950, 1053),
                ("code_hot_4.c", [0.41, 0.3] + [0.0026] * 6200, 1024)):
            path = lifted(self.folder, name, functions)
            giants = [0x80000000 + i for i, s in enumerate(functions) if s * MB >= 256 << 10]
            got = build.mem_need(path, self.cut_copy(path, giants) if giants else path)
            self.assertGreaterEqual(got, took, "%s: counted %d MB, took %d" % (name, got, took))
            self.assertEqual(got, int(max(100 + 62 * os.path.getsize(path) / MB, 1200 if giants or "hot" in name else 0)), name)
            now, then = now + got, then + build.mem_need(path)   # (without the cut: as before)
        self.assertLess(now, then - 1000, "the gate counts these %d MB lower in all" % (then - now))

    def test_as_before_where_a_giant_is_left_whole_or_memory_is_short(self):
        path = lifted(self.folder, "code_011.c", [2.45, 0.3] + [0.0026] * 1600)
        before = build.mem_need(path)
        self.assertEqual(build.mem_need(path, path), before, "no giant cut (the file itself compiled)")
        self.assertEqual(build.mem_need(path, self.cut_copy(path, [0x80000000])), before, "one of the two giants left whole")
        self.assertLess(build.mem_need(path, self.cut_copy(path, [0x80000000, 0x80000001])), before, "both cut")
        build._giants = True
        self.assertEqual(build.mem_need(path, self.cut_copy(path, [0x80000000, 0x80000001])), build.mem_need(path),
                         "memory short: as before, the giants counted by the square of their size")
        build._giants = False
        self.assertEqual(build.mem_need(os.path.join(self.folder, "hos_main.c"), "hos_main.c"), 400)

    def test_compile_one_counts_what_the_compiler_is_given(self):
        import split_giants
        path = lifted(self.folder, "code_019.c", [1.41, 1.3] + [0.0026] * 300)
        obj = os.path.join(self.folder, "code_019.o")
        asked, entered, ran = [], [], []

        class Gate:
            def enter(self, src, need=None):
                entered.append((src, need))
                return "lease"

            def started(self, lease, proc):
                pass

            def leave(self, lease):
                pass

        class Child:
            returncode = 0

            def __init__(self, args, **kw):
                self.args = args
                ran.append(args)
                with open(args[-1], "wb") as f:
                    f.write(b"(object)")

            def poll(self):
                return 0

            def __enter__(self):
                return self

            def __exit__(self, *a):
                return False

            def communicate(self):
                return "", ""

        real = build.mem_need
        said = __import__("io").StringIO()
        flag = split_giants.flag(split_giants.PIECE_KB)
        with mock.patch.object(build, "GATE", Gate()), mock.patch.object(build, "MEM_LOG", True), \
                mock.patch.object(build, "mem_need", lambda src, cut=None: asked.append((src, cut)) or real(src, cut)), \
                mock.patch.object(build.subprocess, "Popen", Child), mock.patch.object(build, "no_throttle", lambda h: None), \
                mock.patch.object(build, "cache_put", lambda o, k: None), mock.patch.object(build, "rss_mb", lambda p: 0), \
                mock.patch.object(split_giants, "compile_copy", lambda src, obj, fl: self.cut_copy(src, [0x80000000, 0x80000001])), \
                __import__("contextlib").redirect_stdout(said):
            build.PLANNED[(path, obj)] = "1" * 40
            self.assertEqual(build.compile_one(("cc", path, obj, ["-O1", flag], b""))[2], None)
            copy = obj[:-2] + ".split.c"
            self.assertEqual(asked, [(path, copy)])
            self.assertEqual(ran[0][-4:], ["-c", copy, "-o", obj])
            self.assertEqual(entered, [(path, int(max(100 + 62 * os.path.getsize(path) / MB, 1200)))])
            self.assertIn("@@mem code_019.c 0 %d " % entered[0][1], said.getvalue())
            self.assertFalse(os.path.exists(copy), "the copy removed after the compile")
            os.remove(obj)
            os.remove(obj + ".sha1")
            del asked[:], entered[:]
            build.PLANNED[(path, obj)] = "2" * 40
            build.compile_one(("cc", path, obj, ["-O1"], b""))   # (no cut: the whole file's need, as before)
            self.assertEqual(asked, [(path, None)])
            self.assertEqual(entered, [(path, real(path))])


if __name__ == "__main__":
    unittest.main()
