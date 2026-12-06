"""The program keys (vk_shader.cpp hash_bytes, code_key, written_types, graphics_key) against fixed values.

The hookshot's aiming laser is picked by its programs' graphics keys (the lists in gpu/vk/vk_fg_blended.h). A change to how a program
key is made moves EVERY key, so the laser's list there stops matching and the laser draws as it did before (nothing else changes).
When this test fails, the key function changed: update the list in vk_fg_blended.h from the per-draw log
(RX_VK_FG_BLENDED_MOTION_LOG=1 while aiming), then the constants here.

The function texts are taken from vk_shader.cpp as they are and compiled with stand-ins for the program header and the code
object (vk_shader.cpp cannot be compiled alone). The stand-ins decide only what the header says is read and written.

python -I -B tests/test_program_keys.py [--cxx g++]
"""
import argparse
import re
import subprocess
import sys
import tempfile
from pathlib import Path

RUN_ALL_ARGS = ["--cxx", "{cxx}"]

ROOT = Path(__file__).resolve().parents[1]

# the values for the fixed inputs in C_MAIN, worked out by another route (the same FNV-1a variant in Python)
EXPECT_CODE_KEY = "0xb9d5c358cbe88ffd"
EXPECT_GRAPHICS_KEY = "0xd7554a048c8a5a08"
EXPECT_GRAPHICS_KEY_NO_FS = "0xeed9c94a608f8adf"

PRELUDE = r'''
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
namespace Shader {
enum class AttributeType : uint8_t { Float, SignedInt, UnsignedInt, SignedScaled, UnsignedScaled, Disabled };
struct ProgramHeader {
    struct { uint32_t mask; bool HasOutputComponents(int i) const { return (mask >> i) & 1; } } ps;
    struct { uint32_t mask; std::array<bool, 4> InputGeneric(size_t i) const {
        const bool r = (mask >> i) & 1;
        return {r, false, false, false};
    } } vtg;
};
}
constexpr uint32_t kControlSize = 0xd8;
struct Code { uint64_t key = 0; uint8_t sph[sizeof(Shader::ProgramHeader)]{}; };
Shader::AttributeType attribute_type_of(uint32_t v) { return (Shader::AttributeType)(v % 6); }
const Shader::ProgramHeader& header_of(const Code& c) { return *reinterpret_cast<const Shader::ProgramHeader*>(c.sph); }
'''

C_MAIN = r'''
int main() {
    uint8_t ctl[kControlSize], area[40];
    for (size_t i = 0; i < sizeof ctl; i++) ctl[i] = (uint8_t)(i * 7 + 3);
    for (size_t i = 0; i < sizeof area; i++) area[i] = (uint8_t)(i * 13 + 5);
    printf("%%016llx\n", (unsigned long long)code_key(ctl, area, 40));
    Code vs, fs;
    vs.key = 0x1122334455667788ull;
    fs.key = 0x99aabbccddeeff00ull;
    Shader::ProgramHeader h{};
    h.vtg.mask = 0x0005;   // generic inputs 0 and 2 are read
    h.ps.mask = 0x03;      // colour outputs 0 and 1 are written
    std::memcpy(vs.sph, &h, sizeof h);
    std::memcpy(fs.sph, &h, sizeof h);
    uint32_t vattr[16];
    for (int i = 0; i < 16; i++) vattr[i] = (uint32_t)(i * 5 + 1);
    const uint8_t color_types[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    printf("%%016llx\n", (unsigned long long)graphics_key(vs, &fs, vattr, color_types));
    printf("%%016llx\n", (unsigned long long)graphics_key(vs, nullptr, vattr, color_types));
    return 0;
}
'''


def function_text(source, signature):
    start = source.index(signature)
    end = source.index("\n}\n", start) + 3
    return source[start:end]


def program(source):
    parts = [function_text(source, s) for s in (
        "uint64_t hash_bytes(", "uint64_t code_key(", "void written_types(", "uint64_t graphics_key(")]
    return PRELUDE + "\n".join(parts) + C_MAIN.replace("%%", "%")


def run(cxx, source):
    with tempfile.TemporaryDirectory() as tmp:
        src = Path(tmp) / "k.cpp"
        exe = Path(tmp) / "k"
        src.write_text(program(source))
        c = subprocess.run([cxx, "-std=c++17", "-o", str(exe), str(src)], capture_output=True, text=True)
        if c.returncode:
            raise SystemExit("FAIL: the key functions do not compile with the stand-ins:\n" + c.stderr[-2000:])
        r = subprocess.run([str(exe)], capture_output=True, text=True, timeout=60)
        if r.returncode:
            raise SystemExit("FAIL: the key program exited %d" % r.returncode)
        return ["0x" + x for x in r.stdout.split()]


def check(cond, what):
    if not cond:
        raise SystemExit("FAIL: " + what)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--cxx", default="g++")
    args = ap.parse_args()
    source = (ROOT / "gpu/vk/vk_shader.cpp").read_text()
    want = [EXPECT_CODE_KEY, EXPECT_GRAPHICS_KEY, EXPECT_GRAPHICS_KEY_NO_FS]
    got = run(args.cxx, source)
    check(got == want, "the program keys moved: %s, expected %s. Update the laser's list in gpu/vk/vk_fg_blended.h from the per-draw "
                       "log (RX_VK_FG_BLENDED_MOTION_LOG=1), then these constants" % (got, want))
    # the guard bites: each of these changes to the key's making moves a key
    changes = (
        ("0x100000001b3ull", "0x100000001b5ull"),
        ("fs->key * 31", "fs->key * 33"),
        ("1099511628211ull ^", "1099511628211ull +"),
        ("<< i;", "<< (i + 1);"),
        ("return hash_bytes(written, 8, key);", "return key;"),
        ("hash_bytes(ctl, kControlSize)", "hash_bytes(ctl, kControlSize - 1)"),
    )
    for good, bad in changes:
        check(good in source, "no '%s' to change" % good)
        check(run(args.cxx, source.replace(good, bad, 1)) != want, "the pin stays quiet with '%s' changed" % good)
    print("PASS: the program keys")


main()
