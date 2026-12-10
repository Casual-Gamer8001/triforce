"""NetPlay: a randomizer lobby's seed (host/netplay_rando.h the rules, host/netplay_rando.c the files and the restart,
host/netplay.c the network, host/netplay_proto.h NP_SEED; no game, no server).

Every game in a randomizer lobby plays the lobby's seed, its first player's: only OOTRR's seed.ootrr travels (14 KB, where
the seed's built files are 88 MB). A game whose seed is another, or that has none, fetches the lobby's, and its player is
offered to restart with it: the launcher that made the folder builds it (--rando-apply <file> --play <folder>) and starts
the game again. Until its seed is the lobby's, a game sits out the lobby's save.

- The rules, compiled with Monocypher's BLAKE2b (the hash that names a seed):
  - what a game does: nothing outside a randomizer lobby or when neither has a seed, send ours when the lobby has none,
    nothing when the lobby's is ours, fetch it when it is another or we have none;
  - the save: asked for in any lobby once its rules are heard; in a randomizer lobby once its seed is heard and is ours (or
    neither has one), not while ours is on its way;
  - a seed's name read from its file ("seed": "..."), printable, cut to its room; a file that is not OOTRR's seed told apart;
    a seed's folder in the mods folder ("~Randomizer <seed>", "Randomizer <seed>") told from others and from one switched off;
  - a seed sent in parts (each NP_SEED_PART_MOST at most, in order, its size, hash and name in every head) and put together
    again from the server's parts byte for byte; a part out of order, of another seed, too large or past the end passed over;
    the ask for the next part.
- The sources: the protocol (version 9, NP_SEED, a 76-byte head, the part's size under the server's rate); the network
  keeps a join's seed from JOINED, reads ours at a randomizer lobby's rules, takes NP_SEED, sends one seed frame a network
  tick and asks for the save only when hos_np_rando_save_ok; the launcher is found in triforce_version.txt (builder=, not the
  Python builder) and run in the game's place at the restart (ShellExecuteW, execv), the game starting again as it is when
  it cannot be; the NetPlay tab's Status row restarts as Restart Game does on a second press.

python -I -B tests/test_netplay_rando.py [--cc gcc]
"""
import argparse
import re
import os
import shutil
import subprocess
import tempfile
from pathlib import Path

RUN_ALL_ARGS = ["--cc", "gcc"]

ROOT = Path(__file__).resolve().parents[1]
HOST = ROOT / "host"

failures = []


def check(ok, what):
    if not ok:
        failures.append(what)
        print("FAIL:", what)


