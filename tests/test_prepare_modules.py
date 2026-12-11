"""The preparation's translation pass without shader modules (gpu/vk/prepare_modules.h; vk_shader.cpp make_module and
seed_program, vk_draw.cpp prepare_run; no game, no GPU).

A first start and a start after an update translate every graphics program of the game's shader list into the program cache.
make_module made each stage's module there (its rewrites, then the driver's vkCreateShaderModule) and prepare_run destroyed it at
once: the pass keeps the translation alone. Now a graphics program translated for the pass gets no module, unless
RX_VK_PREPARE_MODULES=1. Compiles and runs the header's rule; reads the source for the rest: make_module returns before the
rewrites and the driver, the translation's module checks stand aside only where no module was asked for, seed_program sets the
thread's flag for a graphics program alone and puts it back, the pass asks for it, the program cache keeps nothing a module
gives, the log line and the development guide's row.

    python -I -B tests/test_prepare_modules.py [--cxx g++]
"""
import argparse
import subprocess
import tempfile
from pathlib import Path

RUN_ALL_ARGS = ["--cxx", "{cxx}"]

ROOT = Path(__file__).resolve().parents[1]
VK = ROOT / "gpu" / "vk"


def block(text, marker):
    start = text.index(marker)
    end = text.index("{", start) + 1
    depth = 1
    while depth:
        depth += (text[end] == "{") - (text[end] == "}")
        end += 1
    return text[start:end]


def in_order(text, steps, what):
    at = -1
    for step in steps:
        k = text.find(step, at + 1)
        if k < 0:
            raise SystemExit("%s: %r is missing or out of order" % (what, step))
        at = k


def check_source():
    shader = (VK / "vk_shader.cpp").read_text(encoding="utf-8")
    draw = (VK / "vk_draw.cpp").read_text(encoding="utf-8")
    if '#include "prepare_modules.h"' not in shader:
        raise SystemExit("vk_shader.cpp does not include prepare_modules.h")
    here = block(shader, "bool module_made_here() {")
    in_order(here, ['static const bool made = prepare_modules::made(getenv("RX_VK_PREPARE_MODULES"));',
                    "return prepare_modules::make(module_pass, made);"], "vk_shader.cpp module_made_here (the switch read once)")
    mm = block(shader, "VkShaderModule make_module(const std::vector<uint32_t>& spirv,")
    # (the checksum first, for the caller; then nothing of the rewrites or the driver where no module is asked for)
    in_order(mm, ["const uint32_t crc = spirv_crc32(spirv);", "if (crc_out) *crc_out = crc;", "if (!module_made_here()) {",
                  "st_modules_left_out.fetch_add(1, std::memory_order_relaxed);", "return VK_NULL_HANDLE;",
                  "renodx_replacement(crc)", "spirv_water_simplify(", "spv_fog::", "extern_guarded_shader_module(&ci, &m, module_program);"],
             "vk_shader.cpp make_module")
    # (the translation's check that every stage has its module: standing aside only where none was asked for)
    if shader.count('if (!st.module && module_made_here()) throw Shader::LogicError("vkCreateShaderModule failed");') != 2:
        raise SystemExit("vk_shader.cpp: translate_into's and translate_mesh_into's module checks are not both the rule's")
    if 'if (!st.module) throw Shader::LogicError("vkCreateShaderModule failed");' in shader:
        raise SystemExit("vk_shader.cpp: a module check throws where the pass asked for no module")
    for name in ("void translate_into(", "void translate_mesh_into("):
        body = block(shader, name)
        body = body.replace('Shader::LogicError("vkCreateShaderModule failed")', "")   # (the check's own message)
        if "vkCreate" in body or "stage_module_destroy" in body:
            raise SystemExit("vk_shader.cpp %s uses a stage's module besides making it" % name.rstrip("("))
    seed = block(shader, "std::unique_ptr<Program> seed_program(size_t i, int inputs, bool pass) {")
    in_order(seed, ["explicit Pass(bool on) : was(module_pass) { module_pass = on; }", "~Pass() { module_pass = was; }",
                    "} const for_pass(pass && !by_stage[5]);", "return seed_translate(by_stage, attributes, no_types, nullptr);"],
             "vk_shader.cpp seed_program")
    # (what the program cache keeps of a stage: the translation's SPIR-V and its own data, nothing a module's making gives)
    save = block(shader, "void program_cache_save(const Program& p, const std::vector<std::vector<uint32_t>>& spirv) {")
    if ".module" in save or ".renodx" in save or ".crc" in save:
        raise SystemExit("vk_shader.cpp program_cache_save keeps something of the module's making")
    if "std::unique_ptr<Program> seed_program(size_t i, int inputs = 0, bool pass = false);" not in \
            (VK / "vk_shader.h").read_text(encoding="utf-8"):
        raise SystemExit("vk_shader.h: seed_program does not default to play's (modules made)")
    run = block(draw, "bool prepare_run(void (*progress)(size_t done, size_t total), bool background) {")
    in_order(run, ["if (seed_is_compute(k)) {", "seed_compute(k, 64, warm_compute);",
                   "std::unique_ptr<Program> seeded = seed_program(k, (int)(i % 3), true);",
                   "if (st.module) stage_module_destroy(st.module);",
                   "if (const int64_t left = prepare_modules_left_out())", "vk: the pass made no shader module for"],
             "vk_draw.cpp prepare_run")
    if draw.count("seed_program(") != 1:
        raise SystemExit("vk_draw.cpp: seed_program is called somewhere else too: does that caller want its modules?")
    dev = (ROOT / "docs/development.md").read_text(encoding="utf-8")
    if not any(line.startswith("| `RX_VK_PREPARE_MODULES=1` |") for line in dev.splitlines()):
        raise SystemExit("docs/development.md: RX_VK_PREPARE_MODULES is not in the switches table")


HEADER_TEST = r'''
#include <cstdio>
#include <cstdlib>
#include "prepare_modules.h"
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "FAIL:%d %s\n", __LINE__, #x); std::exit(1); } } while (0)
using namespace mkwvk::prepare_modules;
int main() {
    CHECK(made("1"));                                                        // (as before)
    CHECK(!made(nullptr) && !made("") && !made("0") && !made("on") && !made("11"));   // (the rule)
    for (int m = 0; m < 4; m++) {
        const bool pass = m & 1, mk = m & 2;
        CHECK(make(pass, mk) == (!pass || mk));
    }
    CHECK(make(false, false));   // (play, the state list, the libraries: always made)
    std::printf("PASS: prepare_modules.h's switch and rule\n");
}
'''


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--cxx", default="g++")
    a = p.parse_args()
    check_source()
    with tempfile.TemporaryDirectory(prefix="prepare-modules-") as tmp:
        tmp = Path(tmp)
        cpp, exe = tmp / "header.cpp", tmp / "header.exe"
        cpp.write_text(HEADER_TEST, encoding="utf-8")
        subprocess.run([a.cxx, "-std=c++20", "-Wall", "-Wextra", "-Werror", "-I" + str(VK), str(cpp), "-o", str(exe)], check=True)
        out = subprocess.run([str(exe)], capture_output=True, text=True, timeout=30)
        if out.returncode:
            raise SystemExit(out.stdout + out.stderr)
        print(out.stdout.strip())
    print("PASS: the preparation's pass without shader modules")


if __name__ == "__main__":
    main()
