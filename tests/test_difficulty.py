"""Gameplay > Mechanics > Difficulty (host/oot_difficulty.c): the Lesser Enemies, Mini-Bosses and Bosses pages' HP, DMG and Speed
Modifiers, each named one's own while its Use Override is On, applied offline as they are (100% + the modifier); no game.

- The harness builds host/oot_difficulty.c over a small guest memory and runs hook S: an enemy's sum divided by its percent with
  the rest carried, Link's multiplied by the DMG percent of the named one his hit record names (its kind's General one while its
  Use Override is Off, its own while On), nothing scaled at the game's own (0) or while NetPlay's lobby plays its own.
- The sources: the hook goes in at the Life step's S before NetPlay's, the frame runs at Link's update, the speeds go through
  host/hos_main.c's controller list, NetPlay steps it aside only while its lobby's scaling is in, the rows keep their keys and
  are kept in triforce_options.ini.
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
HOST = ROOT / "host"
VK = ROOT / "gpu" / "vk"
NX2 = ROOT / "nx2"

failures = []


def check(ok, what):
    if not ok:
        failures.append(what)
        print("FAIL:", what)


HOS_H = r'''
#include <stdint.h>
#include <stddef.h>
#define GUEST_BASE 0x80000000ULL
#define GUEST_SIZE 0x100000ULL
extern uint8_t guest_mem[];
static inline void *hos_guest_range(uint64_t a, uint64_t n) {
    return a >= GUEST_BASE && n <= GUEST_SIZE && a - GUEST_BASE <= GUEST_SIZE - n ? guest_mem + (a - GUEST_BASE) : NULL;
}
#define GP(a) ((void *)(guest_mem + ((uint64_t)(a) - GUEST_BASE)))
int64_t hos_now_ns(void);
'''

HARNESS = r'''
#include "oot_difficulty.c"
#include <stdio.h>
uint8_t guest_mem[GUEST_SIZE];
static int64_t clock_ns = 1000000000LL;
int64_t hos_now_ns(void) { return clock_ns; }
static int opt[16384];
int rx_option(int id, int otherwise) { return id >= 0 && id < 16384 && opt[id] >= 0 ? opt[id] : otherwise; }
static uint64_t link_actor;
uint64_t oot_link_actor(void) { return link_actor; }
static size_t speeds_n = 99;
void hos_oot_enemy_speed_set(const uint64_t *c, const uint32_t *p, size_t n) { (void)c, (void)p; speeds_n = n; }
static void w64(uint64_t a, uint64_t v) { memcpy(GP(a), &v, 8); }
static void w32(uint64_t a, uint32_t v) { memcpy(GP(a), &v, 4); }
static int failures;
#define CHECK(x) do { if (!(x)) { printf("FAIL line %d: %s\n", __LINE__, #x); failures++; } } while (0)
static void frame(void) { clock_ns += 16000000LL, hos_oot_difficulty_frame(0); }
int main(void) {
    for (int i = 0; i < 16384; i++) opt[i] = -1;
    /* (Link: his components at +0x270, his Life at +0x2b8; the Deku Baba that hits him: its name at +0x260, present (4) at +0x2c) */
    const uint64_t link = GUEST_BASE + 0x1000, comps = GUEST_BASE + 0x2000, life = GUEST_BASE + 0x3000, handle = GUEST_BASE + 0x4000,
                   baba = GUEST_BASE + 0x5000, name = GUEST_BASE + 0x6000, keese = GUEST_BASE + 0x7000, kname = GUEST_BASE + 0x8000;
    w64(link + 0x270, comps), w64(comps + 0x2b8, life), w64(life + 0x240, handle), w64(handle + 0x40, baba);
    w32(baba + 0x2c, 4), w64(baba + 0x260, name), memcpy(GP(name), "Enemy_Dekubaba", 15);
    w32(keese + 0x2c, 4), w64(keese + 0x260, kname), memcpy(GP(kname), "Enemy_Unknown_Thing", 20);
    link_actor = link;
    const int t = oot_target_of("Enemy_Dekubaba");
    CHECK(t >= 0 && oot_target_kind(t) == OOT_TGT_ENEMY);
    /* (all at the game's own: Link listed at 100%, nothing changed) */
    frame();
    CHECK(hos_oot_difficulty_life_step(life, 12, 2) == 2);
    CHECK(speeds_n == 0);
    /* (the lesser enemies' DMG 1.00: 200%; the Deku Baba's own 3.00 with its Use Override Off: the General one) */
    opt[HOS_OPT_NP_ENEMY_DAMAGE] = 100;
    opt[HOS_OPT_NP_TARGET_BASE + t * 6 + 2] = 300, opt[HOS_OPT_NP_TARGET_ON_BASE + t] = 0;
    clock_ns += SCAN_NS, frame();
    CHECK(hos_oot_difficulty_life_step(life, 12, 2) == 4);
    /* (its Use Override On: its own, 400%) */
    opt[HOS_OPT_NP_TARGET_ON_BASE + t] = 1;
    clock_ns += SCAN_NS, frame();
    CHECK(hos_oot_difficulty_life_step(life, 12, 2) == 8);
    /* (On with its own at 0: the game's own for it, not the General one) */
    opt[HOS_OPT_NP_TARGET_BASE + t * 6 + 2] = 0;
    clock_ns += SCAN_NS, frame();
    CHECK(hos_oot_difficulty_life_step(life, 12, 2) == 2);
    /* (a hit by one that is no named enemy: the kind's General one) */
    w64(handle + 0x40, keese);
    CHECK(hos_oot_difficulty_life_step(life, 12, 2) == 4);
    /* (a heal or nothing: left alone; another Life: not listed) */
    CHECK(hos_oot_difficulty_life_step(life, 12, -3) == -3 && hos_oot_difficulty_life_step(life, 12, 0) == 0);
    CHECK(hos_oot_difficulty_life_step(GUEST_BASE + 0x9000, 12, 2) == 2);
    /* (decimal: 140%, the hundredths carried: 1, 1, 2, 1, 2 for five 1s) */
    opt[HOS_OPT_NP_ENEMY_DAMAGE] = 40;
    clock_ns += SCAN_NS, frame();
    static const int want[5] = {1, 1, 2, 1, 2};
    for (int i = 0; i < 5; i++) CHECK(hos_oot_difficulty_life_step(life, 12, 1) == want[i]);
    /* (NetPlay's lobby plays its own: none here, and again once it has not said so lately) */
    hos_oot_difficulty_lobby();
    frame();
    CHECK(hos_oot_difficulty_life_step(life, 12, 2) == 2);
    clock_ns += STALE_NS + 1, frame();
    CHECK(hos_oot_difficulty_life_step(life, 12, 5) == 7);
    /* (not published lately: as it was) */
    clock_ns += STALE_NS + 1;
    CHECK(hos_oot_difficulty_life_step(life, 12, 5) == 5);
    /* (an enemy's divided: published as the frame does, 200%) */
    uint64_t lives[1] = {GUEST_BASE + 0xa000};
    uint32_t pct[1] = {200};
    uint8_t mul[1] = {0};
    scale_set(lives, pct, mul, 1);
    CHECK(hos_oot_difficulty_life_step(lives[0], 10, 1) == 0 && hos_oot_difficulty_life_step(lives[0], 10, 1) == 1 &&
          hos_oot_difficulty_life_step(lives[0], 10, 5) == 2);
    CHECK(pct_of(0) == 100 && pct_of(20) == 120 && pct_of(1000) == 1100 && pct_of(5000) == PCT_MOST);
    printf("DIFFICULTY %d\n", failures);
    return failures ? 1 : 0;
}
'''


def api_enums():
    """the enums of vk_api.h the engine reads, as they are there"""
    api = (VK / "vk_api.h").read_text(encoding="utf-8")
    out = []
    for name in ("HOS_OPT_NP_SCALING", "HOS_OPT_NP_TARGET_BASE", "HOS_OPT_NP_TARGET_ON_BASE",
                 "HOS_OPT_NP_MINI_SET"):
        m = re.search(r"enum \{[^}]*\b%s\b[^}]*\};" % name, api)
        check(m is not None, "vk_api.h: no %s" % name)
        if m:
            out.append(re.sub(r"/\*.*?\*/", "", m.group(0), flags=re.S))
    return "\n".join(dict.fromkeys(out)) + "\n"


def build_and_run(cc, tmp):
    (tmp / "host").mkdir()
    (tmp / "gpu" / "vk").mkdir(parents=True)
    shutil.copy(HOST / "oot_difficulty.c", tmp / "host" / "oot_difficulty.c")
    shutil.copy(HOST / "oot_targets.h", tmp / "host" / "oot_targets.h")
    (tmp / "host" / "hos.h").write_text(HOS_H, encoding="utf-8")
    (tmp / "gpu" / "vk" / "vk_api.h").write_text(api_enums(), encoding="utf-8")
    (tmp / "host" / "harness.c").write_text(HARNESS, encoding="utf-8")
    exe = tmp / ("harness.exe" if os.name == "nt" else "harness")
    cmd = cc.split() + ["-std=gnu11", "-O1", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function", "-I", str(tmp / "host"),
                        str(tmp / "host" / "harness.c"), "-o", str(exe), "-lm"]
    built = subprocess.run(cmd, capture_output=True, text=True)
    if built.returncode:
        print(built.stdout, built.stderr)
        check(False, "the harness does not build")
        return
    ran = subprocess.run([str(exe)], capture_output=True, text=True)
    print(ran.stdout.strip())
    check(ran.returncode == 0 and "DIFFICULTY 0" in ran.stdout, "hook S's Difficulty")


def sources():
    hooks = (NX2 / "oot_difficulty.py").read_text(encoding="utf-8")
    check("hos_oot_difficulty_life_step(c->x[19], df_life, (int32_t)(uint32_t)c->x[9])" in hooks and "(0x49dcb0, 0x0b090149)" in hooks and
          'lifter.after[pc] = text + ("\\n" + lifter.after[pc] if pc in lifter.after else "")' in hooks,
          "nx2/oot_difficulty.py: hook S is not the Difficulty's, at the Life step's sum, first")
    lift = (NX2 / "lift.py").read_text(encoding="utf-8")
    check("oot_difficulty.install(L, img," in lift, "nx2/lift.py: the Difficulty's hook is not installed")
    main = (HOST / "hos_main.c").read_text(encoding="utf-8")
    check("hos_oot_difficulty_frame(events && recomp_load64(c, events + 104) ? 1 : 0);" in main and
          "void hos_oot_enemy_speed_set(" in main, "hos_main.c: the Difficulty's frame is not at Link's update, or no speed list")
    mobs = HOST / "netplay_mobs.c"
    if mobs.exists():
        check("if (have) hos_oot_difficulty_lobby(), hos_oot_enemy_speed_set(" in mobs.read_text(encoding="utf-8"),
              "netplay_mobs.c: NetPlay's lobby does not put the Difficulty's own aside, or clears the speeds outside a lobby")
    menu = (VK / "vk_menu.cpp").read_text(encoding="utf-8")
    for key in ("np_enemy_hp_scale", "np_enemy_damage_scale", "np_enemy_speed_scale", "np_boss_hp_scale", "np_boss_damage_scale",
                "np_boss_speed_scale"):
        check('"%s"}' % key in menu, "vk_menu.cpp: no row saved as %s" % key)
    check('{TAB_DF_ONE, "Use Override", &df_one_none[1], 0, 1, 1, tx_onoff,' in menu and 'kDfEnemyRow[] = "Lesser Enemies"' in menu,
          "vk_menu.cpp: no Use Override row, or the Lesser Enemies page")
    check('put(std::string("np_t_") + oot_target_slug(t), b);' in menu, "vk_menu.cpp: the overrides are not in triforce_options.ini")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--cc", default=os.environ.get("CC", "cc"))
    a = ap.parse_args()
    sources()
    tmp = Path(tempfile.mkdtemp())
    try:
        build_and_run(a.cc, tmp)
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    if failures:
        print("%d FAILED" % len(failures))
        return 1
    print("PASS: Difficulty: hook S (an enemy's HP divided, Link's DMG multiplied by his attacker's own while its Use Override is On, "
          "its kind's else; none while NetPlay's lobby plays its own), the hook first at the Life step, the frame at Link's update, "
          "the rows' keys in triforce_options.ini")
    return 0


if __name__ == "__main__":
    sys.exit(main())