PROGRAM = r'''
#include <stdio.h>
#include <stdlib.h>
#include "monocypher.h"
#include "netplay_rando.h"
static int fails = 0;
#define CHECK(x) do { if (!(x)) { printf("FAIL:%d %s\n", __LINE__, #x); fails++; } } while (0)

int main(void) {
    uint8_t a[32], b[32];
    memset(a, 1, 32), memset(b, 2, 32);
    /* what a game does with the lobby's seed */
    CHECK(nr_decide(0, 100, a, 1, a) == NR_NONE && nr_decide(0, 0, a, 0, b) == NR_NONE);   /* (a vanilla lobby: nothing) */
    CHECK(nr_decide(1, 0, a, 1, a) == NR_SEND);    /* (none yet, ours: sent) */
    CHECK(nr_decide(1, 0, a, 0, b) == NR_NONE);    /* (none yet, nor ours) */
    CHECK(nr_decide(1, 100, a, 1, a) == NR_SAME);  /* (the lobby's is ours) */
    CHECK(nr_decide(1, 100, a, 1, b) == NR_FETCH); /* (another) */
    CHECK(nr_decide(1, 100, a, 0, a) == NR_FETCH); /* (we have none: whatever our hash's room holds) */
    /* the save */
    CHECK(!nr_save_ok(0, 0, 0, NR_NONE) && nr_save_ok(1, 0, 0, NR_NONE));   /* (any lobby: after its rules) */
    CHECK(!nr_save_ok(1, 1, 0, NR_NONE));                                    /* (a randomizer lobby: not before its seed is heard) */
    CHECK(nr_save_ok(1, 1, 1, NR_SAME) && nr_save_ok(1, 1, 1, NR_NONE));
    CHECK(!nr_save_ok(1, 1, 1, NR_SEND) && !nr_save_ok(1, 1, 1, NR_FETCH));
    /* a seed's name */
    char name[NP_NAME + 1];
    const char *real = "{\n  \"format\": \"ootrr-seed\",\n  \"version\": 1,\n  \"generator\": \"ootrr-core 0.9.0\",\n  \"seed\": \"ScoutSizeTest\",\n"
                       "  \"settings\": \"OOTRR1-EYAQCJYBAEZQCAKOAEBGSAIAQ4AQCAFTPI\" }";
    nr_seed_name(real, strlen(real), name, sizeof name);
    CHECK(!strcmp(name, "ScoutSizeTest"));
    CHECK(nr_looks_like_seed(real, strlen(real)) && !nr_looks_like_seed("{\"format\": \"other\"}", 19) && !nr_looks_like_seed("{}", 2));
    const char *odd = "{\"seeds\": 1, \"seed\"  :\t\"A \\\"B\\\" \x01\xff C\"}";
    nr_seed_name(odd, strlen(odd), name, sizeof name);
    CHECK(!strcmp(name, "A \"B\" ?? C"));
    const char *longer = "{\"seed\":\"0123456789012345678901234567890123456789\"}";
    nr_seed_name(longer, strlen(longer), name, sizeof name);
    CHECK(strlen(name) == NP_NAME && !strncmp(name, "0123456789", 10));
    nr_seed_name("{\"x\": 1}", 8, name, sizeof name);
    CHECK(name[0] == 0);
    /* a seed's folder */
    CHECK(nr_seed_folder("~Randomizer Hyrule42") && nr_seed_folder("Randomizer 7"));
    CHECK(!nr_seed_folder("-~Randomizer Hyrule42") && !nr_seed_folder("_Randomizer 7") && !nr_seed_folder("Randomizer ") &&
          !nr_seed_folder("~Link colors") && !nr_seed_folder("RandomizerX"));
    /* a seed in parts, to the server and back */
    enum { SIZE = 5000 };
    static uint8_t file[SIZE], back[SIZE], frame[sizeof(NpSeedHead) + NP_SEED_PART_MOST];
    for (int i = 0; i < SIZE; i++) file[i] = (uint8_t)(i * 7 + i / 13);
    uint8_t hash[32];
    crypto_blake2b(hash, 32, file, SIZE);
    uint32_t sent = 0, got = 0;
    int parts = 0;
    size_t n;
    while ((n = nr_part_put(file, SIZE, hash, "Hyrule42", &sent, frame, sizeof frame))) {
        NpSeedHead h;
        memcpy(&h, frame, sizeof h);
        CHECK(h.op == NP_SEED_PUT && h.size == SIZE && !memcmp(h.hash, hash, 32) && !strcmp(h.name, "Hyrule42"));
        CHECK(n - sizeof h <= NP_SEED_PART_MOST && h.at == (uint32_t)(parts * NP_SEED_PART_MOST));
        h.op = NP_SEED_PART;   /* (the server's answer to a GET of that part carries the same) */
        if (parts == 1) {      /* (a part out of order, of another seed, too large: passed over) */
            NpSeedHead late = h;
            late.at += 1;
            CHECK(!nr_part_take(&late, frame + sizeof h, n - sizeof h, SIZE, hash, back, &got));
            NpSeedHead other = h;
            other.hash[0] ^= 1;
            CHECK(!nr_part_take(&other, frame + sizeof h, n - sizeof h, SIZE, hash, back, &got));
            CHECK(!nr_part_take(&h, frame + sizeof h, NP_SEED_PART_MOST + 1, SIZE, hash, back, &got));
            NpSeedHead put = h;
            put.op = NP_SEED_PUT;
            CHECK(!nr_part_take(&put, frame + sizeof h, n - sizeof h, SIZE, hash, back, &got));
        }
        CHECK(nr_part_take(&h, frame + sizeof h, n - sizeof h, SIZE, hash, back, &got));
        parts++;
    }
    CHECK(sent == SIZE && got == SIZE && parts == (SIZE + NP_SEED_PART_MOST - 1) / NP_SEED_PART_MOST && !memcmp(back, file, SIZE));
    {   /* (past the end: passed over) */
        NpSeedHead h;
        memset(&h, 0, sizeof h);
        h.op = NP_SEED_PART, h.size = SIZE, h.at = SIZE;
        memcpy(h.hash, hash, 32);
        CHECK(!nr_part_take(&h, file, 10, SIZE, hash, back, &got));
        uint32_t two = SIZE - 5;
        h.at = two;
        CHECK(!nr_part_take(&h, file, 10, SIZE, hash, back, &two));
    }
    {   /* the ask for a part */
        NpSeedHead h;
        CHECK(nr_part_get(SIZE, hash, 2048, frame) == sizeof h);
        memcpy(&h, frame, sizeof h);
        CHECK(h.op == NP_SEED_GET && h.size == SIZE && h.at == 2048 && !memcmp(h.hash, hash, 32));
    }
    CHECK(sizeof(NpSeedHead) == 76 && NP_SEED_MOST >= 64 * 1024 && NP_SEED_PART_MOST * NP_TICK_HZ <= 48000);
    printf("netplay rando: the lobby's seed decided, the save held back until it is ours, a seed's name and folder read, a seed "
           "sent and fetched in parts byte for byte\n");
    return fails ? 1 : 0;
}
'''


