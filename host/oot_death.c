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

int hos_netplay_objs_self(void);   /* host/netplay.c: our id in a lobby, 0 none */

#define GAME_OVER "Delayed_GameOver"

static volatile int g_down, g_release;   /* (Link down, a game over held; Respawn pressed: the next request let through) */
/* Rebirth (B while down): Link's body hidden, a fairy flown about in his place, the camera after it (host/hos_main.c
   hos_oot_free_view). Its input from the pad: the left stick its move (ahead the way the camera looks, up or down with it),
   the right the camera's turn */
static volatile int g_fairy;
static volatile int32_t g_fairy_in[5];   /* (left x, y, right x, y; up -1 to 1 and X: bit 1) */
static volatile int64_t g_release_at, g_asked_at;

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
int hos_oot_death_request(const char *name) {
    if (strcmp(name, GAME_OVER)) return 0;
    if (g_release) {   /* (Respawn: this one through, the game over runs) */
        g_release = 0, g_down = 0;
        hos_log("netplay death: respawn, the game over goes on");
        return 0;
    }
    if (!hos_netplay_objs_self()) return 0;
    if (!g_down) hos_log("netplay death: Link down in the lobby, the game over held until Respawn");
    g_down = 1;
    return 1;
}

int hos_oot_death_down(void) { return g_fairy ? 2 : g_down; }

/* each pad read: the probe's lines; down: A (a fresh press, kept from the game) is Respawn; the lobby left is too; his life
   back or Link gone ends it */
void hos_oot_death_frame(uint64_t *buttons, int32_t stick[4]) {
    if (probe()) {
        probe_cmds();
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
    static int a_was;
    const int a = buttons && (*buttons & 1);
    if (g_down && !g_release) {
        if (!oot_link_actor() || link_life() > 0) {
            g_down = 0, g_fairy = 0;
            hos_log("netplay death: Link up again (%s)", oot_link_actor() ? "his life back" : "gone");
        } else if ((a && !a_was) || !hos_netplay_objs_self()) {
            g_release = 1, g_release_at = hos_now_ns(), g_asked_at = 0, g_fairy = 0;
            hos_log("netplay death: %s", hos_netplay_objs_self() ? "Respawn pressed" : "the lobby left: the game over goes on");
        }
    }
    static int b_was;
    const int b = buttons && (*buttons >> 1 & 1);
    if (g_down && !g_release && !g_fairy && b && !b_was) g_fairy = 1, hos_log("netplay death: Rebirth, a fairy");
    a_was = a, b_was = b;
    if (g_fairy && buttons && stick) {   /* (the fairy's: none of it the game's) */
        const uint64_t bt = *buttons;
        const int up = (int)((bt >> 7 & 1) | (bt >> 9 & 1)) - (int)((bt >> 6 & 1) | (bt >> 8 & 1));
        g_fairy_in[0] = stick[0], g_fairy_in[1] = stick[1], g_fairy_in[2] = stick[2], g_fairy_in[3] = stick[3];
        g_fairy_in[4] = up;
        stick[0] = stick[1] = stick[2] = stick[3] = 0;
        *buttons = 0;
    } else if (g_down && buttons) *buttons &= ~3ull;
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
