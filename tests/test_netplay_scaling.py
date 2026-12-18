"""NetPlay's lobby scaling (Amber's 12-11 rows): the NetPlay tab's six rows (enemy HP, damage and speed; boss HP, damage and
speed: sliders 0.00 to 10.00 by 0.05, and the Enemy and Boss Scale rows: Static, Add Per Player, Times Player, Amber's 12-12 rule), said by the lobby's maker as NP_EV_LOBBY_PLAY and applied in the
Life step's hook S (host/netplay.c the network, host/netplay_mobs.c the game's thread, host/netplay_mobs_hooks.c the hook,
gpu/vk the rows; no game).

- The protocol: NP_EV_LOBBY_PLAY is an event kind of its own (not an enemies' one: every server relays it to the lobby), its
  entry NpLobbyPlay of 16 bytes (a version 3's 8 and a 4's 10 still read); NpRules stays 4 bytes (the servers check its size).
- The harness builds host/netplay_mobs_hooks.c and runs hook S: an enemy's sum divided by its percent with the rest carried
  to its next step in hundredths (1 + 1 at 200%: 0 then 1; 140%: 0, 1, 1, ...), our Link's multiplied the same way, a heal or
  nothing left alone, a component not listed or a table not published lately left alone, a slot taken by another component starts
  its carry at 0, 100% or less is never listed.
- The sources: the maker's six rows are read from the options when it makes the lobby; the maker says them every 3 s, a
  player holding them after 6 s heard of nothing (and half a second more each player id); a maker never takes another's;
  a join forgets them unless we made the lobby; the game's side scales the enemies we run (a boss by the boss row) and our
  Link's damage (the boss row while a boss is awake), each frame in a lobby; the menu has the six rows with their keys.
"""
import argparse
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

RUN_ALL_ARGS = ["--cc", "gcc"]

ROOT = Path(__file__).resolve().parents[1]
HOST = ROOT / "host"
VK = ROOT / "gpu" / "vk"

failures = []


def check(ok, what):
    if not ok:
        failures.append(what)
        print("FAIL:", what)


