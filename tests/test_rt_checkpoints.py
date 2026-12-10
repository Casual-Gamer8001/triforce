"""RX_VK_CHECKPOINTS names the ray tracing work in a lost device's report (gpu/vk/vk_rt_*.cpp, gpu/vk/vk_draw.cpp).

With RX_VK_CHECKPOINTS=1 the renderer sets a marker before each draw and dispatch it records through checkpoint(), and
before the memory, upload and upscaler work that calls checkpoint_mark(); when the device is lost, the report's "RUNNING
after" line names the last marker whose earlier work all finished. The ray tracing work recorded no marker: an RX 9070 XT
lost the device with "mirror syncs' pass" as the last finished marker and nothing after it, so the report could not tell
that pass from the bottom levels' build recorded right after it, nor from any ray tracing pass.

From the text of every gpu/vk/vk_rt_*.cpp (comments left out): each call that records GPU work there, vkCmdDispatch,
vkCmdDispatchIndirect, as_build (the acceleration structures' builds) and mm_build (the micromaps'), has a marker of its
own in front of it: an rt_mark(cmd, "<a string literal>") or a checkpoint_mark(cmd, <key>, '<kind>') in the same block,
after the block's { and after the GPU work recorded before it, on the same command buffer. A build records into the
command buffer itself, after the ::mkwvk::rec::boundary that hands it what the thread recorded through vk_work.h (the
marker among it), so a build's marker is before that boundary: after it, it would land in the command buffer after the
build.

Then, compiled (Triforce's report: gpu/vk/checkpoint_kinds.h and vk_draw.cpp checkpoint_what, cut out as they are, over a
stand-in ring): every kind letter the ray tracing sources set names an "rt ..." kind, not "?", and with no letter of the
renderer's other markers (M, the menu's; O, the upscaler's output pass); every rt_mark name (rt_mark out of vk_rt.h,
checkpoint_name_mark out of vk_draw.cpp) is a kind R marker whose report line names the pass in full. And a ring entry read
while a thread writes it (a watchdog's report while the recording goes on), kind R over another marker's key: the line is
still written whole (an R marker's key is an index into the names, never read as a pointer).

python -I -B tests/test_rt_checkpoints.py [--cxx g++]
"""
import argparse
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parent))   # (tests/srccut.py: python -I leaves this folder off the path)
from srccut import block, between   # noqa: E402

RUN_ALL_ARGS = ["--cxx", "{cxx}"]

ROOT = Path(__file__).resolve().parents[1]
VK = ROOT / "gpu" / "vk"
DRAW = VK / "vk_draw.cpp"
RT_H = VK / "vk_rt.h"

WORK = re.compile(r"\b(vkCmdDispatchIndirect|vkCmdDispatch|as_build|mm_build)\s*\(")
MARK = re.compile(r"\b(rt_mark|checkpoint_mark)\s*\(")
BOUNDARY = re.compile(r"\brec::boundary\s*\(")


def blank(text):
    """The text with its comments as spaces, and a copy with string and character literals' insides blanked too (for
    the braces): both the same length, line for line"""
    code, bare = [], []
    i, n = 0, len(text)
    while i < n:
        c = text[i]
        if text.startswith("//", i):
            j = text.find("\n", i)
            j = n if j < 0 else j
            code.append(" " * (j - i)), bare.append(" " * (j - i))
            i = j
        elif text.startswith("/*", i):
            j = text.find("*/", i + 2)
            j = n if j < 0 else j + 2
            gap = "".join("\n" if ch == "\n" else " " for ch in text[i:j])
            code.append(gap), bare.append(gap)
            i = j
        elif c in "\"'":
            j = i + 1
            while j < n and text[j] != c:
                j += 2 if text[j] == "\\" else 1
            j += 1
            code.append(text[i:j]), bare.append(c + " " * (j - i - 2) + c)
            i = j
        else:
            code.append(c), bare.append(c)
            i += 1
    return "".join(code), "".join(bare)


def args_of(code, open_paren):
    """The top-level arguments of the call whose ( is at open_paren"""
    depth, start, out = 0, open_paren + 1, []
    for j in range(open_paren, len(code)):
        ch = code[j]
        if ch in "([{":
            depth += 1
        elif ch in ")]}":
            depth -= 1
            if depth == 0:
                out.append(code[start:j].strip())
                return out
        elif ch == "," and depth == 1:
            out.append(code[start:j].strip())
            start = j + 1
    return out


