"""Which stages inline their global load helpers (spirv_emit_context.cpp DefineGlobalMemoryFunctions, define_load's inline_here;
no game, no GPU): the rule cut from the source, compiled and asked for every case.

(Triforce) A compute stage that reads through the guest page table alone (table_alone, RX_VK_GP_TABLE=1) inlines its load
helper, the table's branchless lookup: the driver then shares neighbouring loads' lookups and pays no call at each. The legacy
storage buffer search stays a call (NVIDIA took 41 s on a culling program with it inlined), and so do the vertex and fragment
stages (inlined everywhere, the graphics passes took longer: registers). The task and mesh stages stay inlined (the floating
trees), EDEN_NX2_GM_INLINE=0 inlines none and =2 every one, and a 128-bit load follows inline_global_128_loads.

    python -I -B tests/test_define_load_inline.py [--cxx clang++]
"""
import argparse
import os
import re
import subprocess
import tempfile
from pathlib import Path

RUN_ALL_ARGS = ["--cxx", "{cxx}"]

ROOT = Path(__file__).resolve().parents[1]
CONTEXT = ROOT / "gpu/vk/eden/shader_recompiler/backend/spirv/spirv_emit_context.cpp"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cxx", default=os.environ.get("CXX", "clang++"), help="GCC/Clang C++ compiler")
    args = parser.parse_args()
    src = CONTEXT.read_text(encoding="utf-8")
    at = src.index("const auto define_load{[&](DefPtr ssbo_member, Id element_pointer, Id type, u32 shift) {")
    load = src[at:src.index("\n    }};\n", at)]
    found = re.search(r"const bool inline_here\{([^;]+)\};", load)
    if not found:
        raise SystemExit("FAIL: define_load has no inline_here condition")
    if "OpFunction(type, inline_here ? spv::FunctionControlMask::Inline : spv::FunctionControlMask::DontInline" not in load:
        raise SystemExit("FAIL: define_load does not give inline_here to OpFunction's function control")
    if "if (fallback_pages || table_alone) {" not in load:
        raise SystemExit("FAIL: define_load's table-alone helper is no longer the table's lookup alone (its inlining assumes it)")
    expr = " ".join(found.group(1).split())
    cases = [  # stage, table_alone, gm_inline, gm_inline_all, shift, inline_128, wanted, what
        ("Stage::Compute", True, True, False, 2, False, True, "compute u32 with table_alone"),
        ("Stage::Compute", True, True, False, 3, False, True, "compute u32x2 with table_alone"),
        ("Stage::Compute", True, True, False, 4, False, True, "compute u32x4 with table_alone"),
        ("Stage::Compute", False, True, False, 2, False, False, "compute with the storage buffer search stays a call"),
        ("Stage::Compute", False, True, False, 3, False, False, "compute u32x2 with the storage buffer search stays a call"),
        ("Stage::Compute", True, False, False, 2, False, False, "compute follows EDEN_NX2_GM_INLINE=0"),
        ("Stage::VertexB", True, True, False, 2, False, False, "vertex with table_alone stays a call"),
        ("Stage::Fragment", True, True, False, 2, False, False, "fragment with table_alone stays a call"),
        ("Stage::Fragment", True, True, False, 4, False, False, "fragment u32x4 with table_alone stays a call"),
        ("Stage::Task", False, True, False, 2, False, True, "task stays inlined (the floating trees)"),
        ("Stage::Mesh", False, True, False, 2, False, True, "mesh stays inlined (the floating trees)"),
        ("Stage::Task", False, False, False, 2, False, False, "task follows EDEN_NX2_GM_INLINE=0"),
        ("Stage::Fragment", False, True, False, 4, True, True, "a 128-bit load follows inline_global_128_loads"),
        ("Stage::Fragment", False, True, True, 2, False, True, "EDEN_NX2_GM_INLINE=2 inlines every stage"),
    ]
    checks = "\n".join(
        f'    if (inline_of({st}, {str(ta).lower()}, {str(gm).lower()}, {str(ga).lower()}, {sh}u, {str(w128).lower()}) != '
        f'{str(want).lower()}) {{ std::puts("FAIL: {what}"); return 1; }}'
        for st, ta, gm, ga, sh, w128, want, what in cases)
    program = (
        "#include <cstdint>\n#include <cstdio>\n"
        "enum class Stage { VertexB, Fragment, Compute, Task, Mesh };\n"
        "struct RuntimeInfo { bool inline_global_128_loads; };\n"
        "bool inline_of(Stage stage, bool table_alone, bool gm_inline, bool gm_inline_all, uint32_t shift, bool i128) {\n"
        "    const RuntimeInfo runtime_info{i128};\n"
        f"    const bool inline_here{{{expr}}};\n"
        "    return inline_here;\n"
        "}\n"
        "int main() {\n" + checks + "\n    std::puts(\"ok\");\n    return 0;\n}\n")
    with tempfile.TemporaryDirectory(prefix="define-load-inline-") as folder:
        folder = Path(folder)
        (folder / "t.cpp").write_text(program, encoding="utf-8")
        exe = folder / ("t.exe" if os.name == "nt" else "t")
        subprocess.run([args.cxx, "-std=c++20", "-Wall", "-Wextra", "-Wno-parentheses", str(folder / "t.cpp"), "-o", str(exe)],
                       check=True)
        run = subprocess.run([str(exe)], capture_output=True, text=True, timeout=10)
        if run.returncode:
            raise SystemExit(run.stdout.strip() or "FAIL: the inline_here check failed")
    print("PASS: define_load inlines the compute stages' table lookups alone, and the task and mesh stages' as before (%d cases)"
          % len(cases))


if __name__ == "__main__":
    main()
