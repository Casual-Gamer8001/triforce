"""The button prompts' font is not written again when the file already holds it (host/prompts.c zstd_raw_same, build_font).

build_font makes the font again at each start and writes it as a zstd frame of raw 128 KB blocks (write_zstd_raw); it comes
out the same, so a start wrote it again for nothing (on a slow disk, a microSD or a hard disk, a start's write). The file is
now read back first and nothing is written when it holds those bytes. zstd_head, zstd_block, write_zstd_raw and
zstd_raw_same are cut from the file and run over files in a folder of the test's own: a file written by write_zstd_raw is
the same (one block, several, the last one short, empty data); other bytes, another length, a damaged header or block
header, bytes after the frame, a missing file or a folder are not; HOS_PROMPTS_REWRITE=1 never says same. build_font asks
it before either of its writes.

    python -I -B tests/test_prompts_write_same.py [--cc clang]
"""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

RUN_ALL_ARGS = ["--cc", "clang"]
ROOT = Path(__file__).resolve().parents[1]


def fail(message):
    raise SystemExit("FAIL: " + message)


def block(source, marker):
    start = source.index(marker)
    end = source.index("{", start) + 1
    depth = 1
    while depth:
        depth += (source[end] == "{") - (source[end] == "}")
        end += 1
    return source[start:end]


