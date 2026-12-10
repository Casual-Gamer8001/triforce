"""The game says at boot when the PC has too little memory and swap for it (host/hos_main.c memory_notice, issue 1241).

On 8 GB of RAM and no swap the game closed before the title with no word of why; adding swap let it play. Memory and
swap (the page file on Windows) together below about 10 GB now give a LOW MEMORY line in the log and a message once at
boot, and the game starts anyway. memory_notice_text and memory_notice are cut into a fixture with hos_log and
MessageBoxA as spies: the threshold at a few sizes, the boot line with this PC's numbers, and no message with
HOS_HEADLESS. The source is checked for the call at boot.
(Triforce, 12-08) An AMD APU's own video memory (the BIOS's UMA frame buffer: a BC-250's 16 GB shared with the GPU, 7.2 GiB
of it reported as RAM) is memory the board has: it counts toward the floor, from a fake /sys/class/drm and /dev/dri and a
fake driver query (the APU's flag), never a discrete card's, another maker's or one the query fails for; the line and the
message say what was counted. Where libdrm's header is installed, the hand-written query is compared with it.

    python -I -B tests/test_low_memory_notice.py [--cc gcc]
"""
import argparse
import os
from pathlib import Path
import subprocess
import tempfile

RUN_ALL_ARGS = ["--cc", "gcc"]

ROOT = Path(__file__).resolve().parents[1]


def block(text, marker):
    if text.count(marker) != 1:
        raise SystemExit("marker not found once: " + marker)
    start = text.index(marker)
    end = text.index("{", start) + 1
    depth = 1
    while depth:
        depth += (text[end] == "{") - (text[end] == "}")
        end += 1
    return text[start:end]


FIXTURE = r"""
#define _GNU_SOURCE
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/sysinfo.h>
#include <dirent.h>      /* ((Triforce, 12-08) the unified GPU memory section: this PC's own cards, read as the game reads them */
#include <fcntl.h>
#include <stdint.h>
#include <sys/ioctl.h>
#include <unistd.h>
#define MB_OK 0
#define MB_ICONWARNING 0x30
static int boxes;
static void hos_log(const char *fmt, ...) {
    va_list a;
    va_start(a, fmt);
    printf("log: "), vprintf(fmt, a), printf("\n");
    va_end(a);
}
static int MessageBoxA(void *w, const char *text, const char *caption, unsigned type) {
    (void)w, (void)text, (void)caption, (void)type;
    return ++boxes;
}
int hos_sdl_load(void) { return 0; }
@@CODE@@
int main(void) {
    /* ((Triforce, 11-18) no swap at all below 40 GB of memory says so too: 16384 + 0 and 32768 + 0 now; 65536 + 0 not) */
    /* ((Triforce, 12-08) the fixture runs on Linux, whose rule since 11-24 is physical RAM alone: 8192 + 2048 warns there, as
       does 8192 with any swap; the table had the RAM-and-swap rule of before, and failed at that case) */
    static const unsigned long long cases[][3] = {
        {8192, 0, 1}, {8192, 2047, 1}, {8192, 2048, 1}, {8192, 32768, 1}, {16384, 0, 1}, {10239, 0, 1}, {10240, 1, 0},
        {32768, 0, 1}, {32768, 1024, 0}, {65536, 0, 0}};
    char text[512];
    for (size_t i = 0; i < sizeof cases / sizeof *cases; i++) {
        const int got = memory_notice_text(cases[i][0], cases[i][1], text, sizeof text);
        printf("case %llu MB + %llu MB swap: %s\n", cases[i][0], cases[i][1], got ? "notice" : "none");
        if (got != (int)cases[i][2]) return printf("FAIL: wrong answer\n"), 1;
        if (got && (!strstr(text, "8.0 GB") && cases[i][0] == 8192)) return printf("FAIL: the text has no size: %s\n", text), 1;
        if (got && cases[i][0] == 32768 && !strstr(text, "page file")) return printf("FAIL: no page file not named: %s\n", text), 1;
    }
    setenv("HOS_HEADLESS", "1", 1);
    memory_notice();
    printf("boxes %d\n", boxes);
    return 0;
}
"""