HARNESS = r'''
#include "netplay_mobs_hooks.c"
uint32_t hos_netplay_attacker_pct(uint64_t life, uint32_t pct) { (void)life; return pct; }
#include <stdio.h>
static int failures;
#define CHECK(x) do { if (!(x)) { printf("FAIL line %d: %s\n", __LINE__, #x); failures++; } } while (0)
int main(void) {
    const uint64_t enemy = 0x80001000ULL, link = 0x80002000ULL, other = 0x80003000ULL;
    /* (nothing published: as it was) */
    CHECK(hos_netplay_mobs_life_step(enemy, 10, 3) == 3);
    uint64_t lives[3] = {enemy, link, other};
    uint32_t pct[3] = {200, 300, 100};
    uint8_t mul[3] = {0, 1, 0};
    hos_netplay_mobs_beat();
    hos_netplay_mobs_scale_set(lives, pct, mul, 3);
    CHECK(hos_netplay_mobs_life_step(enemy, 10, 1) == 0);   /* (1 at 2x: 0, the 1 kept) */
    CHECK(hos_netplay_mobs_life_step(enemy, 10, 1) == 1);   /* (then 1) */
    CHECK(hos_netplay_mobs_life_step(enemy, 10, 5) == 2);   /* (5: 2, 1 kept) */
    CHECK(hos_netplay_mobs_life_step(enemy, 10, 1) == 1);
    CHECK(hos_netplay_mobs_life_step(enemy, 10, 0) == 0 && hos_netplay_mobs_life_step(enemy, 10, -4) == -4);   /* (nothing, a heal) */
    CHECK(hos_netplay_mobs_life_step(link, 12, 2) == 6);   /* (our Link at 3x) */
    CHECK(hos_netplay_mobs_life_step(other, 10, 4) == 4);  /* (100% is never listed) */
    CHECK(hos_netplay_mobs_life_step(0x80004000ULL, 10, 4) == 4);   /* (not listed) */
    /* (another component in the enemy's slot: its carry starts at 0) */
    CHECK(hos_netplay_mobs_life_step(enemy, 10, 1) == 0);   /* (1 kept for the enemy) */
    uint64_t two[1] = {other};
    uint32_t f2[1] = {200};
    uint8_t m2[1] = {0};
    hos_netplay_mobs_scale_set(two, f2, m2, 1);
    CHECK(hos_netplay_mobs_life_step(other, 10, 1) == 0);   /* (not the enemy's kept 1) */
    CHECK(hos_netplay_mobs_life_step(enemy, 10, 4) == 4);   /* (the enemy no longer listed) */
    /* (not published in the last 4 heads: as it was) */
    for (int i = 0; i < 6; i++) hos_netplay_mobs_beat();
    CHECK(hos_netplay_mobs_life_step(other, 10, 6) == 6);
    uint32_t cn[3];
    hos_netplay_mobs_scale_counts(cn);
    CHECK(cn[1] == 6 && cn[2] == 1 && cn[0] == 7);
    /* (a decimal setting: 140% (0.2 a player, 2 players); the enemy's hits 1 at a time come through as 0, 1, 1, 0, 1, 1, 1 (5 of 7),
       our Link's as 1, 1, 2, 1, 2 (7 of 5)) */
    uint64_t fr[2] = {enemy, link};
    uint32_t fp[2] = {140, 140};
    uint8_t fm[2] = {0, 1};
    hos_netplay_mobs_beat();
    hos_netplay_mobs_scale_set(fr, fp, fm, 2);
    int got = 0, raised = 0;
    static const int want_e[7] = {0, 1, 1, 0, 1, 1, 1};
    for (int i = 0; i < 7; i++) {
        const int32_t r = hos_netplay_mobs_life_step(enemy, 10, 1);
        CHECK(r == want_e[i]);
        got += r;
    }
    CHECK(got == 5);
    static const int want_l[5] = {1, 1, 2, 1, 2};
    for (int i = 0; i < 5; i++) {
        const int32_t r = hos_netplay_mobs_life_step(link, 12, 1);
        CHECK(r == want_l[i]);
        raised += r;
    }
    CHECK(raised == 7);
    uint32_t big[1] = {4001};
    hos_netplay_mobs_scale_set(fr, big, fm, 1);   /* (past 40x: taken as a mistake) */
    CHECK(hos_netplay_mobs_life_step(enemy, 10, 3) == 3);
    /* (under 100%: an enemy's damage raised, our Link's cut; under 5% taken as a mistake) */
    uint32_t half[2] = {50, 50};
    hos_netplay_mobs_scale_set(fr, half, fm, 2);
    CHECK(hos_netplay_mobs_life_step(enemy, 10, 3) == 6 && hos_netplay_mobs_life_step(link, 12, 3) == 1 && hos_netplay_mobs_life_step(link, 12, 1) == 1);
    uint32_t tiny[1] = {4};
    hos_netplay_mobs_scale_set(fr, tiny, fm, 1);
    CHECK(hos_netplay_mobs_life_step(enemy, 10, 3) == 3);
    printf("SCALING %d\n", failures);
    return failures ? 1 : 0;
}
'''


def build_and_run(cc, tmp):
    shutil.copy(HOST / "netplay_mobs_hooks.c", tmp / "netplay_mobs_hooks.c")
    (tmp / "harness.c").write_text(HARNESS, encoding="utf-8")
    exe = tmp / ("harness.exe" if os.name == "nt" else "harness")
    cmd = cc.split() + ["-std=gnu11", "-O1", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function", "-I", str(tmp),
                        str(tmp / "harness.c"), "-o", str(exe)]
    built = subprocess.run(cmd, capture_output=True, text=True)
    if built.returncode:
        print(built.stdout, built.stderr)
        check(False, "the harness does not build")
        return
    ran = subprocess.run([str(exe)], capture_output=True, text=True)
    print(ran.stdout.strip())
    check(ran.returncode == 0 and "SCALING 0" in ran.stdout, "hook S's scaling")


