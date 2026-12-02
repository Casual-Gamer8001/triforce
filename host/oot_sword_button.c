/* (Triforce) The Sword button row (0 Y, the game's own; 1 B; HOS_SWORD_BUTTON=y|b over it). B: in free play
   (vr_game_free_play: not paused, no conversation or cutscene, Link in no scripted state) a press of B is the game's Y,
   the sword's button: its draw, its swings, its charge; Y's own press does nothing there. B's own put-away goes to A,
   when A has nothing else to do: no action of A's (talk, check, open, pick up...), Link standing (Wait: his combat
   stance over, not moving) with something out (CommonUpper). Where Link cannot swing, B stays the game's: hanging,
   climbing, a ladder, a block grabbed, something carried, swimming, crawling, riding (no_swing). A press is decided at
   its start for its whole length; out of free play both are the game's.
   In a VR session Y is not kept from the game: the hand controllers' swings are the game's Y.

   The A prompt says Put Away meanwhile (nx2/oot_patches.py patch_put_away): after the game chooses Link's A action
   (f_80223b70), none there while the put-away is ready is PutIn (19, the Master Sword's Return, a pedestal's alone), which
   shows the prompt; its text looked up (f_80a8b060: DoCommand_00's PutIn) is CtrlGuide_00's PutAway, the game's own words.
   A press on it is the put-away's, as above. The HUD hints' Put Away (B) step, B's no longer, is hidden: made as its set's
   last step (the Deku Stick's, a Bombchu's), the set is told it has one step fewer (hos_oot_put_away_text); not where B
   still puts away (a bomb, carried: no_swing).

   Link's component 107: +0x1850 his A action (0 none, 1 talk, 3 lift, 6 a chest, 0xa check, 19 put in), +0x244 his
   state's name, the names from +0x200 his others (the upper body's CommonUpper while something is out).
   HOS_SWORD_BUTTON_LOG (set): each press taken, in the log. */
#include "hos.h"
#include "../gpu/vk/vk_api.h"
#include <stdlib.h>
#include <string.h>

int rx_option(int id, int otherwise);
int hos_ini_option(const char *key, int otherwise);
uint64_t vr_game_link_c107(void);   /* host/vr_game.c */
uint64_t vr_game_link_actor(void);
int vr_game_free_play(void);
int vr_session_on(void);
int vr_game_rd(uint64_t a, void *out, size_t n);
int vr_game_poke(uint64_t a, const void *from, size_t n);

#define PAD_A (1ull << 0)   /* HidNpadButton */
#define PAD_B (1ull << 1)
#define PAD_Y (1ull << 3)
#define ACT_PUT_IN 19
#define TEXT_PUT_AWAY_FILE 0x83d94debULL   /* (main's strings: "LayoutMsg/CtrlGuide_00", "PutAway") */
#define TEXT_PUT_AWAY_LABEL 0x83e2f416ULL
/* (f_802f8df0, a HUD hint set made: its steps' loop asks each word through the text wrapper f_80a8afe0 from here, the step's
   index in x26, the steps' count in x27 and w20, which past the loop is where its unused panels begin to be hidden) */
#define HINT_STEP_RET 0x802f931cULL

static volatile int g_prompt;   /* Link's A action is the put-away's PutIn, set here */

static int readable(uint64_t a, uint64_t n) {
    return a >= HOS_HEAP_BASE && a - HOS_HEAP_BASE < hos_heap_size && n <= hos_heap_size - (a - HOS_HEAP_BASE);
}

/* the row: the menu's once the renderer answers, the options file's before, the test switch over both */
static int setting(void) {
    static int env = -2, file = -1;
    if (env == -2) {
        const char *e = getenv("HOS_SWORD_BUTTON");
        env = !e ? -1 : !strcmp(e, "b") ? 1 : 0;
    }
    if (env >= 0) return env;
    if (file < 0) file = hos_ini_option("sword_button", 0);
    return rx_option(HOS_OPT_SWORD_BUTTON, file) == 1;
}

int hos_sword_button_b(void) { return setting(); }   /* (host/oot_shield_button.c: the crouch's stab) */

