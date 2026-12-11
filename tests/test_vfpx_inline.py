"""The four-lane float helpers' lane tests always_inline in a64_fpx.h (nx2/fastvec.py, A64_V_INLINE; game-free).

(Triforce, 12-04) The kit's VFPX_HEADER (third_party/a64-kit/lift/a64_lift.py) has seven small lane tests, a64_v_ult,
abs, big, zero, nonfin, subn and ovf, as plain `static inline`; the always_inline four-lane helpers lifted code calls
(a64_vfpx_add32 / sub32 / mul32 / fma32) call them 4 to 10 times an op under FZ. The lifted chunks compile at -O1
without its inliner (nx2/build.py LIGHT_FLAGS), so there each was a real call. nx2/fastvec.py install() makes the seven
always_inline unless A64_V_INLINE=0; the kit's file stays as it is.

What is held here:
  - the text: a64_fpx.h for every FPX1 shape (a64_lift.fpx_header, tests/test_fpx_hot.py's SHAPES) with
    nx2/fastvec.py installed. With the switch unset or 1 each of the seven a64_v_ functions it defines is always_inline
    and none is plain static inline; with A64_V_INLINE=0 they are the kit's text, and the two headers differ only by
    that attribute. A kit whose VFPX_HEADER no longer holds the seven stops install() with the switch on, and not with
    it off;
  - the compile (an x86-64 host, a C compiler that takes LIGHT_FLAGS, and a C++ compiler for the kit's runtime header
    generator, as tests/test_fpx_sticky.py builds it): a C file that calls the four helpers through the real rt/a64.h,
    compiled to assembly as a lifted chunk is (-O1 with LIGHT_FLAGS; -march=x86-64-v3 for a64_vfpx_fma32's FMA path).
    With the switch on nothing named a64_v_ is left in it (no call, no body), the four helpers are inlined (no
    a64_vfpx_add32 / sub32 / mul32 / fma32 of their own) and their lane fallbacks are called from the test's functions.
    With it off the same compile must call the a64_v_ helpers, or the check could not tell;
  - the source: the switch is an A64_ name, which nx2/make_game.py's lift_key takes; nx2/fastvec.py is a file of the
    lift key and nx2/lift.py installs it; the switch is in the switches table.

    python -I -B tests/test_vfpx_inline.py [--cc clang] [--cxx clang++]

The compile is skipped (the text and the source are still checked) on a host that is not x86-64, without a C or C++
compiler (PATH, $CC/$CXX, or the build's own toolchain), or with a compiler that does not take LIGHT_FLAGS
(nx2/build.py light_flags_work: the build keeps -O1's inliner then).
"""
import argparse
import os
import platform
import re
import sys
import tempfile
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tests"))
sys.path.insert(0, os.path.join(ROOT, "nx2"))
import test_fpx_sticky as S  # noqa: E402  (its compilers, build and generator; the kit's lift/ and tools/ on sys.path)
from test_fpx_hot import SHAPES  # noqa: E402  (every FPX1 shape, the four-lane helpers' among them)
import toolchain  # noqa: E402
import a64_lift  # noqa: E402
import fastvec  # noqa: E402  (the change under test: installed afresh for each case below)

SWITCH = "A64_V_INLINE"
HELPERS = ("a64_v_ult", "a64_v_abs", "a64_v_big", "a64_v_zero", "a64_v_nonfin", "a64_v_subn", "a64_v_ovf")
PLAIN = "static inline __m128i a64_v_"
INLINE = "static inline __attribute__((always_inline)) __m128i a64_v_"
OPS = ("add32", "sub32", "mul32", "fma32")
# (the kit's own, before any install: each case installs nx2/fastvec.py afresh on these)
KIT_STATE = {k: getattr(a64_lift, k) for k in ("vectorize_fpx", "op_text", "fpx_header", "VFPX_HEADER")}
# (a lifted chunk's flags, nx2/build.py flags() at -O1; the light passes' are added where the compiler takes them)
LIFTED = ["-march=x86-64-v3", "-ffp-contract=off", "-fno-strict-aliasing", "-mcx16", "-O1", "-g0", "-Wno-everything",
          "-D_CRT_SECURE_NO_WARNINGS"]
DRIVER = r"""/* tests/test_vfpx_inline.py: the four-lane helpers as lifted code calls them */
#include "a64.h"
void t_add(Ctx *__restrict A64_NOESC c) { a64_vfpx_add32(c, c->vreg[0], c->vreg[1], c->vreg[2], 4); }
void t_sub(Ctx *__restrict A64_NOESC c) { a64_vfpx_sub32(c, c->vreg[3], c->vreg[4], c->vreg[5], 2); }
void t_mul(Ctx *__restrict A64_NOESC c) { a64_vfpx_mul32(c, c->vreg[6], c->vreg[7], c->vreg[8], 4); }
void t_fma(Ctx *__restrict A64_NOESC c) { a64_vfpx_fma32(c, c->vreg[9], c->vreg[10], c->vreg[11], 1); }
"""
TESTS = ("t_add", "t_sub", "t_mul", "t_fma")
# (a call or a jump to a lane test, in the assembler's AT&T syntax: callq a64_v_abs)
CALL = re.compile(r"^\s*(?:call|jmp)\w*\s+\*?(a64_v_\w+)", re.M)