def enclosing_brace(bare, at):
    """Where the innermost { that holds position at opens"""
    stack = []
    for j in range(at):
        if bare[j] == "{":
            stack.append(j)
        elif bare[j] == "}" and stack:
            stack.pop()
    return stack[-1] if stack else 0


LITERAL = re.compile(r'"[^"\\]*"')


def forwarded(code, bare, margs, brace):
    """A helper's rt_mark(cmd, what), what its const char (&what)[N] parameter: what every call of the helper in the file
    passes there (None when the name is not such a parameter, or the helper has no call)"""
    if len(margs) != 1 or not re.fullmatch(r"[A-Za-z_]\w*", margs[0]):
        return None
    head = bare[max(0, bare.rfind(";", 0, brace), bare.rfind("}", 0, brace)) + 1:brace]
    sig = re.search(r"(\w+)\s*\(([^()]*\(&\s*" + margs[0] + r"\s*\)[^()]*)\)\s*(?:const\s*)?$", head)
    if not sig:
        return None
    params = [p.strip() for p in sig.group(2).split(",")]
    at = next(i for i, p in enumerate(params) if re.search(r"\(&\s*" + margs[0] + r"\s*\)", p))
    passed = []
    for call in re.finditer(r"(?:\.|->)" + sig.group(1) + r"\s*\(", bare):
        a = args_of(code, call.end() - 1)
        passed.append(a[at] if at < len(a) else "")
    return passed or None


def text_checks(files):
    """Each GPU-work call's marker, as the docstring says; and what the markers are: kind letters and rt_mark names"""
    errors, kinds, names = [], set(), []
    for path in files:
        code, bare = blank(path.read_text(encoding="utf-8"))
        line = lambda at: code.count("\n", 0, at) + 1
        work = [m for m in WORK.finditer(bare)]
        for k, m in enumerate(work):
            what = m.group(1)
            where = f"{path.name}:{line(m.start())}: {what}"
            start = max(enclosing_brace(bare, m.start()), work[k - 1].end() if k else 0)
            marks = [x for x in MARK.finditer(bare, start, m.start())]
            if not marks:
                errors.append(f"{where} has no marker in front of it (rt_mark or checkpoint_mark, in its block, after the "
                              "GPU work before it): a lost device's report cannot name it")
                continue
            mark = marks[-1]
            margs = args_of(code, mark.end() - 1)
            wargs = args_of(code, m.end() - 1)
            if not margs or not wargs or margs[0] != wargs[0]:
                errors.append(f"{where}: its marker is on {margs[:1]}, the work on {wargs[:1]}: not the same command buffer")
            if mark.group(1) == "rt_mark":
                passed = forwarded(code, bare, margs[1:], enclosing_brace(bare, mark.start())) if len(margs) == 2 else None
                if len(margs) == 2 and LITERAL.fullmatch(margs[1]):
                    names.append(margs[1])
                elif passed and all(LITERAL.fullmatch(a) for a in passed):
                    names.extend(passed)
                else:
                    errors.append(f"{where}: rt_mark's name is not a string literal ({margs[1:]}, or what its helper's "
                                  f"callers pass: {passed}): the report reads it after the frame that set it")
            else:
                if len(margs) != 3 or not re.fullmatch(r"'.'", margs[2]):
                    errors.append(f"{where}: checkpoint_mark's kind is not a character literal ({margs[2:]})")
                else:
                    kinds.add(margs[2][1])
            if what in ("as_build", "mm_build"):
                bounds = [b for b in BOUNDARY.finditer(bare, mark.end(), m.start())]
                if not bounds:
                    errors.append(f"{where}: no ::mkwvk::rec::boundary between its marker and it: the marker, recorded "
                                  "through vk_work.h, would reach the command buffer after the build")
    return errors, sorted(kinds), list(dict.fromkeys(names))


