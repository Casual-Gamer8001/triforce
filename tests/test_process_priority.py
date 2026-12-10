"""(Triforce, 12-08) The game's process runs above normal priority by default where the PC has 16 logical processors or more
(host/hos_thread.c, HOS_PROCESS_PRIORITY): =0 normal everywhere, =1 above normal everywhere, unset the processor count decides;
HOS_NO_PRIORITIES leaves it alone. The rule is read from the source (no game, no Windows call), and checked against a copy of
it compiled as plain C for every case.

    python -I -B tests/test_process_priority.py [--cc gcc]
"""
import argparse
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

RUN_ALL_ARGS = ["--cc", "gcc"]
ROOT = Path(__file__).resolve().parents[1]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--cc", default=shutil.which("gcc") or shutil.which("clang") or "gcc")
    args = ap.parse_args()
    src = (ROOT / "host" / "hos_thread.c").read_text(encoding="utf-8")
    need = [
        'const char *e = getenv("HOS_PROCESS_PRIORITY");',
        "const DWORD cpus = GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);",
        "const int want = e ? atoi(e) == 1 : cpus >= 16;",
        'if (want && !getenv("HOS_NO_PRIORITIES") && SetPriorityClass(GetCurrentProcess(), ABOVE_NORMAL_PRIORITY_CLASS))',
    ]
    for n in need:
        if n not in src:
            sys.exit("FAIL: host/hos_thread.c: %r is not the process priority rule any more" % n)
    rule = re.search(r"const int want = (e \? atoi\(e\) == 1 : cpus >= 16);", src).group(1)
    prog = r"""
#include <stdio.h>
#include <stdlib.h>
typedef unsigned long DWORD;
static int want_of(const char *e, DWORD cpus) { return %s; }
int main(void) {
    struct { const char *e; DWORD cpus; int want; } c[] = {
        {NULL, 24, 1}, {NULL, 16, 1}, {NULL, 12, 0}, {NULL, 8, 0}, {"0", 24, 0}, {"0", 8, 0}, {"1", 8, 1}, {"1", 24, 1},
    };
    for (unsigned i = 0; i < sizeof c / sizeof c[0]; i++)
        if (want_of(c[i].e, c[i].cpus) != c[i].want) { printf("case %%u: %%s, %%lu processors\n", i, c[i].e ? c[i].e : "unset", c[i].cpus); return 1; }
    puts("ok");
    return 0;
}
""" % rule
    with tempfile.TemporaryDirectory() as tmp:
        c = os.path.join(tmp, "prio.c")
        exe = os.path.join(tmp, "prio.exe")
        open(c, "w").write(prog)
        r = subprocess.run([args.cc, "-std=c11", "-Wall", "-Werror", c, "-o", exe], capture_output=True, text=True)
        if r.returncode:
            sys.exit("FAIL: the rule did not build:\n" + r.stdout + r.stderr)
        r = subprocess.run([exe], capture_output=True, text=True)
        if r.returncode or "ok" not in r.stdout:
            sys.exit("FAIL: the rule: " + r.stdout + r.stderr)
    print("PASS: above normal priority by default with 16 logical processors or more; =0 normal, =1 above normal")


if __name__ == "__main__":
    main()
