/* (Triforce) NetPlay's death: in a lobby, a death leaves Link down where he fell, the game going on around him, with
   "(A) Respawn" at the bottom of the screen; A lets the game's own game over run.

   The game's death (its probe, HOS_DEATH_PROBE=1, 12-13): life 0, then the event request Delayed_GameOver
   (SeqOneShotRequestEvent, f_80d9a820, host/oot_opening.c's mode 0), Link's state Dead then DeadRagdoll (his fall), then
   that event's timeline DmF_SY_GameOver, the game over. In a lobby the request is turned away (x0 0) and Link is down;
   Respawn, or the lobby left, lets the next one through, and Link's update (host/hos_main.c) asks for it itself when the
   game does not within 0.3 s. Down ends too when his life is back (a fairy) or he is gone (a load) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hos.h"
#include "oot_game.h"
#include "../gpu/vk/oot_game_data.h"

int hos_netplay_objs_self(void);   /* host/netplay.c: our id in a lobby, 0 none */
int hos_netplay_lobby_revival(int *bleedout, int *recharge, int *heal);

#define GAME_OVER "Delayed_GameOver"

static volatile int g_down, g_release;   /* (Link down, a game over held; Respawn pressed: the next request let through) */
#define HOLD_NS 1500000000LL   /* (a choice held this long: done) */
static int64_t g_a_at, g_b_at;   /* (A, B held since: 0 not) */
/* Rebirth (B while down): Link's body hidden, a fairy flown about in his place, the camera after it (host/hos_main.c
   hos_oot_free_view). Its input from the pad: the left stick its move (ahead the way the camera looks, up or down with it),
   the right the camera's turn */
static volatile int g_fairy;
static volatile int g_revive;   /* (a revive asked for: host/hos_main.c gives a fairy in a bottle, then lets the game over run) */
static volatile int g_bled;     /* (bled out while Respawn was locked: a fairy forced; its game over once the lock lifts) */
int hos_oot_bleed_ms(void);
static int respawn_locked(void);
static volatile int32_t g_fairy_in[5];   /* (left x, y, right x, y; up -1 to 1 and X: bit 1) */
static volatile int64_t g_release_at, g_asked_at, g_down_at, g_fairy_at;
/* the lobby's revival rows now: the bleedout's seconds (-1 none), a fairy's recharge seconds */
static int bleedout_s(void) {
    int b = -1, r = 30, h = 12;
    return hos_netplay_lobby_revival(&b, &r, &h) ? b : -1;
}
static int recharge_s(void) {
    int b = -1, r = 30, h = 12;
    hos_netplay_lobby_revival(&b, &r, &h);
    return r > 0 ? r : 30;
}

static int probe(void) {
    static int on = -1;
    if (on < 0) on = getenv("HOS_DEATH_PROBE") != NULL;
    return on;
}

/* the probe's commands, /run/user/1000/triforce_death_cmd read once a second and removed: "event NAME" asked on Link's
   update, "life N" written at once */
static char probe_event[80];
static volatile int probe_event_n;
static void probe_cmds(void) {
    static int64_t at;
    const int64_t now = hos_now_ns();
    if (now - at < 1000000000LL) return;
    at = now;
    FILE *f = fopen("/run/user/1000/triforce_death_cmd", "r");
    if (!f) return;
    char line[128];
    while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        if (!strncmp(line, "event ", 6)) snprintf(probe_event, sizeof probe_event, "%s", line + 6), probe_event_n++;
        else if (!strcmp(line, "revive")) g_revive = 1, hos_log("death probe: a revive asked for");
        else if (!strncmp(line, "spawn ", 6)) {
            void hos_netplay_spawn_probe(const char *name);
            hos_netplay_spawn_probe(line + 6), hos_log("death probe: spawn %s asked for", line + 6);
        }
        else if (!strncmp(line, "life ", 5)) {
            const int32_t life = (int32_t)atoi(line + 5);
            const uint64_t lc = oot_link_component(0x2b8 / 8), v = lc ? oot_game_ptr(lc + 0x1c10) : 0;
            hos_log("death probe: life set to %d: %s", (int)life, v && oot_game_poke(v + 8, &life, 4) ? "written" : "not written");
        }
    }
    fclose(f);
    remove("/run/user/1000/triforce_death_cmd");
}
/* host/hos_main.c, Link's update: the probe's event to ask for now (1), its name into out */
int hos_oot_death_probe_event(char out[80]) {
    static int done;
    if (done == probe_event_n) return 0;
    done = probe_event_n;
    snprintf(out, 80, "%s", probe_event);
    return out[0] != 0;
}