FIXTURE = r"""
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>
#include "checkpoint_kinds.h"

typedef struct VkCommandBuffer_T* VkCommandBuffer;
static VkCommandBuffer const CMD = reinterpret_cast<VkCommandBuffer>(uintptr_t{0x1000});

namespace mkwvk {
struct Checkpoint { uint64_t prog; uint64_t frame; uint32_t seq; char kind; uint32_t grid[3]; };
static std::vector<Checkpoint> ring;   // (the stand-in ring: the markers set, in order)
static bool checkpoints_on() { return true; }
static void checkpoint_mark(VkCommandBuffer, uint64_t key, char kind) { ring.push_back({key, 7, (uint32_t)ring.size() + 1, kind, {0, 0, 0}}); }
namespace {
@KIND@
}   // namespace
@NAME_MARK@
namespace rt {
@RT_MARK@
}   // namespace rt
}   // namespace mkwvk

using namespace mkwvk;

// (the marker under test as the source sets it: its line names want, and never "?")
static int check(const char* label, const char* want, void (*mark)()) {
    ring.clear();
    mark();
    if (ring.size() != 1) return std::fprintf(stderr, "%s: %zu markers set, wanted 1\n", label, ring.size()), 1;
    const std::string line = checkpoint_what(ring[0]);
    if (line.find(want) == std::string::npos || line.find('?') != std::string::npos)
        return std::fprintf(stderr, "%s: the report says '%s', wanted it to name '%s'\n", label, line.c_str(), want), 1;
    return 0;
}

// (a torn entry: kind R with keys a pass's marker never has: the line is written whole)
static int torn() {
    const uint64_t keys[] = {0x2222, 0xdeadbeef00ull, 0x1, ~0ull};
    for (const uint64_t key : keys) {
        const Checkpoint k{key, 7, 1, 'R', {0, 0, 0}};
        const std::string line = checkpoint_what(k);
        if (line.find("rt pass") == std::string::npos)
            return std::fprintf(stderr, "a torn entry (kind R, key %016llx): '%s'\n", (unsigned long long)key, line.c_str()), 1;
    }
    return 0;
}

@CASES@

int main() {
    int bad = torn();
@CALLS@
    return bad ? 1 : 0;
}
"""


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cxx", default=os.environ.get("CXX") or shutil.which("g++") or shutil.which("clang++") or "g++")
    args = parser.parse_args()
    files = sorted(VK.glob("vk_rt_*.cpp"))
    errors, kinds, names = text_checks(files)
    draw = DRAW.read_text(encoding="utf-8")
    rt_h = RT_H.read_text(encoding="utf-8")
    cases, calls = [], []
    for k in kinds:
        if k in "MO":   # ((Triforce) the menu's and the upscaler's output pass's letters: an rt marker of either reads as theirs)
            errors.append(f"kind '{k}': a letter the renderer's other markers have (checkpoint_kinds.h)")
        cases.append(f"static void mark_{ord(k)}() {{ checkpoint_mark(CMD, 0x3, '{k}'); }}")
        calls.append(f'    bad |= check("kind \'{k}\'", "rt ", mark_{ord(k)});')
    for i, name in enumerate(names):
        cases.append(f"static void name_{i}() {{ rt::rt_mark(CMD, {name}); }}")
        calls.append(f'    bad |= check({name}, {name}, name_{i});')
    rt_mark = name_mark = ""
    if names:
        rt_mark = block(rt_h, "template <size_t N> inline void rt_mark(")
        if "checkpoint_name_mark" in rt_mark:
            name_mark = block(draw, "void checkpoint_name_mark(VkCommandBuffer cmd, const char* name) {")
    fixture = (FIXTURE.replace("@KIND@", between(draw, "const char* checkpoint_kind(char c) {", "thread_local uint64_t fallback_payload_address"))
               .replace("@NAME_MARK@", name_mark)
               .replace("@RT_MARK@", rt_mark)
               .replace("@CASES@", "\n".join(cases))
               .replace("@CALLS@", "\n".join(calls)))
    with tempfile.TemporaryDirectory() as tmp:
        src = Path(tmp) / "rt_checkpoints.cpp"
        exe = Path(tmp) / "rt_checkpoints.exe"
        src.write_text(fixture, encoding="utf-8")
        subprocess.run([args.cxx, "-std=c++20", "-O1", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function", "-I", str(VK),
                        str(src), "-o", str(exe)], check=True)
        run = subprocess.run([str(exe)], capture_output=True, text=True)
        if run.returncode:
            errors.append("the report: " + (run.stderr.strip() or f"exit {run.returncode}"))
    if errors:
        for e in errors:
            print("FAIL:", e)
        raise SystemExit(1)
    print(f"PASS: every dispatch and build in {len(files)} vk_rt_*.cpp files has a marker of its own in front of it "
          f"(builds' before their boundary), and a lost device's report names each: kinds {''.join(kinds)}, "
          f"{len(names)} rt_mark names")


if __name__ == "__main__":
    main()