FIXTURE = r"""
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <sys/stat.h>
#define INVALID_FILE_ATTRIBUTES 0xFFFFFFFFu
#define FILE_ATTRIBUTE_DIRECTORY 0x10u
typedef unsigned DWORD;
static DWORD GetFileAttributesA(const char *p) {
    struct stat st;
    if (stat(p, &st)) return INVALID_FILE_ATTRIBUTES;
    return S_ISDIR(st.st_mode) ? FILE_ATTRIBUTE_DIRECTORY : 0;
}
#define _ftelli64 ftello
#endif
static void wr32le(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v, p[1] = (uint8_t)(v >> 8), p[2] = (uint8_t)(v >> 16), p[3] = (uint8_t)(v >> 24); }
@CUT@
static int fails;
#define CHECK(c, what) do { if (!(c)) { printf("FAIL: %s\n", what); fails++; } } while (0)
static char dir[1024];
static void path_of(char *out, size_t cap, const char *name) { snprintf(out, cap, "%s/%s", dir, name); }
static void put_raw(const char *name, const uint8_t *b, size_t n) {
    char p[1100];
    path_of(p, sizeof p, name);
    FILE *f = fopen(p, "wb");
    if (n) fwrite(b, 1, n, f);
    fclose(f);
}
static uint8_t *get_raw(const char *name, size_t *n) {
    char p[1100];
    path_of(p, sizeof p, name);
    FILE *f = fopen(p, "rb");
    fseek(f, 0, SEEK_END);
    *n = (size_t)ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *b = malloc(*n + 1);
    if (fread(b, 1, *n, f) != *n) *n = 0;
    fclose(f);
    return b;
}
static int same(const char *name, const uint8_t *data, size_t n) {
    char p[1100];
    path_of(p, sizeof p, name);
    return zstd_raw_same(p, data, n);
}
int main(int argc, char **argv) {
    if (argc < 3) return 2;
    snprintf(dir, sizeof dir, "%s", argv[1]);
    const int rewrite = !strcmp(argv[2], "rewrite");
    static const size_t sizes[] = {0, 1, 1000, 131072, 131073, 300000, 262144};
    for (size_t s = 0; s < sizeof sizes / sizeof sizes[0]; s++) {
        const size_t n = sizes[s];
        uint8_t *data = malloc(n + 1);
        for (size_t i = 0; i < n; i++) data[i] = (uint8_t)(i * 2654435761u >> 13);
        char p[1100];
        path_of(p, sizeof p, "font.zs");
        remove(p);
        CHECK(!same("font.zs", data, n), "a missing file is the same");
        CHECK(write_zstd_raw(p, data, n), "write_zstd_raw failed");
        if (rewrite) {
            CHECK(!same("font.zs", data, n), "HOS_PROMPTS_REWRITE=1: said the same");
            free(data);
            continue;
        }
        CHECK(same("font.zs", data, n), "the file write_zstd_raw wrote is not the same");
        if (n) {   /* (other bytes, same length) */
            data[n / 2] ^= 0x40;
            CHECK(!same("font.zs", data, n), "other bytes are the same");
            data[n / 2] ^= 0x40;
        }
        CHECK(!same("font.zs", data, n ? n - 1 : 0) || !n, "a shorter data is the same");
        size_t fn;
        uint8_t *file = get_raw("font.zs", &fn);
        file[5] ^= 1;   /* (the frame header's window) */
        put_raw("bad.zs", file, fn);
        CHECK(!same("bad.zs", data, n), "a damaged frame header is the same");
        file[5] ^= 1;
        file[10] ^= 1;   /* (the first block's header) */
        put_raw("bad.zs", file, fn);
        CHECK(!same("bad.zs", data, n), "a damaged block header is the same");
        file[10] ^= 1;
        file = realloc(file, fn + 4);
        memcpy(file + fn, "MORE", 4);
        put_raw("bad.zs", file, fn + 4);
        CHECK(!same("bad.zs", data, n), "bytes after the frame are the same");
        free(file);
        free(data);
    }
    CHECK(!same(".", (const uint8_t *)"", 0), "a folder is the same");
    puts(fails ? "FAILED" : "ok");
    return fails != 0;
}
"""


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cc", default="clang")
    args = parser.parse_args()
    cc = shutil.which(args.cc)
    if not cc:
        raise SystemExit("C compiler not found: " + args.cc)
    source = (ROOT / "host" / "prompts.c").read_text(encoding="utf-8")
    try:
        cut = "\n".join(block(source, m) for m in ("static void zstd_head(uint8_t head[10], size_t n) {",
                                                    "static int zstd_block(FILE *o, const uint8_t *data, size_t k, int last) {",
                                                    "static int write_zstd_raw(const char *path, const uint8_t *data, size_t n) {",
                                                    "static int zstd_raw_same(const char *path, const uint8_t *data, size_t n) {"))
        font = block(source, "static int build_font(const char *dir, int face, const char *name, int pad, char *out, size_t cap) {")
    except ValueError as e:
        fail("a function this test cuts is not in host/prompts.c (%s)" % e)
    at = font.find("zstd_raw_same(out, b, (size_t)n) ? 1")
    if at < 0 or not (at < font.find("write_zstd_raw(path, b, (size_t)n)") and at < font.find("write_zstd_raw(out, b, (size_t)n)")):
        fail("build_font does not ask zstd_raw_same before its writes")
    base = {k: v for k, v in os.environ.items() if k != "HOS_PROMPTS_REWRITE"}
    flags = subprocess.CREATE_NO_WINDOW if os.name == "nt" else 0
    with tempfile.TemporaryDirectory(prefix="prompts-same-") as tmp:
        folder = Path(tmp)
        (folder / "fixture.c").write_text(FIXTURE.replace("@CUT@", cut), encoding="utf-8")
        exe = folder / ("fixture.exe" if os.name == "nt" else "fixture")
        built = subprocess.run([cc, "-std=gnu11", "-O1", "-Wall", "-Wextra", "-Werror", "-D_FILE_OFFSET_BITS=64",
                                str(folder / "fixture.c"), "-o", str(exe)], capture_output=True, text=True)
        if built.returncode:
            print(built.stdout + built.stderr)
            fail("the fixture did not build")
        files = folder / "files"
        files.mkdir()
        for mode, env in (("same", base), ("rewrite", dict(base, HOS_PROMPTS_REWRITE="1"))):
            r = subprocess.run([str(exe), str(files), mode], env=env, capture_output=True, text=True, timeout=60,
                               creationflags=flags)
            print(mode + ":", r.stdout.strip())
            if r.returncode:
                fail(mode)
    print("PASS: the prompts' font as written is found the same and not written again; other bytes, lengths, damaged or "
          "longer files, a missing file and a folder are written; HOS_PROMPTS_REWRITE=1 writes it every start")


if __name__ == "__main__":
    main()