static int32_t link_life(void) {
    int32_t life = -1;
    const uint64_t lc = oot_link_component(0x2b8 / 8), v = lc ? oot_game_ptr(lc + 0x1c10) : 0;
    if (v) oot_game_rd(v + 8, &life, 4);
    return life;
}

/* host/oot_opening.c: each event request (mode 0) and timeline start (mode 1), by name (the probe's) */
void hos_oot_death_event(int mode, const char *name) {
    static char last[2][80];
    if (!probe() || !name[0] || mode < 0 || mode > 1 || !strcmp(last[mode], name)) return;
    strncpy(last[mode], name, sizeof last[mode] - 1);
    hos_log("death probe: %s %s", mode ? "timeline" : "event request", name);
}

/* an event request's head: 1 turns it away (a death's game over in a lobby, before Respawn) */
int hos_netplay_fallen_near(const float at[3]);
void hos_netplay_give_fairy(int to);
static int g_give;
static int64_t g_gave_at;
int hos_oot_death_request(const char *name) {
    if (!strcmp(name, "Dm_SY_OutBottleFairy")) {   /* (a bottled fairy used by a fallen player's body: theirs, not ours) */
        const int64_t now = hos_now_ns();
        if (now - g_gave_at < 2000000000LL) return 1;
        float at[3];
        const int to = !g_down && oot_link_pos(at) ? hos_netplay_fallen_near(at) : 0;
        if (!to) return 0;
        g_give = to, g_gave_at = now;
        hos_log("netplay death: our bottled fairy goes to player %d, down by us", to);
        return 1;
    }
    if (strcmp(name, GAME_OVER)) return 0;
    if (g_release) {   /* (Respawn: this one through, the game over runs) */
        g_release = 0, g_down = 0;
        hos_log("netplay death: respawn, the game over goes on");
        return 0;
    }
    if (!hos_netplay_objs_self()) return 0;
    const int bleed = bleedout_s();
    if (bleed == 0) return 0;   /* (Bleedout Timer 0: the game's own game over at once) */
    if (!g_down) hos_log("netplay death: Link down in the lobby, the game over held until Respawn (bleedout %d s)", bleed), g_down_at = hos_now_ns();
    g_down = 1;
    return 1;
}

/* a Fairy in one of their bottles (the game over then revives instead: Respawn reads Revive) */
static int has_fairy(void) {
    const OotDataMem m = oot_data_host_mem();
    const uint32_t h_fairy = oot_data_hash("Fairy");
    char key[96];
    for (int i = 0; i < 5; i++) {
        int valid = 0;
        uint32_t item = 0;
        snprintf(key, sizeof key, "PlayerStatus.AssignableItem.BottleInfo.Bottle%c.IsValid", 'A' + i);
        if (!oot_data_flag(&m, key, &valid) || !valid) continue;
        snprintf(key, sizeof key, "PlayerStatus.AssignableItem.BottleInfo.Bottle%c.BottleItem", 'A' + i);
        if (oot_data_enum(&m, key, &item) && item == h_fairy) return 1;
    }
    return 0;
}
/* Respawn locked: no Fairy of our own, in a boss's room with another player still standing there (they come to revive us, or we
   wait as a fairy). The Bleedout Timer still ends it */