APU_FIXTURE = r"""
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>
#define MB_OK 0
#define MB_ICONWARNING 0x30
#define CHECK(c, what) do { if (!(c)) { printf("FAIL: %s\n  log: %s\n  box: %s\n", what, last_log, box_text); exit(1); } } while (0)
static unsigned long long ram_mb = 7639, swap_mb = 0;
static int boxes;
static char last_log[1024], box_text[1024];
/* (the memory query, as the notice reads it: sysinfo's three fields) */
struct sysinfo { unsigned long totalram, totalswap; unsigned mem_unit; };
static int sysinfo(struct sysinfo *m) {
    m->totalram = (unsigned long)(ram_mb << 20), m->totalswap = (unsigned long)(swap_mb << 20), m->mem_unit = 1;
    return 0;
}
static void hos_log(const char *fmt, ...) {
    va_list a;
    va_start(a, fmt);
    vsnprintf(last_log, sizeof last_log, fmt, a);
    va_end(a);
}
static int MessageBoxA(void *w, const char *text, const char *caption, unsigned type) {
    (void)w, (void)caption, (void)type;
    snprintf(box_text, sizeof box_text, "%s", text);
    return ++boxes;
}
int hos_sdl_load(void) { return 0; }
/* A fake /sys/class/drm and /dev/dri (a folder each) and a fake driver query: the production code reads them through these */
#define HOS_DRM_SYSFS "@@SYSFS@@"
#define HOS_DRM_DEV "@@DEV@@"
#define HOS_DRM_IOCTL fake_ioctl
static int fake_apu, fake_ioctl_fails;
static int fake_ioctl(int fd, unsigned long request, void *arg) {
    (void)request;
    if (fake_ioctl_fails) return -1;
    struct { uint64_t pointer; uint32_t size, query; } *req = arg;
    char link[64], target[512] = "";
    snprintf(link, sizeof link, "/proc/self/fd/%d", fd);
    if (readlink(link, target, sizeof target - 1) < 0) return -1;
    memset((void *)(uintptr_t)req->pointer, 0, req->size);
    /* (the first card is the APU when fake_apu is set; the second is always a discrete card) */
    if (fake_apu && strstr(target, "renderD128") && req->query == 0x16 && req->size >= 144)
        *(uint64_t *)((char *)(uintptr_t)req->pointer + 136) = 1;
    return 0;
}
/* (the fake cards, made and removed with file calls, never a shell) */
static const char *const fake_nodes[] = {"renderD128", "renderD129"};
static void fake_path(char *out, size_t cap, const char *root, const char *node, const char *sub) {
    if (sub) snprintf(out, cap, "%s/%s/%s", root, node, sub);
    else snprintf(out, cap, "%s/%s", root, node);
}
static int put_file(const char *path, const char *text) {
    FILE *f = fopen(path, "w");
    if (!f) return 0;
    const int ok = fputs(text, f) >= 0;
    return fclose(f) == 0 && ok;
}
static int make_dir(const char *path) { return !mkdir(path, 0700) || errno == EEXIST; }
static void remove_cards(void) {
    char path[4096];
    for (size_t i = 0; i < 2; ++i) {
        fake_path(path, sizeof path, HOS_DRM_SYSFS, fake_nodes[i], "device/vendor"), unlink(path);
        fake_path(path, sizeof path, HOS_DRM_SYSFS, fake_nodes[i], "device/mem_info_vram_total"), unlink(path);
        fake_path(path, sizeof path, HOS_DRM_SYSFS, fake_nodes[i], "device"), rmdir(path);
        fake_path(path, sizeof path, HOS_DRM_SYSFS, fake_nodes[i], NULL), rmdir(path);
        fake_path(path, sizeof path, HOS_DRM_DEV, fake_nodes[i], NULL), unlink(path);
    }
}
static int make_card(size_t which, const char *vendor, unsigned long long vram_bytes) {
    char path[4096], text[64];
    fake_path(path, sizeof path, HOS_DRM_SYSFS, fake_nodes[which], NULL);
    if (!make_dir(path)) return 0;
    fake_path(path, sizeof path, HOS_DRM_SYSFS, fake_nodes[which], "device");
    if (!make_dir(path)) return 0;
    snprintf(text, sizeof text, "%s\n", vendor);
    fake_path(path, sizeof path, HOS_DRM_SYSFS, fake_nodes[which], "device/vendor");
    if (!put_file(path, text)) return 0;
    snprintf(text, sizeof text, "%llu\n", vram_bytes);
    fake_path(path, sizeof path, HOS_DRM_SYSFS, fake_nodes[which], "device/mem_info_vram_total");
    if (!put_file(path, text)) return 0;
    fake_path(path, sizeof path, HOS_DRM_DEV, fake_nodes[which], NULL);
    return put_file(path, "");
}
@@CODE@@
int main(void) {
    /* An APU's own video memory counts toward the floor: 7639 MiB of RAM (31 GiB of swap: the Linux rule is RAM alone), and
       what each fake card keeps for itself */
    static const struct { const char *name, *vendor; unsigned long long vram_mb; int apu, ioctl_fails, second, warn; } gpus[] = {
        {"no card at all: the RAM alone decides", 0, 0, 0, 0, 0, 1},
        {"an APU keeping 8 GiB for itself (a BC-250): 7.5 + 8 GiB is enough", "0x1002", 8192, 1, 0, 0, 0},
        {"exactly the floor (7639 + 2601 = 10240)", "0x1002", 2601, 1, 0, 0, 0},
        {"one MiB under the floor", "0x1002", 2600, 1, 0, 0, 1},
        {"a small carve-out leaves the PC short", "0x1002", 512, 1, 0, 0, 1},
        {"a discrete card's video memory is not system memory", "0x1002", 16384, 0, 0, 0, 1},
        {"only AMD's amdgpu is read", "0x10de", 16384, 1, 0, 0, 1},
        {"a failed driver query keeps the warning", "0x1002", 8192, 1, 1, 0, 1},
        {"a discrete card beside an APU adds nothing", "0x1002", 512, 1, 0, 1, 1},
    };
    unsetenv("HOS_HEADLESS");
    for (size_t i = 0; i < sizeof gpus / sizeof *gpus; ++i) {
        remove_cards();
        CHECK(make_dir(HOS_DRM_SYSFS) && make_dir(HOS_DRM_DEV), "could not make the fake folders");
        if (gpus[i].vendor)
            for (size_t card = 0; card < 1 + (size_t)gpus[i].second; ++card)
                CHECK(make_card(card, card ? "0x1002" : gpus[i].vendor, (card ? 16384ull : gpus[i].vram_mb) << 20),
                      "could not make a fake card");
        ram_mb = 7639, swap_mb = 31 * 1024;
        fake_apu = gpus[i].apu, fake_ioctl_fails = gpus[i].ioctl_fails;
        boxes = 0, last_log[0] = box_text[0] = 0;
        memory_notice();
        printf("%s: %s\n", boxes == gpus[i].warn ? "PASS" : "FAIL", gpus[i].name);
        CHECK(boxes == gpus[i].warn, "wrong warning decision with a GPU's own memory");
        CHECK((strstr(last_log, "LOW MEMORY") != NULL) == gpus[i].warn, "wrong boot log decision with a GPU's own memory");
        if (i == 1) CHECK(strstr(last_log, "7639 MB of memory") && strstr(last_log, "8192 MB the GPU keeps for itself (counted)"),
                          "the boot log does not say what was counted");
        if (gpus[i].warn && gpus[i].apu && !gpus[i].ioctl_fails && !strcmp(gpus[i].vendor ? gpus[i].vendor : "", "0x1002"))
            CHECK(strstr(box_text, "keeps for itself"), "the warning does not say it counted the GPU's own memory");
    }
    remove_cards();
    return 0;
}
"""
ABI = r"""
#include <dirent.h>
#include <fcntl.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <libdrm/amdgpu_drm.h>
@@CODE@@
_Static_assert(HOS_AMDGPU_FLAGS_AT == offsetof(struct drm_amdgpu_info_device, ids_flags), "ids_flags moved");
_Static_assert(sizeof(struct hos_amdgpu_info) == sizeof(struct drm_amdgpu_info), "the query's size changed");
_Static_assert(HOS_AMDGPU_DEV_INFO_QUERY == AMDGPU_INFO_DEV_INFO, "the device-info query changed");
_Static_assert(HOS_AMDGPU_FUSION == AMDGPU_IDS_FLAGS_FUSION, "the APU flag changed");
_Static_assert(HOS_AMDGPU_INFO_REQUEST == DRM_IOCTL_AMDGPU_INFO, "the info ioctl changed");
int main(void) { return 0; }
"""


