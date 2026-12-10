"""DLSS 5's three passes (gpu/vk/shaders/dlss_nr_inputs.comp, dlss_nr_hdr_proxy.comp, dlss_nr_composite.comp; vk_dlss.cpp
dlss_nr_chain): each header names the sha256 of the shader it was compiled from, and with glslangValidator of the version the
header names, the header's code is the shader compiled now. --write makes the three headers: glslang's output under a first
line naming the source's hash.

    python -I -B tests/test_dlss_nr_shaders.py [--glslang glslangValidator] [--write]
"""
import argparse
import hashlib
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

RUN_ALL_ARGS = ["--glslang", "{glslang}"]

ROOT = Path(__file__).resolve().parents[1]
SHADERS = ROOT / "gpu" / "vk" / "shaders"
NAMES = ("dlss_nr_inputs", "dlss_nr_hdr_proxy", "dlss_nr_composite")
FLAGS = ["-V", "--target-env", "vulkan1.3"]


def source_line(name):
    """the header's first line: the shader's hash (line ends as LF, as the checkout has them) and how the header is made"""
    digest = hashlib.sha256((SHADERS / (name + ".comp")).read_bytes().replace(b"\r\n", b"\n")).hexdigest()
    return ("// %s.comp sha256 %s (tests/test_dlss_nr_shaders.py --write: glslangValidator -V --target-env vulkan1.3 --vn %s)\n"
            % (name, digest, name.upper() + "_COMP_SPV")).encode()


def compile_header(glslang, name, out):
    r = subprocess.run([glslang, *FLAGS, "--vn", name.upper() + "_COMP_SPV", "-o", str(out), str(SHADERS / (name + ".comp"))],
                       capture_output=True, text=True)
    if r.returncode:
        raise SystemExit("%s.comp does not compile:\n%s%s" % (name, r.stdout, r.stderr))
    return out.read_bytes().replace(b"\r\n", b"\n")


def version_of(header):
    """glslang's version line in a header ("// 1116.6.0"), None when there is none"""
    m = re.search(rb"^\s*// (\d+\.\d+\.\d+)\s*$", header, re.M)
    return m.group(1) if m else None


def main():
    p = argparse.ArgumentParser()
    p.add_argument("--glslang", default="glslangValidator")
    p.add_argument("--write", action="store_true")
    a = p.parse_args()
    glslang = shutil.which(a.glslang) if a.glslang else None
    if a.write:
        if not glslang:
            raise SystemExit("--write needs %s" % a.glslang)
        with tempfile.TemporaryDirectory() as tmp:
            for name in NAMES:
                (SHADERS / (name + "_comp_spv.h")).write_bytes(source_line(name) + compile_header(glslang, name, Path(tmp) / "out.h"))
        print("wrote the three headers")
        return
    for name in NAMES:
        header = (SHADERS / (name + "_comp_spv.h")).read_bytes().replace(b"\r\n", b"\n")
        if not header.startswith(source_line(name)):
            raise SystemExit("FAIL: %s_comp_spv.h was not made from %s.comp as it is (tests/test_dlss_nr_shaders.py --write)"
                             % (name, name))
        if b"const uint32_t " + name.upper().encode() + b"_COMP_SPV[]" not in header:
            raise SystemExit("FAIL: %s_comp_spv.h does not hold %s_COMP_SPV" % (name, name.upper()))
    if not glslang:
        print("PASS: the three headers name their sources (no %s: their compile not checked)" % a.glslang)
        return
    compared = 0
    with tempfile.TemporaryDirectory() as tmp:
        for name in NAMES:
            made = compile_header(glslang, name, Path(tmp) / "out.h")
            header = (SHADERS / (name + "_comp_spv.h")).read_bytes().replace(b"\r\n", b"\n")
            if version_of(made) != version_of(header):
                continue   # (another glslang than the header's: it compiles, the bytes are not compared)
            if header[len(source_line(name)):] != made:
                raise SystemExit("FAIL: %s_comp_spv.h differs from %s.comp compiled now (--write)" % (name, name))
            compared += 1
    print("PASS: the three headers name their sources and the passes compile (%d of 3 compared byte for byte with this glslang)"
          % compared)


if __name__ == "__main__":
    sys.exit(main())