def source_checks():
    proto = (HOST / "netplay_proto.h").read_text(encoding="utf-8")
    net = (HOST / "netplay.c").read_text(encoding="utf-8")
    rando = (HOST / "netplay_rando.c").read_text(encoding="utf-8")
    relaunch = (HOST / "hos_relaunch.c").read_text(encoding="utf-8")
    update = (HOST / "hos_update.c").read_text(encoding="utf-8")
    menu = (ROOT / "gpu" / "vk" / "vk_menu.cpp").read_text(encoding="utf-8")
    api = (ROOT / "gpu" / "vk" / "vk_api.h").read_text(encoding="utf-8")
    check(int(re.search(r"#define NP_PROTO_VERSION (\d+)", proto).group(1)) >= 9 and "NP_SEED = 25," in proto, "netplay_proto.h: protocol 9 or later with NP_SEED")
    joined = net[net.index("case NP_JOINED:"):net.index("case NP_PEER_IN:")]
    check("hos_np_rando_joined();" in joined, "netplay.c: a join's seed not reset at JOINED")
    rules = net[net.index("case NP_RULES:"):net.index("case NP_SAVE_STATE:")]
    check("hos_np_rando_rules(rules_now.type == NP_LOBBY_RANDOMIZER);" in rules, "netplay.c: ours not read at a randomizer lobby's rules")
    check("case NP_SEED:" in rules and "hos_np_rando_frame(p, n);" in rules, "netplay.c: NP_SEED not taken")
    check("const int ask = save_ask && hos_np_rando_save_ok(rules_have)" in net and "if (ask) save_ask = 0;" in net,
          "netplay.c: the save asked for before the lobby's seed is ours")
    check("hos_np_rando_next(m, sizeof m)" in net and "send_frame(conn.fd, NP_SEED, m, sn)" in net and "1000000000LL / NP_TICK_HZ" in net,
          "netplay.c: the seed's frames not sent at the network tick")
    check("case HOS_NETPLAY_SEED:" in net and "case HOS_NETPLAY_SEED_GET: return hos_np_rando_restart(text, capacity);" in net,
          "netplay.c: the menu's seed ops")
    check("HOS_NETPLAY_SEED_GET" in api and "HOS_NETPLAY_SEED_OFFER" in api, "vk_api.h: the seed ops and states")
    for part in ('"--rando-apply", seed, "--play", dir', "hos_relaunch_handoff(builder, args, 4);", "netplay_seed.ootrr",
                 "netplay_seed_result.txt", "crypto_blake2b(", "nr_looks_like_seed(", "NP_SEED_MOST", "remove(p);"):
        check(part in rando, "netplay_rando.c lacks " + part)
    check(rando.count("AcquireSRWLock") == rando.count("ReleaseSRWLock"), "netplay_rando.c: a lock taken and not let go")
    win = relaunch[relaunch.index("#ifdef _WIN32\n#include <shellapi.h>"):relaunch.index("#else")]
    check("ShellExecuteW(NULL, L\"open\", exe, args" in win and "if (handoff()) return;" in win,
          "hos_relaunch.c: Windows does not start the launcher in the game's place")
    lin = relaunch[relaunch.index("static void relaunch(void) {", relaunch.index("#else")):]
    check(lin.index("execv(handoff_exe, argv);") < lin.index('execve("/proc/self/exe"'),
          "hos_relaunch.c: Linux does not start the launcher before the game")
    check(update.count("int hos_builder_path(char *out, size_t cap)") == 3, "hos_update.c: hos_builder_path not on each system")
    check('read_value(file, "builder_args", bargs, sizeof bargs)) return 0;' in update, "hos_update.c: the Python builder taken for the launcher")
    check('constexpr char kNetStatus[] = "Status";' in menu and "{TAB_NETPLAY, kNetStatus," in menu, "vk_menu.cpp: no Status row (the lobby's seed's Get it)")
    press = menu[menu.index("else if (press[7] && r.name == kNetStatus)"):]
    press = press[:press.index("press[7] = false, changed = true;")]
    check("else if (!net_seed_armed) net_seed_armed = true;" in press and "end_game(true);" in press and "HOS_NETPLAY_SEED_GET" in press,
          "vk_menu.cpp: Get it does not restart as Restart Game, on a second press")