int hos_netplay_boss_here(void), hos_netplay_other_standing(void);
static int respawn_locked(void) { return !has_fairy() && hos_netplay_boss_here() && hos_netplay_other_standing(); }
/* 0 alive, 1 down, 2 a fairy; and 4 a Fairy in a bottle (A revives), 8 Respawn locked; bits 4-5 the button held (1 A, 2 B), bits
   8-15 how far, 0 to 255 */
int hos_oot_death_down(void) {
    if (!g_down) return 0;
    const int64_t now = hos_now_ns(), at = g_a_at ? g_a_at : g_b_at;
    const int held = g_a_at ? 1 : g_b_at ? 2 : 0;
    const int k = held ? (int)((now - at) * 255 / HOLD_NS) : 0;
    return (g_fairy ? 2 : 1) | (has_fairy() ? 4 : 0) | (respawn_locked() ? 8 : 0) | held << 4 | (k > 255 ? 255 : k) << 8;
}

/* each pad read: the probe's lines; down: A (a fresh press, kept from the game) is Respawn; the lobby left is too; his life
   back or Link gone ends it */
/* down: the bleedout's milliseconds left (0 bled out), -1 none (no timer, or not down) */
int hos_oot_bleed_ms(void) {
    if (!g_down || g_release || g_bled) return -1;
    const int b = bleedout_s();
    if (b < 0) return -1;
    const int64_t left = (int64_t)b * 1000 - (hos_now_ns() - g_down_at) / 1000000;
    return left > 0 ? (int)left : 0;
}

/* probe: actors new by name (Link's list, +0x1b0), bottle contents changed, the upper body's state */
static void probe_world(void) {
    static int64_t at;
    const int64_t now = hos_now_ns();
    if (now - at < 100000000LL) return;
    at = now;
    static char seen[256][48];
    static int nseen;
    const uint64_t link = oot_link_actor(), list = link ? oot_game_ptr(link + 0x1b0) : 0;
    for (int i = 0; list && i < 1024; i++) {
        const uint64_t w = oot_game_ptr(list + (uint64_t)i * 0x60 + 0x40);
        uint64_t vt = 0;
        if (!w || !oot_game_rd(w, &vt, 8) || vt != 0x84b45e18ULL) continue;
        const uint64_t np = oot_game_ptr(w + 0x20);
        char name[48] = "";
        if (!np || !oot_game_rd(np, name, 47)) continue;
        name[47] = 0;
        int ok = strlen(name) >= 3;
        for (const char *q = name; *q && ok; q++) ok = *q >= 32 && *q <= 126;
        if (!ok) continue;
        int k = 0;
        while (k < nseen && strcmp(seen[k], name)) k++;
        if (k == nseen && nseen < 256) memcpy(seen[nseen++], name, 48), hos_log("death probe: actor %s (slot %d)", name, i);
    }
    const OotDataMem m = oot_data_host_mem();
    static uint32_t was[5];
    char key[96];
    for (int b = 0; b < 5; b++) {
        uint32_t it = 0;
        snprintf(key, sizeof key, "PlayerStatus.AssignableItem.BottleInfo.Bottle%c.BottleItem", 'A' + b);
        if (oot_data_enum(&m, key, &it) && it != was[b]) {
            if (was[b]) hos_log("death probe: bottle %c 0x%08x -> 0x%08x (Fairy 0x%08x Empty 0x%08x)", 'A' + b, was[b], it,
                                oot_data_hash("Fairy"), oot_data_hash("Empty"));
            was[b] = it;
        }
    }
    static char up_was[48];
    char up[48] = "";
    oot_link_state_at(up, 0x34c);
    if (strcmp(up, up_was)) hos_log("death probe: upper body %s", up[0] ? up : "(none)"), snprintf(up_was, sizeof up_was, "%s", up);
}