static int log_on(void) {
    static int on = -1;
    if (on < 0) on = getenv("HOS_SWORD_BUTTON_LOG") != NULL;
    return on;
}

/* Link's state now (component 107's +0x244), "" when he is not there */
static void link_state(char out[48]) {
    const uint64_t c107 = vr_game_link_c107();
    out[0] = 0;
    if (c107 && readable(c107 + 0x244, 47)) memcpy(out, GP(c107 + 0x244), 47);
    out[47] = 0;
}
/* the states where Link cannot swing, by their names' starts: B has its own job there (let go, dismount...) */
static int no_swing(const char *st) {
    static const char *const no[] = {"Cliff", "Climb", "Clamber", "Ladder", "Hang", "Grab", "PrePush", "Push", "Pull", "Lift",
                                     "Swim", "Dive", "Crawl", "Ride", "Horse"};
    for (size_t i = 0; i < sizeof no / sizeof *no; i++)
        if (!strncmp(st, no[i], strlen(no[i]))) return 1;
    return 0;
}

/* Link stands with something out and A has nothing to do (or the put-away's own PutIn): A is the put-away */
static int put_away_ready_at(uint64_t c107) {
    if (!c107 || !readable(c107, 0x1858)) return 0;
    const char *base = (const char *)GP(c107);
    const uint32_t act = *(const uint32_t *)(base + 0x1850);
    if ((act != 0 && !(g_prompt && act == ACT_PUT_IN)) || strncmp(base + 0x244, "Wait", 5)) return 0;
    for (int o = 0x200; o + 12 <= 0x500; o++)
        if (!base[o - 1] && !memcmp(base + o, "CommonUpper", 12)) return 1;
    return 0;
}
static int put_away_ready(void) { return put_away_ready_at(vr_game_link_c107()); }

/* f_80223b70, Link's A action chosen: run, then none while the put-away is ready is PutIn */
int hos_oot_put_away_action(Ctx *c) {
    static __thread int inside;
    if (inside || !setting()) return g_prompt = 0;
    const uint64_t c107 = c->x[0];
    if (!c107 || c107 != vr_game_link_c107()) return 0;
    const A64Fn fn = a64_lookup(0x80223b70ULL);
    if (!fn) return 0;
    inside = 1;
    fn(c);
    inside = 0;
    g_prompt = 0;
    const int ready = vr_game_free_play() && put_away_ready_at(c107);
    if (ready) {
        const uint32_t put_in = ACT_PUT_IN;
        memcpy(GP(c107 + 0x1850), &put_in, 4);
        g_prompt = 1;
    }
    return 1;
}

static int str_is(uint64_t a, const char *s) {
    char b[32];
    const size_t n = strlen(s) + 1;
    return a && n <= sizeof b && vr_game_rd(a, b, n) && !memcmp(b, s, n);
}
/* f_80a8b060, a text looked up: DoCommand_00's PutIn while it is the put-away's, CtrlGuide_00's PutAway */
int hos_oot_put_away_text(Ctx *c) {
    static __thread int inside;
    if (inside || !setting()) return 0;
    const uint64_t file_at = c->x[2], label_at = c->x[3];
    uint64_t file = 0, label = 0;
    if (!vr_game_rd(file_at, &file, 8) || !vr_game_rd(label_at, &label, 8)) return 0;
    if (log_on() && str_is(file, "LayoutMsg/DoCommand_00")) {   /* (the A prompt's texts as asked, the first few) */
        static int told;
        char l[24] = "";
        vr_game_rd(label, l, sizeof l - 1);
        if (told < 12) told++, hos_log("sword button: the A prompt asks DoCommand_00's %s", l);
    }
    if (str_is(file, "LayoutMsg/CtrlGuide_00") && str_is(label, "PutAway")) {   /* (a hint set's step, as it is made) */
        uint64_t up[2] = {0, 0};   /* (the text wrapper's frame: who called it) */
        char st[48];
        link_state(st);
        if (!vr_game_rd(c->x[29], up, 16) || up[1] != HINT_STEP_RET || no_swing(st)) return 0;
        const A64Fn fn = a64_lookup(0x80a8b060ULL);
        if (!fn) return 0;
        inside = 1;
        fn(c);
        inside = 0;
        if (c->x[26] + 1 == c->x[27]) {   /* (the set's last step: one fewer made, so the game hides its panel with the unused) */
            c->x[20] = c->x[26];
            if (log_on()) hos_log("sword button: the hint's Put Away (B) hidden");
        }
        return 1;
    }
    if (!g_prompt) return 0;
    if (!str_is(file, "LayoutMsg/DoCommand_00") || !str_is(label, "PutIn")) return 0;
    const A64Fn fn = a64_lookup(0x80a8b060ULL);
    const uint64_t new_file = TEXT_PUT_AWAY_FILE, new_label = TEXT_PUT_AWAY_LABEL;
    if (!fn || !vr_game_poke(file_at, &new_file, 8) || !vr_game_poke(label_at, &new_label, 8)) return 0;
    inside = 1;
    fn(c);
    inside = 0;
    vr_game_poke(file_at, &file, 8), vr_game_poke(label_at, &label, 8);
    if (log_on()) hos_log("sword button: the A prompt says Put Away");
    return 1;
}