def find_monocypher():
    for d in (ROOT / "third_party" / "monocypher", ROOT / "third_party" / "monocypher" / "src"):
        if (d / "monocypher.c").exists():
            return d
    return None


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--cc", default=os.environ.get("CC", "gcc"))
    a = p.parse_args()
    source_checks()
    mono = find_monocypher()
    check(mono is not None, "third_party/monocypher not found")
    if mono is not None:
        with tempfile.TemporaryDirectory() as d:
            src, exe, mobj = Path(d) / "rando_test.c", Path(d) / "rando_test.exe", Path(d) / "monocypher.o"
            src.write_text(PROGRAM, encoding="utf-8")
            r = subprocess.run([a.cc, "-std=gnu11", "-O1", "-w", "-c", str(mono / "monocypher.c"), "-o", str(mobj)], capture_output=True, text=True)
            if r.returncode == 0:
                r = subprocess.run([a.cc, "-std=gnu11", "-O1", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function", "-I", str(HOST),
                                    "-I", str(mono), str(src), str(mobj), "-o", str(exe)], capture_output=True, text=True)
            check(r.returncode == 0, "the harness does not compile:\n" + r.stdout + r.stderr)
            if r.returncode == 0:
                run = subprocess.run([str(exe)], capture_output=True, text=True)
                print(run.stdout, end="")
                check(run.returncode == 0, "the rules' checks failed")
    if failures:
        raise SystemExit(1)
    print("PASS")


if __name__ == "__main__":
    main()