/* the Fairies in their bottles */
static int fairies(void) {
    const OotDataMem m = oot_data_host_mem();
    const uint32_t h_fairy = oot_data_hash("Fairy");
    char key[96];
    int n = 0;
    for (int i = 0; i < 5; i++) {
        uint32_t item = 0;
        snprintf(key, sizeof key, "PlayerStatus.AssignableItem.BottleInfo.Bottle%c.BottleItem", 'A' + i);
        if (oot_data_enum(&m, key, &item) && item == h_fairy) n++;
    }
    return n;
}

/* host/netplay.c, the renderer's Navi balloon: where Navi (Npc_Navi, in Link's list +0x1b0) is, her place (+0x31c); 0 not found */
int hos_oot_navi_pos(float out[3]) {
    static uint64_t navi;
    static int64_t looked;
    const int64_t now = hos_now_ns();
    const uint64_t link = oot_link_actor();
    char name[16] = "";
    uint64_t np;
    if (navi && !((np = oot_game_ptr(navi + 0x20)) && oot_game_rd(np, name, 9) && !memcmp(name, "Npc_Navi", 9))) navi = 0;
    if (!navi && link && now - looked > 1000000000LL) {
        looked = now;
        const uint64_t list = oot_game_ptr(link + 0x1b0);
        for (int i = 0; list && i < 1024 && !navi; i++) {
            const uint64_t w = oot_game_ptr(list + (uint64_t)i * 0x60 + 0x40);
            uint64_t vt = 0;
            if (!w || !oot_game_rd(w, &vt, 8) || vt != 0x84b45e18ULL) continue;
            if ((np = oot_game_ptr(w + 0x20)) && oot_game_rd(np, name, 9) && !memcmp(name, "Npc_Navi", 9)) navi = w;
        }
    }
    return navi && oot_game_rd(navi + 0x31c, out, 12);
}

/* host/netplay_sound.c: a Fairy in one of our bottles (we can revive another: their swirl shown) */
int hos_oot_have_fairy(void) { return fairies() > 0; }

