"""The Windows early read of NVIDIA DLSS frame generation (gpu/vk/vk_dlssg.cpp, before the menu loads) and the game's benchmark
record (host/hos_bench.c). The parse is plain (gpu/vk/merged_rows.h fg_file_read, fg_dlss_asked) and compiled here on a converted
file, an older DLSS 3x file, an older Triforce 4x file, with RX_VK_DLSSG set and with a long line; the two sources are read as
text: the early read goes through those functions and the record names the two new keys and the old ones. Each text check is
run on a copy with the call taken out, which must fail.

python -I -B tests/test_framegen_early_read.py [--cxx g++]
"""
import argparse
import re
import subprocess
import tempfile
from pathlib import Path

RUN_ALL_ARGS = ["--cxx", "g++"]

ROOT = Path(__file__).resolve().parents[1]

FIXTURE = r"""
#include <cstdio>
#include <string>
#include "@ROOT@/gpu/vk/merged_rows.h"
namespace mr = mkwvk::merged_rows;

static int failures = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); failures++; } } while (0)

static int asked(const std::string& text, const char* env) {
    FILE* f = std::tmpfile();
    std::fputs(text.c_str(), f);
    std::rewind(f);
    mr::FgFile file;
    mr::fg_file_read(f, file);
    std::fclose(f);
    return mr::fg_dlss_asked(env, file);
}

int main() {
    /* a converted file: the method and the multiplier */
    CHECK(asked("frame_generation_method=4\nframe_generation_multiplier=3\noptions_version=12\n", nullptr) == 3);
    CHECK(asked("frame_generation_method=4\nframe_generation_multiplier=1\noptions_version=12\n", nullptr) == 2);   /* Auto: 2x */
    CHECK(asked("frame_generation_method=4\nframe_generation_multiplier=8\noptions_version=12\n", nullptr) == 4);   /* clamped */
    CHECK(asked("frame_generation_method=4\noptions_version=12\n", nullptr) == 2);
    CHECK(asked("frame_generation_method=2\nframe_generation_multiplier=3\noptions_version=12\n", nullptr) == 0);
    CHECK(asked("frame_generation_multiplier=3\noptions_version=12\n", nullptr) == 0);   /* no method: Off */
    /* a converted file wins over leftover old keys */
    CHECK(asked("frame_generation_method=1\nframe_generation_multiplier=2\ndlss_frame_generation=2\n", nullptr) == 0);
    /* an older file: DLSS 3x (dlss_frame_generation=2); Triforce 4x; nothing */
    CHECK(asked("frame_generation=0\ndlss_frame_generation=2\noptions_version=11\n", nullptr) == 3);
    CHECK(asked("dlss_frame_generation=3\nframe_generation=4\n", nullptr) == 4);
    CHECK(asked("frame_generation=4\nframe_generation_by=0\ndlss_frame_generation=0\noptions_version=11\n", nullptr) == 0);
    CHECK(asked("frame_generation=4\nframe_generation_by=1\n", nullptr) == 0);
    CHECK(asked("", nullptr) == 0);
    /* RX_VK_DLSSG is the multiplier itself and wins over the file */
    CHECK(asked("frame_generation_method=0\n", "3") == 3);
    CHECK(asked("frame_generation_method=4\nframe_generation_multiplier=4\n", "0") == 0);
    CHECK(asked("frame_generation_method=4\nframe_generation_multiplier=4\n", "") == 4);   /* empty: not set */
    CHECK(asked("", "9") == 4);
    CHECK(asked("", "1") == 0);
    /* a line longer than the buffer neither joins its tail to the next line nor hides a key after it */
    std::string longline = "note=" + std::string(1000, 'x') + "\nframe_generation_method=4\nframe_generation_multiplier=3\n";
    CHECK(asked(longline, nullptr) == 3);
    std::string tail = "note=" + std::string(300, 'x') + "frame_generation_method=4\n";
    CHECK(asked(tail, nullptr) == 0);
    /* a line that fills the buffer exactly: its tail, a real key, starts at the boundary and is not a line */
    std::string edge = "note=" + std::string(250, 'x') + "frame_generation_method=4\n";
    CHECK(asked(edge, nullptr) == 0);
    CHECK(asked("note=" + std::string(250, 'x') + "\nframe_generation_method=4\n", nullptr) == 2);   /* the same line with its newline in the next read: the key after it is a line */
    /* Windows line ends, no final newline */
    CHECK(asked("frame_generation_method=4\r\nframe_generation_multiplier=3", nullptr) == 3);
    std::printf(failures ? "FAILED\n" : "PASS: early read rules\n");
    return failures != 0;
}
"""


