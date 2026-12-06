"""((Triforce, 12-04) the sages' words keep the game's text pace whatever Text speed says.
- nx2/oot_patches.py patch_text_opened puts the host's hook right after f_80a8c460's text lookup, once, and a second run
  changes nothing; another function's code is left alone.
- host/nn_vi.c text_read_aloud_file: EventFlowMsg/Dm_Awake_<sage>_Get only.
python tests/test_text_read_aloud.py [--cc <compiler>]"""
import argparse, os, re, shutil, subprocess, sys, tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "nx2"))
import oot_patches as op  # noqa: E402

LIFTED = ('#include "a64.h"\n'
          + op.TEXT_OPENED_HEAD + "\n"
          + "    c->x[20] = c->x[1];\n"
          + op.TEXT_OPENED_OLD
          + "    return;\n}\n"
          + "void f_80000000(Ctx *__restrict A64_NOESC c) {\n    return;\n}\n")

MAIN = r"""
#include <stdio.h>
#include <string.h>
%s
int main(void) {
    struct { const char *name; int aloud; } cases[] = {
        {"EventFlowMsg/Dm_Awake_Saria_Get", 1}, {"EventFlowMsg/Dm_Awake_Nabooru_Get", 1},
        {"EventFlowMsg/Dm_Awake_Saria_Get2", 0}, {"EventFlowMsg/Dm_Awake_Get", 0}, {"EventFlowMsg/Npc_Saria", 0},
        {"Dm_Awake_Saria_Get", 0}, {"", 0},
    };
    int fails = 0;
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++)
        if (text_read_aloud_file(cases[i].name) != cases[i].aloud) printf("FAIL %%s\n", cases[i].name), fails++;
    return fails != 0;
}
"""


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--cc", default=shutil.which("clang") or shutil.which("gcc") or r"C:\Program Files\LLVM\bin\clang.exe")
    a = ap.parse_args()
    fails = 0
    once = op.patch_text_opened(LIFTED)
    if once.count(op.TEXT_OPENED_ADD) != 1 or once.count(op.TEXT_OPENED_DECL) != 1:
        print("FAIL: the hook is not there once"); fails += 1
    elif once.index(op.TEXT_OPENED_ADD) < once.index("f_80a8b060(c);") or once.index(op.TEXT_OPENED_ADD) > once.index("goto L_80a8c628"):
        print("FAIL: the hook is not between the lookup and its test"); fails += 1
    if op.patch_text_opened(once) != once:
        print("FAIL: a second run changed the file"); fails += 1
    if op.patch_text_opened("void f_80000000(Ctx *__restrict A64_NOESC c) {\n}\n") is not None:
        print("FAIL: a file without the function was touched"); fails += 1
    other = LIFTED.replace("goto L_80a8c628", "goto L_80a8c62c")
    if op.patch_text_opened(other) != other:
        print("FAIL: another version's code was patched"); fails += 1
    src = (ROOT / "host" / "nn_vi.c").read_text(encoding="utf-8")
    m = re.search(r"static int text_read_aloud_file\(const char \*name\) \{.*?\n\}\n", src, re.S)
    if not m:
        print("FAIL: text_read_aloud_file not found in host/nn_vi.c"); return 1
    with tempfile.TemporaryDirectory() as tmp:
        c = Path(tmp) / "t.c"
        exe = Path(tmp) / ("t.exe" if os.name == "nt" else "t")
        c.write_text(MAIN % m.group(0), encoding="utf-8")
        r = subprocess.run([a.cc, "-std=c11", "-Wall", "-o", str(exe), str(c)], capture_output=True, text=True)
        if r.returncode:
            print("FAIL: build\n" + r.stderr); return 1
        r = subprocess.run([str(exe)], capture_output=True, text=True)
        if r.returncode:
            print(r.stdout); fails += 1
    print("PASS" if not fails else "FAILED")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
