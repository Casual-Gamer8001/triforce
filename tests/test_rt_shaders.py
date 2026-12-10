"""(Triforce) The ray tracing passes' shaders (gpu/vk/shaders/rt_*.comp, rt_refl_lookup.frag and the rt_*.glsl they include) and
their SPIR-V headers (gpu/vk/shaders/<name>_spv.h, checked in as the renderer's other shaders are): one header a build, some
sources built more than once with other defines (BUILDS). Each header's first line is the sha256 of its build's sources (the
source, then each file it includes, a zero byte between them) and the defines: a header not made from today's sources fails here.

    py -3 -I -B tests/test_rt_shaders.py                      the check
    py -3 -I -B tests/test_rt_shaders.py --write GLSLANG      every header made again with that glslangValidator
                                                               (glslangValidator -V --target-env vulkan1.3 -D... --vn NAME_SPV)
"""
import argparse
import hashlib
import re
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SHADERS = ROOT / "gpu" / "vk" / "shaders"

# (name, source, defines): the header gpu/vk/shaders/<name>_spv.h, its array <NAME>_SPV. Every build at Vulkan 1.3
BUILDS = [
    ("rt_ao_apply_comp", "rt_ao_apply.comp", []),
    ("rt_ao_ssao_comp", "rt_ao_ssao.comp", []),
    ("rt_ao_temporal_comp", "rt_ao_temporal.comp", []),
    ("rt_ao_trace_rq_alpha_comp", "rt_ao_trace.comp", ["ALPHA"]),
    ("rt_ao_trace_rq_comp", "rt_ao_trace.comp", ["OMM"]),
    ("rt_ao_trace_rq_plain_comp", "rt_ao_trace.comp", []),
    ("rt_di_alpha_comp", "rt_di.comp", ["ALPHA"]),
    ("rt_di_comp", "rt_di.comp", []),
    ("rt_di_omm_comp", "rt_di.comp", ["OMM"]),
    ("rt_di_up_comp", "rt_di_up.comp", []),
    ("rt_gi_apply_comp", "rt_gi_apply.comp", []),
    ("rt_gi_apply_rgba_comp", "rt_gi_apply.comp", ["SCENE_RGBA16F"]),
    ("rt_gi_atrous_comp", "rt_gi_atrous.comp", []),
    ("rt_gi_cache_comp", "rt_gi_cache.comp", []),
    ("rt_gi_capture_comp", "rt_gi_capture.comp", []),
    ("rt_gi_temporal_comp", "rt_gi_temporal.comp", []),
    ("rt_gi_trace_alpha_comp", "rt_gi_trace.comp", ["ALPHA"]),
    ("rt_gi_trace_alpha_fetch_comp", "rt_gi_trace.comp", ["ALPHA", "FETCH"]),
    ("rt_gi_trace_full_comp", "rt_gi_trace.comp", ["FULL"]),
    ("rt_gi_trace_rq_comp", "rt_gi_trace.comp", []),
    ("rt_gi_upsample_comp", "rt_gi_upsample.comp", []),
    ("rt_hit_uvhash_comp", "rt_hit_uvhash.comp", []),
    ("rt_lamps_alpha_comp", "rt_lamps.comp", ["ALPHA"]),
    ("rt_lamps_alpha_rgba_comp", "rt_lamps.comp", ["ALPHA", "SCENE_RGBA16F"]),
    ("rt_lamps_apply_comp", "rt_lamps.comp", ["APPLY"]),
    ("rt_lamps_apply_rgba_comp", "rt_lamps.comp", ["APPLY", "SCENE_RGBA16F"]),
    ("rt_lamps_omm_comp", "rt_lamps.comp", ["OMM"]),
    ("rt_lamps_omm_rgba_comp", "rt_lamps.comp", ["OMM", "SCENE_RGBA16F"]),
    ("rt_lamps_plain_comp", "rt_lamps.comp", []),
    ("rt_lamps_plain_rgba_comp", "rt_lamps.comp", ["SCENE_RGBA16F"]),
    ("rt_refl_capture_comp", "rt_refl_capture.comp", []),
    ("rt_refl_debug_comp", "rt_refl_debug.comp", []),
    ("rt_refl_debug_rgba_comp", "rt_refl_debug.comp", ["SCENE_RGBA16F"]),
    ("rt_refl_lookup_alpha_fetch_frag", "rt_refl_lookup.frag", ["ALPHA", "FETCH"]),
    ("rt_refl_lookup_alpha_fetch_views_frag", "rt_refl_lookup.frag", ["ALPHA", "FETCH", "VIEWS"]),
    ("rt_refl_lookup_alpha_frag", "rt_refl_lookup.frag", ["ALPHA"]),
    ("rt_refl_lookup_alpha_views_frag", "rt_refl_lookup.frag", ["ALPHA", "VIEWS"]),
    ("rt_refl_lookup_basic_frag", "rt_refl_lookup.frag", []),
    ("rt_refl_lookup_basic_views_frag", "rt_refl_lookup.frag", ["VIEWS"]),
    ("rt_refl_lookup_frag", "rt_refl_lookup.frag", ["FULL"]),
    ("rt_refl_lookup_views_frag", "rt_refl_lookup.frag", ["FULL", "VIEWS"]),
    ("rt_scene_cut_comp", "rt_scene_cut.comp", []),
    ("rt_scene_cut_holes_comp", "rt_scene_cut.comp", ["HOLES"]),
    ("rt_scene_debug_alpha_comp", "rt_scene_debug.comp", ["ALPHA"]),
    ("rt_scene_debug_alpha_fetch_comp", "rt_scene_debug.comp", ["ALPHA", "FETCH"]),
    ("rt_scene_debug_alpha_fetch_rgba_comp", "rt_scene_debug.comp", ["ALPHA", "FETCH", "SCENE_RGBA16F"]),
    ("rt_scene_debug_alpha_rgba_comp", "rt_scene_debug.comp", ["ALPHA", "SCENE_RGBA16F"]),
    ("rt_scene_debug_comp", "rt_scene_debug.comp", []),
    ("rt_scene_debug_full_comp", "rt_scene_debug.comp", ["FULL"]),
    ("rt_scene_debug_full_rgba_comp", "rt_scene_debug.comp", ["FULL", "SCENE_RGBA16F"]),
    ("rt_scene_debug_rgba_comp", "rt_scene_debug.comp", ["SCENE_RGBA16F"]),
    ("rt_scene_emission_comp", "rt_scene_emission.comp", []),
    ("rt_scene_mean_array_comp", "rt_scene_mean_array.comp", []),
    ("rt_scene_mean_comp", "rt_scene_mean.comp", []),
    ("rt_scene_mean_ground_comp", "rt_scene_mean_ground.comp", []),
    ("rt_scene_mesh_comp", "rt_scene_mesh.comp", []),
    ("rt_scene_omm_comp", "rt_scene_omm.comp", []),
    ("rt_scene_omm_shape_comp", "rt_scene_omm.comp", ["SHAPE"]),
    ("rt_scene_skin_comp", "rt_scene_skin.comp", []),
    ("rt_scene_terrain_comp", "rt_scene_terrain.comp", []),
]
TARGET = "vulkan1.3"