def lane_defs(header):
    """each a64_v_ function a header defines: [(name, what comes before the name on its line)]"""
    return [(m.group(2), m.group(1)) for m in re.finditer(r"^(static\b[^\n]*?)\b(a64_v_\w+)\(", header, re.M)]


def install_fresh(value, vfpx=None):
    """nx2/fastvec.py's install() once more, on the kit's own functions, with A64_V_INLINE=value (None: unset) and the
    kit's VFPX_HEADER (vfpx in its place when given): a64_fpx.h for every shape, and the VFPX_HEADER install() left"""
    for k, v in KIT_STATE.items():
        setattr(a64_lift, k, v)
    if vfpx is not None:
        a64_lift.VFPX_HEADER = vfpx
    if value is None:
        os.environ.pop(SWITCH, None)
    else:
        os.environ[SWITCH] = value
    fastvec._installed = False
    fastvec.install()
    return a64_lift.fpx_header(SHAPES), a64_lift.VFPX_HEADER


def check_text(failed):
    """a64_fpx.h with the switch unset, 1 and 0, and install() over a kit that changed; returns a64_fpx.h on and off
    (nx2/fastvec.py left installed on, as the lift has it)"""
    kit_vfpx = KIT_STATE["VFPX_HEADER"]
    if kit_vfpx.count(PLAIN) != len(HELPERS) or INLINE in kit_vfpx:
        raise SystemExit("vfpx inline: the kit's VFPX_HEADER (third_party/a64-kit/lift/a64_lift.py) no longer holds "
                         "its seven plain a64_v_ helpers: nx2/fastvec.py's A64_V_INLINE and this test need a look")
    saved = os.environ.get(SWITCH)
    try:
        on, on_vfpx = install_fresh(None)
        one, _ = install_fresh("1")
        off, off_vfpx = install_fresh("0")
        broken = kit_vfpx.replace(PLAIN, INLINE, 1)   # (six of the seven plain: the kit changed)
        try:
            install_fresh(None, broken)
            failed.append("install() went on over a VFPX_HEADER with six of the seven helpers plain")
        except SystemExit:
            pass
        try:
            _, broken_off = install_fresh("0", broken)
            if broken_off != broken:
                failed.append("A64_V_INLINE=0 changed a VFPX_HEADER it does not know")
        except SystemExit as e:
            failed.append("A64_V_INLINE=0 stopped install() over a changed kit (%s): off must be as before" % e)
        install_fresh(None)
    finally:
        if saved is None:
            os.environ.pop(SWITCH, None)
        else:
            os.environ[SWITCH] = saved
    defs_on, defs_off = lane_defs(on), lane_defs(off)
    for what, defs in (("unset", defs_on), ("0", defs_off)):
        names = sorted(n for n, _ in defs)
        if names != sorted(HELPERS):
            failed.append("a64_fpx.h (A64_V_INLINE %s) defines %s, not the seven lane tests once each" % (what, names))
    plain = [n for n, before in defs_on if "always_inline" not in before]
    if plain or PLAIN in on or on_vfpx.count(INLINE) != len(HELPERS):
        failed.append("a64_fpx.h with A64_V_INLINE unset: %s not always_inline" % (plain or "a lane test"))
    if one != on:
        failed.append("A64_V_INLINE=1 gave another a64_fpx.h than the switch unset")
    if any("always_inline" in before for _, before in defs_off) or off_vfpx != kit_vfpx or kit_vfpx not in off:
        failed.append("A64_V_INLINE=0: a64_fpx.h does not hold the kit's VFPX_HEADER as it is")
    if on == off or on != off.replace(PLAIN, INLINE):
        failed.append("a64_fpx.h with A64_V_INLINE unset and =0 differ in more than the lane tests' always_inline")
    return on, off


def compile_target(cc):
    """the build's target for a compile alone (tests/test_fpx_sticky.py's target_flags without the link's flags)"""
    if os.name != "nt" or "clang" not in os.path.basename(cc).lower():
        return []
    return toolchain.native_target(host=True)


def assemble(cc, tmp, header, name, light):
    """DRIVER compiled to assembly as a lifted chunk is, with header as its a64_fpx.h"""
    with open(os.path.join(tmp, "a64_fpx.h"), "w", newline="\n") as f:
        f.write(header)
    src, asm = os.path.join(tmp, name + ".c"), os.path.join(tmp, name + ".s")
    with open(src, "w", newline="\n") as f:
        f.write(DRIVER)
    S.build([cc] + compile_target(cc) + LIFTED + ["-I" + os.path.join(S.KIT, "rt"), "-I" + tmp, "-S", "-o", asm, src]
            + light, "the four-lane helpers' assembly (%s)" % name)
    with open(asm, encoding="utf-8", errors="replace") as f:
        return f.read()