/* ((Triforce) Right handed Link (his animations mirrored, host/vr_body.c): a side slash's kind, as the game picks it from the
   stick in the wind-up (component 107 +0x1780: 3 the slash to the left, 4 to the right), turned about, so the mirrored animation
   slashes the way the stick is; each pick of the game's once (a pick changed in the wind-up, the stick moved: that one too),
   never the kind put here. Through his attack (the wind-up, ChargeWait, and the slashes, Cut...) */
static void mirror_side_slash(void) {
    static int put = -1;   /* (the kind last put here, this attack) */
    static int file = -1;
    if (file < 0) file = hos_ini_option("right_handed_link", 0);
    const uint64_t c107 = vr_game_link_c107();
    if (!rx_option(HOS_OPT_RIGHT_HANDED, file) || !c107 || !readable(c107 + 0x1780, 4) || !readable(c107 + 0x244, 12)) {
        put = -1;
        return;
    }
    const char *st = (const char *)GP(c107 + 0x244);
    if (strncmp(st, "ChargeWait", 10) && strncmp(st, "Cut", 3)) {
        put = -1;
        return;
    }
    int32_t *kind = (int32_t *)GP(c107 + 0x1780);
    if ((*kind == 3 || *kind == 4) && *kind != put) put = 7 - *kind, *kind = put;
}

/* The controller as the game is about to read it (host/nn_hid.c npad_states), after the sprint button's */
void hos_oot_sword_pad(uint64_t *buttons) {
    mirror_side_slash();
    static uint64_t last;
    static int b_mine, a_mine, y_kept;   /* the press now held is the sword's (B), the put-away's (A), kept from the game (Y) */
    const uint64_t now = *buttons;
    if (!setting()) {
        b_mine = a_mine = y_kept = 0, last = now;
        return;
    }
    if (now & ~last & PAD_B) {
        char st[48];
        link_state(st);
        b_mine = vr_game_free_play() && !no_swing(st);
        if (log_on()) hos_log("sword button: B %s (Link's state %s)", b_mine ? "as Y" : "left to the game", st[0] ? st : "-");
    }
    if (now & ~last & PAD_A) {
        a_mine = !(now & PAD_B) && vr_game_free_play() && put_away_ready();
        if (log_on() && a_mine) hos_log("sword button: A puts away (B)");
    }
    if (now & ~last & PAD_Y) y_kept = !vr_session_on() && vr_game_free_play();
    if (!(now & PAD_B)) b_mine = 0;
    if (!(now & PAD_Y)) y_kept = 0;
    if (!(now & PAD_A)) a_mine = 0;
    last = now;
    uint64_t out = y_kept ? now & ~PAD_Y : now;
    if (b_mine) out = (out & ~PAD_B) | PAD_Y;
    if (a_mine) out = (out & ~PAD_A) | PAD_B;
    *buttons = out;
}