def apu_cases(cc, src, tmp):
    """((Triforce, 12-08) the unified GPU memory section, memory_notice_text and memory_notice over fake cards (Linux)"""
    begin, end = "/* unified GPU memory: begin */", "/* unified GPU memory: end */"
    if begin not in src or end not in src:
        raise SystemExit("FAIL: host/hos_main.c has no unified GPU memory section: an APU's own memory is not counted")
    unified = src[src.index(begin):src.index(end) + len(end)]
    define = next(line for line in src.splitlines() if line.startswith("#define HOS_MEMORY_NEEDED_MB"))
    code = "\n".join((define, unified, block(src, "static int memory_notice_text("), block(src, "static void memory_notice(void) {")))
    sysfs, dev = (tmp / "sys-class-drm").as_posix(), (tmp / "dev-dri").as_posix()
    c, exe = tmp / "apu.c", tmp / "apu"
    c.write_text(APU_FIXTURE.replace("@@CODE@@", code).replace("@@SYSFS@@", sysfs).replace("@@DEV@@", dev), encoding="utf-8")
    r = subprocess.run([cc, "-std=gnu11", "-O1", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function", str(c), "-o", str(exe)],
                       capture_output=True, text=True, timeout=120)
    if r.returncode:
        print(r.stdout + r.stderr)
        raise SystemExit("the APU fixture did not build")
    r = subprocess.run([str(exe)], capture_output=True, text=True, timeout=30)
    print(r.stdout, end="")
    if r.returncode:
        raise SystemExit("FAIL: memory_notice with a GPU's own memory")
    if Path("/usr/include/libdrm/amdgpu_drm.h").exists():
        c, exe = tmp / "abi.c", tmp / "abi"
        c.write_text(ABI.replace("@@CODE@@", unified), encoding="utf-8")
        r = subprocess.run([cc, "-std=gnu11", "-Wall", "-Wno-unused-function", str(c), "-o", str(exe)],
                           capture_output=True, text=True, timeout=120)
        if r.returncode:
            print(r.stdout + r.stderr)
            raise SystemExit("FAIL: the AMD driver query does not match the kernel's header")
        print("PASS: the AMD driver query matches libdrm's header")
    else:
        print("note: no libdrm headers here; the driver query's layout was not compared with the kernel's")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cc", default="gcc")
    args = parser.parse_args()
    src = (ROOT / "host" / "hos_main.c").read_text(encoding="utf-8")
    boot = src.index('hos_log("boot: image %zu MB')
    call = src.find("memory_notice();", boot)
    if call < 0 or call > src.index("hos_mods_init(image);", boot):
        raise SystemExit("FAIL: the game does not check its memory at boot")
    if "#include <sys/sysinfo.h>" not in src:
        raise SystemExit("FAIL: host/hos_main.c reads Linux's memory without <sys/sysinfo.h>")
    if os.name == "nt":
        print("PASS (source only): the fixture reads Linux's memory")
        return
    define = next(line for line in src.splitlines() if line.startswith("#define HOS_MEMORY_NEEDED_MB"))
    begin, end = "/* unified GPU memory: begin */", "/* unified GPU memory: end */"
    unified = src[src.index(begin):src.index(end) + len(end)] if begin in src and end in src else ""
    code = "\n".join((define, unified, block(src, "static int memory_notice_text("), block(src, "static void memory_notice(void) {")))
    with tempfile.TemporaryDirectory(prefix="low-memory-") as tmp:
        c, exe = Path(tmp) / "fixture.c", Path(tmp) / "fixture"
        c.write_text(FIXTURE.replace("@@CODE@@", code), encoding="utf-8")
        r = subprocess.run([args.cc, "-std=gnu11", "-O1", str(c), "-o", str(exe)], capture_output=True, text=True, timeout=120)
        if r.returncode:
            print(r.stdout + r.stderr)
            raise SystemExit("the fixture did not build")
        r = subprocess.run([str(exe)], capture_output=True, text=True, timeout=30)
        print(r.stdout, end="")
        if r.returncode or "boxes 0" not in r.stdout or "MB of swap" not in r.stdout:
            raise SystemExit("FAIL: memory_notice")
        apu_cases(args.cc, src, Path(tmp))
    print("PASS: below ~10 GB of memory and swap the log and a message say so; with HOS_HEADLESS no message; an AMD APU's own "
          "memory counts toward the floor")


if __name__ == "__main__":
    main()