void hos_oot_death_frame(uint64_t *buttons, int32_t stick[4]) {
    {   /* (a Fairy taken from a bottle with Link at 0: the game's fairy revive begun; the lobby told, to show it on his puppet) */
        static int had = -1;
        if (hos_netplay_objs_self() && link_life() == 0) {
            const int n = fairies();
            if (had >= 0 && n < had) {
                void hos_netplay_say_reviving(void);
                hos_netplay_say_reviving(), hos_log("netplay death: our fairy revive begun: the others shown it");
            }
            had = n;
        } else had = -1;
    }
    if (probe()) {
        probe_cmds();
        probe_world();
        static char last[48];
        static int32_t last_life = -999;
        char st[48] = "";
        oot_link_state_at(st, 0x244);
        const int32_t life = link_life();
        if (strcmp(st, last) || life != last_life) {
            hos_log("death probe: Link %s, life %d", st[0] ? st : "(none)", (int)life);
            snprintf(last, sizeof last, "%s", st), last_life = life;
        }
    }
    static int a_was, b_was;
    const int a = buttons && (*buttons & 1), b = buttons && (*buttons >> 1 & 1);
    {   /* (a choice held HOLD_NS, a fresh press's: A Respawn or Revive, B Rebirth; let go, it starts again) */
        const int64_t now = hos_now_ns();
        if (!g_down || g_release) g_a_at = g_b_at = 0;
        else {
            if (a && !a_was && !respawn_locked()) g_a_at = now;
            else if (!a || respawn_locked()) g_a_at = 0;
            if (b && !b_was && !g_fairy) g_b_at = now;
            else if (!b || g_fairy) g_b_at = 0;
        }
    }
    const int a_done = g_a_at && hos_now_ns() - g_a_at >= HOLD_NS, b_done = g_b_at && hos_now_ns() - g_b_at >= HOLD_NS;
    if (g_down && !g_release) {
        if (!oot_link_actor() || link_life() > 0) {
            g_down = 0, g_fairy = 0, g_bled = 0;
            hos_log("netplay death: Link up again (%s)", oot_link_actor() ? "his life back" : "gone");
        } else if (hos_oot_bleed_ms() == 0 && respawn_locked()) {   /* (bled out with others standing by a boss: a fairy, no revive) */
            g_bled = 1;
            if (!g_fairy) g_fairy = 1, g_fairy_at = hos_now_ns();
            hos_log("netplay death: bled out in a boss's room with others standing: a fairy now, the game over once they are not");
        } else if (a_done || !hos_netplay_objs_self() || hos_oot_bleed_ms() == 0 || (g_bled && !respawn_locked())) {
            const int bled = hos_oot_bleed_ms() == 0 || g_bled;
            g_release = 1, g_release_at = hos_now_ns(), g_asked_at = 0, g_fairy = 0, g_bled = 0;
            hos_log("netplay death: %s", bled ? "bled out: the game over goes on" : hos_netplay_objs_self() ? "Respawn pressed"
                                                                                : "the lobby left: the game over goes on");
        }
    }
    if (g_down && !g_release && !g_fairy && b_done) g_fairy = 1, g_fairy_at = hos_now_ns(), g_b_at = 0, hos_log("netplay death: Rebirth, a fairy");
    a_was = a, b_was = b;
    if (g_fairy && buttons && stick) {   /* (the fairy's: none of it the game's) */
        const uint64_t bt = *buttons;
        const int up = (int)((bt >> 7 & 1) | (bt >> 9 & 1)) - (int)((bt >> 6 & 1) | (bt >> 8 & 1));
        g_fairy_in[0] = stick[0], g_fairy_in[1] = stick[1], g_fairy_in[2] = stick[2], g_fairy_in[3] = stick[3];
        g_fairy_in[4] = up;
        stick[0] = stick[1] = stick[2] = stick[3] = 0;
        *buttons = 0;
    } else if (g_down && buttons) *buttons &= ~(3ull | 1ull << 10 | 1ull << 11);   /* (A, B ours; Start and the map none while down) */
}

/* ((Triforce) a revive (another player's, or the probe's): host/hos_main.c, Link's update, takes it (1 once, while down), gives
   Link a fairy in a bottle, and lets the held game over run (hos_oot_death_revive_go): the game's own fairy revive then plays
   (its game over finds the fairy), and the bottle is taken back after */
void hos_oot_death_revive(void) { g_revive = 1; }
int hos_oot_death_revive_take(void) {
    if (!g_revive) return 0;
    g_revive = 0;
    return g_down && !g_release;
}
void hos_oot_death_revive_go(void) {
    g_release = 1, g_release_at = hos_now_ns(), g_asked_at = 0, g_fairy = 0;
    hos_log("netplay death: revived: the game over lets the fairy in the bottle revive us");
}
int hos_oot_link_life(void) { return link_life(); }

/* the revive's bottles (the game keeps them in its game data, not the pouch: PlayerStatus.AssignableItem.BottleInfo.Bottle<A-E>
   .IsValid, a bool, and .BottleItem, an enum of Empty, Fairy, BlueFire...): all five as they are (keys and values), and the one
   to set to a Fairy for the revive (the first empty bottle, then a filled one but the Letter or a Fairy, then a slot with no
   bottle at all). All five are put back after, so a Fairy of their own is never spent on another's revive. 1 read, 0 not */