def check_compile(cc, cxx, on, off, failed):
    """the four helpers compiled as a lifted chunk with on's a64_fpx.h and with off's; what it found, or why it was
    skipped"""
    import build   # (nx2/build.py: the light passes' flags, and whether this compiler takes them)
    if not build.light_flags_work(cc):
        return "skipped (%s does not take nx2/build.py's LIGHT_FLAGS: the build keeps -O1's inliner with it)" % cc
    with tempfile.TemporaryDirectory(prefix="triforce-vfpx-inline-") as tmp:
        S.generate(cxx, tmp, S.target_flags(cxx, tmp))   # (a64_suyu.h for rt/a64.h; its a64_fpx.h written over below)
        asm_on = assemble(cc, tmp, on, "lanes_on", build.LIGHT_FLAGS)
        asm_off = assemble(cc, tmp, off, "lanes_off", build.LIGHT_FLAGS)
    left = sorted(set(re.findall(r"\ba64_v_\w+", asm_on)))
    if left:
        failed.append("compiled as a lifted chunk with A64_V_INLINE on, the assembly still names %s (calls: %d)"
                      % (left, len(CALL.findall(asm_on))))
    outer = sorted(set(re.findall(r"\ba64_vfpx_(?:add32|sub32|mul32|fma32)\b", asm_on)))
    if outer:
        failed.append("compiled as a lifted chunk, the always_inline helpers %s are functions of their own: the "
                      "always-inliner did not run under LIGHT_FLAGS" % outer)
    for t in TESTS:
        if not re.search(r"^%s:" % t, asm_on, re.M):
            failed.append("the assembly has no %s" % t)
    for op in OPS:
        if "a64_vfpx_%s_lanes" % op not in asm_on:
            failed.append("the assembly never calls a64_vfpx_%s_lanes: a64_vfpx_%s's body is not where it was called"
                          % (op, op))
    calls = CALL.findall(asm_off)
    if not calls:
        failed.append("with A64_V_INLINE=0 the kit's plain lane tests were inlined under LIGHT_FLAGS too: this check "
                      "cannot tell (and the switch changes nothing with %s)" % cc)
    return "%d calls of the lane tests in the four helpers with A64_V_INLINE=0, none without" % len(calls)


def check_sources(failed):
    """the switch in the lift key (an A64_ name; nx2/fastvec.py one of the key's files), nx2/lift.py installs
    nx2/fastvec.py, and the switch's row in the switches table"""
    def read(*parts):
        with open(os.path.join(ROOT, *parts), encoding="utf-8") as f:
            return f.read()
    make_game = read("nx2", "make_game.py")
    for needle in ('if k.startswith(("A64_", "OOT_", "RX_"))',   # (what lift_key takes in, and what it keeps)
                   'lift_env = {k: v for k, v in lift_env.items() if k.startswith("A64_") or k == "RX_TARGET"}'):
        if needle not in make_game or not SWITCH.startswith("A64_"):
            failed.append("nx2/make_game.py's lift_key no longer keeps the A64_ variables: %s is not in it" % SWITCH)
    at = make_game.find("LIFT_KEY_NOT = (")
    if at < 0 or '"fastvec.py"' in make_game[at:make_game.find("def lift_key_file(", at)]:
        failed.append("nx2/fastvec.py must stay a file of the lift key (nx2/make_game.py LIFT_KEY_NOT)")
    if "\nfastvec.install()" not in read("nx2", "lift.py"):
        failed.append("nx2/lift.py no longer installs nx2/fastvec.py")
    if "| `%s=0` |" % SWITCH not in read("docs", "development.md"):
        failed.append("docs/development.md: %s is not in the switches table" % SWITCH)


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--cc")
    p.add_argument("--cxx")
    a = p.parse_args()
    t0 = time.time()
    failed = []
    check_sources(failed)
    on, off = check_text(failed)
    if platform.machine().lower() not in ("x86_64", "amd64"):
        compiled = "skipped (not an x86-64 host: %s)" % platform.machine()
    else:
        cc = S.compiler(a.cc, "CC", ("clang", "gcc", "cc"), "clang")
        cxx = S.compiler(a.cxx, "CXX", ("clang++", "g++", "c++"), "clang++")
        if not cc or not cxx:
            compiled = "skipped (%s)" % ("no C compiler" if not cc else "no C++ compiler")
        else:
            compiled = check_compile(cc, cxx, on, off, failed)
    if failed:
        raise SystemExit("vfpx inline: FAIL in %.1f s\n  %s" % (time.time() - t0, "\n  ".join(failed)))
    print("vfpx inline: pass in %.1f s (the text, on and off; the compile: %s)" % (time.time() - t0, compiled))


if __name__ == "__main__":
    main()