def definition(text, head):
    found = re.search(re.escape(head) + r"[^;{]*\{", text)
    if not found:
        raise SystemExit("FAIL: no definition of " + head)
    depth, at = 0, found.end() - 1
    for j in range(at, len(text)):
        depth += text[j] == "{"
        depth -= text[j] == "}"
        if depth == 0:
            return text[at:j + 1]
    raise SystemExit("FAIL: no end for " + head)


def early_problems(dlssg):
    bad = []
    ini = definition(dlssg, " ini_value()")
    asked = definition(dlssg, "int asked()")
    if "merged_rows::fg_file_read(" not in ini:
        bad.append("the early read does not parse the file with fg_file_read")
    if "dlss_frame_generation=" in dlssg:
        bad.append("the early read still looks for dlss_frame_generation= itself")
    if "merged_rows::fg_dlss_asked(" not in asked + ini:
        bad.append("asked does not take its value from fg_dlss_asked")
    env = re.search(r"(\w+)\s*=\s*getenv\(\"RX_VK_DLSSG\"\)", asked)
    if not env:
        bad.append("asked does not read RX_VK_DLSSG")
    elif not re.search(r"fg_dlss_asked\(\s*" + env.group(1) + r"\s*,", asked):
        bad.append("the RX_VK_DLSSG value is not the first argument of fg_dlss_asked")
    if "ini_value()" not in asked:
        bad.append("asked does not read the options file")
    return bad


def bench_problems(bench):
    keys = definition(bench, "static void json_settings(FILE *out)")
    bad = []
    for new in ('"frame_generation_method"', '"frame_generation_multiplier"'):
        if new not in keys:
            bad.append("the benchmark record does not list " + new)
    # (a file not yet saved by this version has only the old keys, and the record shows what the file holds)
    for old in ('"frame_generation"', '"frame_generation_by"', '"dlss_frame_generation"'):
        if old not in keys:
            bad.append("the benchmark record does not list " + old)
    return bad


def source_checks():
    dlssg = (ROOT / "gpu" / "vk" / "vk_dlssg.cpp").read_text(encoding="utf-8")
    bench = (ROOT / "host" / "hos_bench.c").read_text(encoding="utf-8")
    problems = early_problems(dlssg) + bench_problems(bench)
    if problems:
        raise SystemExit("FAIL: " + "; ".join(problems))
    for old, new in (("merged_rows::fg_file_read(", "merged_rows::other_read("),
                     ("merged_rows::fg_dlss_asked(", "merged_rows::other_asked("),
                     ("RX_VK_DLSSG", "RX_VK_OTHER")):
        if old not in dlssg:
            raise SystemExit("FAIL: %r is not in vk_dlssg.cpp, the negative case is stale" % old)
        if not early_problems(dlssg.replace(old, new)):
            raise SystemExit("FAIL: the early read check does not notice %r taken out" % old)
    if not early_problems(dlssg + '\nstatic const char* k = "dlss_frame_generation=";'):
        raise SystemExit("FAIL: the early read check does not notice the old key back")
    for key in ('"frame_generation_method"', '"frame_generation_multiplier"'):
        if not bench_problems(bench.replace(key, '"other"')):
            raise SystemExit("FAIL: the record check does not notice %s taken out" % key)
    for old in ('"frame_generation"', '"frame_generation_by"', '"dlss_frame_generation"'):
        if not bench_problems(bench.replace(old + ",", "", 1)):
            raise SystemExit("FAIL: the record check does not notice %s taken out" % old)
    if not early_problems(dlssg.replace("fg_dlss_asked(e,", "fg_dlss_asked(nullptr,")):
        raise SystemExit("FAIL: the early read check does not notice RX_VK_DLSSG not reaching fg_dlss_asked")
    print("PASS: the early read and the benchmark record are wired to the new keys, and the checks bite")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cxx", default="g++")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="framegen-early-read-") as tmp:
        tmp = Path(tmp)
        src, exe = tmp / "rules.cpp", tmp / "rules.exe"
        src.write_text(FIXTURE.replace("@ROOT@", ROOT.as_posix()), encoding="utf-8")
        subprocess.run([args.cxx, "-std=c++20", "-Wall", "-Wextra", "-Werror", str(src), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)
    source_checks()


if __name__ == "__main__":
    main()