int hos_oot_bottle_plan(uint32_t item_key[5], uint32_t valid_key[5], int valid[5], uint32_t item[5], int *borrow, uint32_t *fairy) {
    const OotDataMem m = oot_data_host_mem();
    const uint32_t h_fairy = oot_data_hash("Fairy"), h_empty = oot_data_hash("Empty"), h_letter = oot_data_hash("Letter");
    int best = -1, rank = 9;
    char key[96];
    for (int i = 0; i < 5; i++) {
        snprintf(key, sizeof key, "PlayerStatus.AssignableItem.BottleInfo.Bottle%c.IsValid", 'A' + i);
        valid_key[i] = oot_data_hash(key);
        if (!oot_data_flag(&m, key, &valid[i])) return 0;
        snprintf(key, sizeof key, "PlayerStatus.AssignableItem.BottleInfo.Bottle%c.BottleItem", 'A' + i);
        item_key[i] = oot_data_hash(key);
        if (!oot_data_enum(&m, key, &item[i])) return 0;
        const int r = !valid[i] ? 3 : item[i] == h_empty ? 1 : item[i] == h_letter || item[i] == h_fairy ? 9 : 2;
        if (r < rank) rank = r, best = i;
    }
    *borrow = best, *fairy = h_fairy;
    hos_log("netplay death: the revive borrows bottle %c%s", best >= 0 ? 'A' + best : '-', best < 0 ? " (none free: a Fairy of theirs)" : "");
    return 1;
}
/* host/hos_main.c, Link's update: a fairy to give (its player, 0 none; once), the bottle to empty (its BottleItem's key, the
   Empty value); the bottle emptied, it is sent */
int hos_oot_fairy_give_take(uint32_t *item_key, uint32_t *empty) {
    if (!g_give) return 0;
    const int to = g_give;
    g_give = 0;
    const OotDataMem m = oot_data_host_mem();
    const uint32_t h_fairy = oot_data_hash("Fairy");
    char key[96];
    for (int i = 0; i < 5; i++) {
        uint32_t item = 0;
        snprintf(key, sizeof key, "PlayerStatus.AssignableItem.BottleInfo.Bottle%c.BottleItem", 'A' + i);
        if (oot_data_enum(&m, key, &item) && item == h_fairy) {
            *item_key = oot_data_hash(key), *empty = oot_data_hash("Empty");
            return to;
        }
    }
    return 0;
}
void hos_oot_fairy_given(int to) { hos_netplay_give_fairy(to); }

/* the fairy's touch spent (host/netplay.c): its charge from nothing again */
void hos_oot_fairy_spent(void) { g_fairy_at = hos_now_ns(); }
/* the fairy's charge, 0 to 255: whole after the lobby's Fairy Recharge Time */
int hos_oot_fairy_charge(void) {
    if (!g_fairy) return 0;
    const double k = (double)(hos_now_ns() - g_fairy_at) / (recharge_s() * 1e9);
    return k >= 1 ? 255 : k <= 0 ? 0 : (int)(k * 255);
}
/* 0 alive, 1 down, 2 a fairy (the renderer's prompt and glow) */
int hos_oot_death_state(void) { return g_fairy ? 2 : g_down ? 1 : 0; }
/* host/hos_main.c: the fairy's input (1 while it flies): sticks -1 to 1, up -1 to 1, fast */
int hos_oot_fairy_input(double in[4], int *up, int *fast) {
    if (!g_fairy) return 0;
    for (int i = 0; i < 4; i++) in[i] = g_fairy_in[i] / 32767.0;
    const int u = g_fairy_in[4] & 0xf;
    *up = u == 1 ? 1 : u == 0xf ? -1 : 0, *fast = 0;
    return 1;
}

/* host/hos_main.c, Link's update: 1 when the game over is to be asked for now (Respawn, the game not asking again itself) */
int hos_oot_death_ask(void) {
    if (!g_release) return 0;
    const int64_t now = hos_now_ns();
    if (now - g_release_at < 300000000LL || (g_asked_at && now - g_asked_at < 1000000000LL)) return 0;
    if (now - g_release_at > 6000000000LL) {   /* (never taken: up again as it is) */
        g_release = 0, g_down = 0;
        hos_log("netplay death: the game over was not taken");
        return 0;
    }
    g_asked_at = now;
    return 1;
}