def sources(source):
    """The files a build is made of: the source, then what it includes (and they include), each once, in that order"""
    out, todo = [], [source]
    while todo:
        name = todo.pop(0)
        if name in out:
            continue
        out.append(name)
        for inc in re.findall(r'^\s*#\s*include\s+"([^"]+)"', (SHADERS / name).read_text(encoding="utf-8"), re.M):
            todo.append(inc)
    return out


def digest(source, defines):
    h = hashlib.sha256()
    for name in sources(source):
        h.update((SHADERS / name).read_bytes() + bytes(1))
    h.update(" ".join("-D" + d for d in defines).encode())
    return h.hexdigest()


def first_line(name, source, defines):
    words = " ".join(["glslangValidator -V --target-env " + TARGET] + ["-D" + d for d in defines] + ["--vn " + name.upper() + "_SPV"])
    return f"// {' + '.join(sources(source))} {' '.join('-D' + d for d in defines) + ' ' if defines else ''}sha256 " \
           f"{digest(source, defines)} (tests/test_rt_shaders.py --write: {words})"


def write_headers(glslang):
    for name, source, defines in BUILDS:
        var = name.upper() + "_SPV"
        with tempfile.TemporaryDirectory(prefix="rt-spv-") as tmp:
            out = Path(tmp) / "h"
            subprocess.run([glslang, "-V", "--quiet", "--target-env", TARGET] + ["-D" + d for d in defines] +
                           ["-I" + str(SHADERS), "--vn", var, "-o", str(out), str(SHADERS / source)], check=True,
                           stdout=subprocess.DEVNULL)
            body = out.read_text(encoding="utf-8")
        (SHADERS / (name + "_spv.h")).write_text(first_line(name, source, defines) + chr(10) + body, encoding="utf-8",
                                                  newline=chr(10))
        print("wrote shaders/" + name + "_spv.h")


def check():
    bad = []
    for name, source, defines in BUILDS:
        h = SHADERS / (name + "_spv.h")
        if not h.is_file():
            bad.append(f"shaders/{name}_spv.h is missing")
            continue
        first = h.read_text(encoding="utf-8").splitlines()[0]
        if digest(source, defines) not in first:
            bad.append(f"shaders/{name}_spv.h is not made from today's {source}")
        if f"const uint32_t {name.upper()}_SPV[]" not in h.read_text(encoding="utf-8"):
            bad.append(f"shaders/{name}_spv.h has no array {name.upper()}_SPV")
    # (every rt shader source is built, and every rt header is a build's)
    built = {s for _, s, _ in BUILDS}
    for src in sorted(SHADERS.glob("rt_*")):
        if src.suffix in (".comp", ".frag") and src.name not in built:
            bad.append(f"shaders/{src.name} is in no build")
        if src.name.endswith("_spv.h") and src.name[:-6] not in {n for n, _, _ in BUILDS}:
            bad.append(f"shaders/{src.name} is no build's")
    # (each header the renderer includes is one of them)
    vk = ROOT / "gpu" / "vk"
    for cpp in sorted(vk.glob("vk_rt*.cpp")):
        for inc in re.findall(r'#include "shaders/(rt_\w+)_spv\.h"', cpp.read_text(encoding="utf-8")):
            if inc not in {n for n, _, _ in BUILDS}:
                bad.append(f"{cpp.name} includes shaders/{inc}_spv.h, no build's")
    if bad:
        for b in bad:
            print("FAIL: " + b + " (tests/test_rt_shaders.py --write <glslangValidator>)")
        sys.exit(1)
    print(f"PASS: the {len(BUILDS)} ray tracing shader headers are made from today's sources")


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--write", metavar="GLSLANG", help="make every header again with this glslangValidator")
    a, _ = p.parse_known_args()
    if a.write:
        write_headers(a.write)
    check()


if __name__ == "__main__":
    main()