/* (research) Link's state machine's set-state (f_80953270: x0 component 107, w1 layer, x2 &name, w3, w4): the upper body's
   weapon names logged with the guest frames that asked */
int hos_oot_set_state(Ctx *c) {
    static int on = -1;
    if (on < 0) on = getenv("HOS_DRAW_LOG") != NULL;
    const uint64_t c107 = vr_game_link_c107();
    if (!on || !c107 || c->x[0] != c107 || !c->x[2]) return 0;
    uint64_t name = 0;
    char s[48] = "?";
    if (!(vr_game_rd(c->x[2], &name, 8) && name > 0x80000000ULL && vr_game_rd(name, s, 47) && s[0] >= 'A' && s[0] <= 'z') &&
        !(vr_game_rd(c->x[2] + 8, &name, 8) && name > 0x80000000ULL && vr_game_rd(name, s, 47) && s[0] >= 'A' && s[0] <= 'z'))
        return 0;   /* (&name, or a layer's record: its name at +8) */
    s[47] = 0;
    static int first;
    if (!first++) hos_log("draw: first call, x2 %#llx: %s", (unsigned long long)c->x[2], s);
    if (!strstr(s, "Equip") && !strstr(s, "Upper") && !strstr(s, "Guard")) return 0;
    char bt[256] = "";
    uint64_t fp = c->x[29], fr[2];
    for (int d = 0; d < 12 && fp && vr_game_rd(fp, fr, 16); d++) {
        snprintf(bt + strlen(bt), sizeof bt - strlen(bt), " %llx", (unsigned long long)fr[1]);
        if (fr[0] <= fp) break;
        fp = fr[0];
    }
    hos_log("draw: layer %u %s w3 %#x w4 %#x lr %#llx frames%s", (unsigned)c->x[1], s, (unsigned)c->x[3], (unsigned)c->x[4],
            (unsigned long long)c->x[30], bt);
    return 0;
}

/* (research) the upper body's selector's tests (x0 Link's actor), their results logged as they change */
static int upper_test_log(Ctx *c, uint64_t addr, int k) {
    static __thread int inside;
    static int on = -1;
    if (on < 0) on = getenv("HOS_DRAW_LOG") != NULL;
    if (inside || !on) return 0;
    if (c->x[0] != vr_game_link_actor()) {
        static int told[8];
        if (vr_game_link_actor() && told[k] < 3) told[k]++, hos_log("upper test %llx: x0 %#llx, Link's actor %#llx, c107 %#llx", (unsigned long long)addr,
                                            (unsigned long long)c->x[0], (unsigned long long)vr_game_link_actor(),
                                            (unsigned long long)vr_game_link_c107());
        return 0;
    }
    const A64Fn fn = a64_lookup(addr);
    if (!fn) return 0;
    inside = 1;
    fn(c);
    inside = 0;
    static unsigned last[8] = {9, 9, 9, 9, 9, 9, 9, 9};
    const unsigned r = (unsigned)c->x[0] & 0xffff;
    if (r != last[k]) {
        char st[48] = "";
        const uint64_t c107 = vr_game_link_c107();
        if (c107 && readable(c107 + 0x244, 47)) memcpy(st, GP(c107 + 0x244), 47), st[47] = 0;
        hos_log("upper test %llx: %#x in %s", (unsigned long long)addr, r, st);
        last[k] = r;
    }
    return 1;
}
int hos_oot_ut_75b0(Ctx *c) { return upper_test_log(c, 0x804c75b0ULL, 0); }
int hos_oot_ut_60d0(Ctx *c) { return upper_test_log(c, 0x804c60d0ULL, 1); }
int hos_oot_ut_8260(Ctx *c) { return upper_test_log(c, 0x804c8260ULL, 2); }
int hos_oot_ut_7470(Ctx *c) { return upper_test_log(c, 0x804c7470ULL, 3); }
int hos_oot_ut_9c30(Ctx *c) { return upper_test_log(c, 0x804b9c30ULL, 4); }
int hos_oot_ut_7120(Ctx *c) { return upper_test_log(c, 0x804c7120ULL, 5); }