def sources():
    proto = (HOST / "netplay_proto.h").read_text(encoding="utf-8")
    check("NP_EV_LOBBY_PLAY = 15," in proto and '_Static_assert(sizeof(NpLobbyPlay) == 16' in proto and "#define NP_LOBBY_PLAY_V3 8" in proto and "#define NP_LOBBY_PLAY_V4 10" in proto,
          "netplay_proto.h: NP_EV_LOBBY_PLAY is not 15, or NpLobbyPlay not 16 bytes (a version 3's 8, a 4's 10)")
    check('_Static_assert(sizeof(NpRules)' not in proto or 'sizeof(NpRules) == 4' in proto, "netplay_proto.h: NpRules changed size")
    entry = proto[proto.index("static inline size_t np_obj_entry"):]
    entry = entry[:entry.index("\n}") + 2]
    check("NP_EV_LOBBY_PLAY" not in entry, "netplay_proto.h: NP_EV_LOBBY_PLAY is an enemies' event")

    net = (HOST / "netplay.c").read_text(encoding="utf-8")
    create = net[net.index("case NP_CREATE_ASK:"):]
    create = create[:create.index("return send_frame(conn.fd, NP_CREATE, create, sizeof create);")]
    make = net[net.index("static NpLobbyPlay make_play(void) {"):]
    make = make[:make.index("\n}\n")]
    check("make_play()" in create, "netplay.c: the lobby is not made with the Settings rows' play")
    for key in ("np_enemy_hp_scale", "np_enemy_damage_scale", "np_enemy_speed_scale", "np_boss_hp_scale", "np_boss_damage_scale",
                "np_boss_speed_scale", "np_enemy_scale_mode", "np_boss_scale_mode", "np_enemy_damage_mode", "np_enemy_speed_mode",
                "np_boss_damage_mode", "np_boss_speed_mode", "np_friendly_fire"):
        check('"%s"' % key in make, "netplay.c: the lobby's play is made without its %s row" % key)
    check("play_making = 1" in create, "netplay.c: making a lobby does not make us its play's maker")
    joined = net[net.index("case NP_JOINED: {"):]
    joined = joined[:joined.index("return 1;")]
    check("play_maker = play_making, play_making = 0, play_have = play_maker" in joined, "netplay.c: a join keeps another lobby's play")
    recv = net[net.index("(p[1] | p[2] << 8) == NP_EV_LOBBY_PLAY"):]
    recv = recv[:recv.index("} else if")]
    check("!play_maker" in recv and "lp.version == 5 : n == 3 + NP_LOBBY_PLAY_V4 ? lp.version == 4 : lp.version >= 1 && lp.version <= 3;" in recv and "v <= NP_PLAY_STEPS_MOST ? v : 0" in recv and
          "lp.version == 1 ? (v <= 3 ? 20 * v : 0) : lp.version == 2 ? (v <= 100 ? 2 * v : 0)" in recv and "mine.version = 5;" in make and '"np_bleedout"' in make and '"np_fairy_recharge"' in make and '"np_fairy_heal"' in make and
          "(v + 2) / 5" in make and "np_set_row_mode(&mine, k," in make and "np_set_row_mode(&lp, k," in recv,
          "netplay.c: the maker takes another's play, or one unchecked")
    say = net[net.index("(the lobby's play: said by its maker every 3 s"):]
    say = say[:say.index("if (alive && my_id && scene_sent && now >= next_objs)")]
    check("now - play_said_at >= (moved ? 0 : 3000000000LL)" in say and "6000000000LL + 500000000LL * (int64_t)my_id" in say and
          "(play_maker || now - play_heard_at >= quiet)" in say, "netplay.c: the play is not said every 3 s by its maker, or by one holder")
    check("look && play_maker && play_have && memcmp(&rows_now, &play_now, sizeof rows_now)" in say and "if (play_maker) lp.modes |= NP_PLAY_FROM_HOST;" in say,
          "netplay.c: the host's changed rows not said at once, or not marked as the host's")
    check("(lp.modes & NP_PLAY_FROM_HOST)) play_host = p[0];" in recv and "lp.modes &= NP_PLAY_FRIENDLY_FIRE;" in recv,
          "netplay.c: the host not learned from its play, or Friendly Fire dropped")

    mobs = (HOST / "netplay_mobs.c").read_text(encoding="utf-8")
    frame = mobs[mobs.index("static void scaling_frame(int event, int64_t now, int probe) {"):]
    frame = frame[:frame.index("\n}\n")]
    check("o->role != NPM_OWNER" in frame and "hp_boss : hp_enemy" in frame and "component(o->actor, 0x2b8)" in frame,
          "netplay_mobs.c: scaling an enemy we do not run, or a boss by the enemy row")
    check("boss_awake ? NP_PLAY_BOSS_DAMAGE : NP_PLAY_ENEMY_DAMAGE" in frame and "mul[n] = 1" in frame and "row_pct(s[drow], md[drow], players)" in frame,
          "netplay_mobs.c: our Link's damage not by the boss row while a boss is awake")
    check("players = 1 + __builtin_popcount(hos_netplay_audience());" in frame, "netplay_mobs.c: the players in the map not counted (the others and us)")
    each = mobs[mobs.index("if (session && !paused) {   /* (each frame"):]
    check(each.index("scaling_frame(event, now, probe);") < each.index("put_pose(c, w);"), "netplay_mobs.c: the scaling does not run each frame in a lobby")

    main = (HOST / "hos_main.c").read_text(encoding="utf-8")
    cct = main[main.index("void hos_oot_cct_speed(Ctx *c, uint64_t controller, int per_second) {"):]
    cct = cct[:cct.index("\n}\n")]
    check("enemy_speed_ctl[i], __ATOMIC_RELAXED) != controller" in cct and "<= 30.0f" in cct and cct.index("enemy_speed_n") <
          cct.index("hos_move_stick_held"), "hos_main.c: an enemy's forward speed not scaled by its row, or past 30 m/s")
    check("hos_oot_enemy_speed_set(ctls, pcts, (size_t)nc);" in frame + mobs and "static uint64_t cct_of(uint64_t actor) {" in mobs and
          "ld64(p) == CCT_VTABLE" in mobs, "netplay_mobs.c: the enemies we run are not sped up through their controllers")
    rp = mobs[mobs.index("static uint32_t row_pct(uint8_t steps, unsigned mode, int players) {"):]
    rp = rp[:rp.index("\n}\n")]
    check("100u + (mode == NP_PLAY_MODE_STATIC ? v : mode == NP_PLAY_MODE_TIMES_PLAYER ? v * p : v * (p - 1u))" in rp and "v = 5u * steps" in rp,
          "netplay_mobs.c: a row's multiplier is not Amber's Static / Add Per Player / Times Player")
    check("NP_PLAY_MODE_STATIC = 0, NP_PLAY_MODE_ADD_PER_PLAYER = 1, NP_PLAY_MODE_TIMES_PLAYER = 2" in proto, "netplay_proto.h: the modes")
    check("rates_frame(sped, sped_keys, sped_by, ns);" in frame + mobs and "sp != 100 && !event" in mobs and
          "if (cur == rates[j].wrote) base = rates[j].base;" in mobs and "memcpy(GP(rates[j].slot + 0xd4), &rates[j].base, 4);" in mobs,
          "netplay_mobs.c: the enemies we run do not play their animations faster by their speed row, or keep it in our events")
    menu = (VK / "vk_menu.cpp").read_text(encoding="utf-8")
    at = -1
    for tab, rows in (("TAB_DF_ENEMY", (("np_scaling", "np_enemy_hp_scale", "np_enemy_scale_mode", "np_enemy_scale_mode"),
                                         ("np_enemy_damage", "np_enemy_damage_scale", "np_enemy_dmg_mode", "np_enemy_damage_mode"),
                                         ("np_enemy_speed", "np_enemy_speed_scale", "np_enemy_speed_mode", "np_enemy_speed_mode"))),
                      ("TAB_DF_BOSS", (("np_boss_hp", "np_boss_hp_scale", "np_boss_scale_mode", "np_boss_scale_mode"),
                                        ("np_boss_damage", "np_boss_damage_scale", "np_boss_dmg_mode", "np_boss_damage_mode"),
                                        ("np_boss_speed", "np_boss_speed_scale", "np_boss_speed_mode", "np_boss_speed_mode")))):
        sat = -1
        for (field, key, mfield, mkey), (sname, mname) in zip(rows, (("HP Modifier", "HP Scale"), ("DMG Modifier", "DMG Scale"),
                                                                     ("Speed Modifier", "Speed Scale"))):
            slider = '{%s, "%s", &opts.%s, 0, 1000, 5, tx_np_scale,' % (tab, sname, field)
            mode = '{TAB_NP_DIFF, "%s", &opts.%s, 0, 2, 1, tx_np_scale_mode,' % (mname, mfield)
            check(slider in menu and '"%s"}' % key in menu and mode in menu and '"%s"}' % mkey in menu, "vk_menu.cpp: no %s %s / NetPlay %s" % (tab, sname, mname))
            check(sat < menu.find(slider) and at < menu.find(mode), "vk_menu.cpp: %s's rows not in Amber's order (HP, DMG, Speed)" % tab)
            sat, at = menu.find(slider), menu.find(mode)
    check('{TAB_DF_ENEMY, TAB_DIFFICULTY, kDfEnemyRow, kDfEnemyRow}' in menu and '{TAB_DF_BOSS, TAB_DIFFICULTY, kDfBossRow, kDfBossRow}' in menu and
          '{TAB_NP_DIFF, TAB_NETPLAY, kNpDiffRow, kNpDiffRow}' in menu,
          "vk_menu.cpp: the Modifiers are not Gameplay's Difficulty pages, or the Scales not NetPlay's Difficulty page")
    api = (VK / "vk_api.h").read_text(encoding="utf-8")
    check("HOS_OPT_NP_ENEMY_DAMAGE = 4098" in api and "HOS_OPT_NP_BOSS_SPEED = 4102" in api and "HOS_OPT_NP_ENEMY_SCALE_MODE = 4103" in api and
          "HOS_OPT_NP_BOSS_SCALE_MODE = 4104" in api and "HOS_OPT_NP_ENEMY_DMG_MODE = 4105" in api and "HOS_OPT_NP_BOSS_SPEED_MODE = 4108" in api,
          "vk_api.h: the rows' options")
    replay = (VK / "vk_replay.cpp").read_text(encoding="utf-8")
    for opt, field in (("HOS_OPT_NP_ENEMY_DAMAGE", "np_enemy_damage"), ("HOS_OPT_NP_ENEMY_SPEED", "np_enemy_speed"),
                       ("HOS_OPT_NP_BOSS_HP", "np_boss_hp"), ("HOS_OPT_NP_BOSS_DAMAGE", "np_boss_damage"),
                       ("HOS_OPT_NP_BOSS_SPEED", "np_boss_speed"), ("HOS_OPT_NP_ENEMY_SCALE_MODE", "np_enemy_scale_mode"),
                       ("HOS_OPT_NP_BOSS_SCALE_MODE", "np_boss_scale_mode"), ("HOS_OPT_NP_ENEMY_DMG_MODE", "np_enemy_dmg_mode"),
                       ("HOS_OPT_NP_ENEMY_SPEED_MODE", "np_enemy_speed_mode"), ("HOS_OPT_NP_BOSS_DMG_MODE", "np_boss_dmg_mode"),
                       ("HOS_OPT_NP_BOSS_SPEED_MODE", "np_boss_speed_mode")):
        check("if (id == %s) return opts.%s;" % (opt, field) in replay, "vk_replay.cpp: %s not given" % opt)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--cc", default="gcc")
    a = ap.parse_args()
    sources()
    tmp = Path(tempfile.mkdtemp(prefix="np_scaling_"))
    try:
        build_and_run(a.cc, tmp)
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    if failures:
        print("%d FAILED" % len(failures))
        return 1
    print("PASS: netplay scaling: the protocol (a kind of its own, 16 bytes, a scale mode a row, NpRules as it was), hook S (an enemy's damage divided "
          "with its rest carried, our Link's multiplied, a heal, an unlisted or stale one, a slot's new carry), the network (made "
          "with the six rows, said every 3 s by the maker or one holder, a join forgets), the game's side and the six rows")
    return 0


if __name__ == "__main__":
    sys.exit(main())
