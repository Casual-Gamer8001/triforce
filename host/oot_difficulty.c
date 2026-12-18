/* SPDX-License-Identifier: GPL-3.0-or-later */
/* (Triforce) Gameplay > Mechanics > Difficulty: the Lesser Enemies, Mini-Bosses and Bosses pages' HP, DMG and Speed Modifiers
   (0.00 to 10.00, 0 the game's own), each named one's own while its Use Override is On (host/oot_targets.h), its kind's General
   ones else. Played as they are: a modifier v makes 100% + v x 100% (0.2: 120%), 4000% at most.
   - HP: an enemy's damage sum divided by its HP percent at its Life step (hook S, nx2/oot_difficulty.py), the rest carried to its
     next hit in hundredths; nothing written into its life, so it lasts that many times as long.
   - DMG: Link's sum multiplied the same, by the percent of the named one his Life's hit record names (its kind's when it is no
     named one: a boss's while a boss lives in the map, a mini-boss's while one does, else the lesser enemies').
   - Speed: an enemy's animations played at its percent times their rate (not while an event plays) and its character
     controller's forward speed scaled the same (host/hos_main.c hos_oot_cct_speed).
   Each frame at Link's update (host/hos_main.c). NetPlay's lobby plays its own (its Scales count the players): while it says so
   (hos_oot_difficulty_lobby) nothing here is applied */
#include "hos.h"
#include "oot_targets.h"
#include "../gpu/vk/vk_api.h"
#include <math.h>
#include <string.h>

int rx_option(int id, int otherwise);
uint64_t oot_link_actor(void);
void hos_oot_enemy_speed_set(const uint64_t *controllers, const uint32_t *percent, size_t n);   /* host/hos_main.c */

#define MANAGER_AT 0x84eb1888ULL
#define LISTS 0x118
#define LIST_HEAD 0x670
#define LIST_COUNT 0x10
#define NODE_OWNER 0x10
#define ACTOR_NODE 0x538
#define ACTOR_VTABLE 0x84b45e18ULL
#define WALK_MOST 8192
#define LIFE_AT 0x2b8      /* (an actor's Life component: [+0x270] + 0x2b8) */
#define LIFE_RECORD 0x240  /* (a Life's hit record: its attacker's handle first) */
#define CCT_VTABLE 0x84c54f10ULL
#define SCAN_NS 250000000LL
#define FOUND_MOST 96
#define PCT_MOST 4000u
#define PCT_LEAST 5u
#define STALE_NS 500000000LL

static int ok(uint64_t a, uint64_t n) { return a >= 0x10000 && hos_guest_range(a, n); }
static uint64_t ld64(uint64_t a) { return ok(a, 8) ? *(const uint64_t *)GP(a) : 0; }
static uint32_t ld32(uint64_t a) { return ok(a, 4) ? *(const uint32_t *)GP(a) : 0; }
static float ldf(uint64_t a) {
    float f = 0.0f;
    if (ok(a, 4)) memcpy(&f, GP(a), 4);
    return f;
}
static void name_of(uint64_t actor, char *out, size_t cap) {   /* (its name, +0x260) */
    const uint64_t p = ld64(actor + 0x260);
    size_t i = 0;
    for (; p && i + 1 < cap && ok(p + i, 1) && *(const char *)GP(p + i); i++) out[i] = *(const char *)GP(p + i);
    out[i] = 0;
}
static int alive(uint64_t a) {   /* (present or asleep, its own node on the list, an actor's vtable) */
    const uint32_t st = a ? ld32(a + 0x2c) : 0;
    return a && (st == 4 || st == 6) && ld64(a + ACTOR_NODE + NODE_OWNER) == a && ld64(a) == ACTOR_VTABLE;
}
static uint64_t component(uint64_t actor, uint64_t at) {
    const uint64_t comps = ld64(actor + 0x270);
    return comps ? ld64(comps + at) : 0;
}
static uint64_t cct_of(uint64_t actor) {   /* (its character controller, as host/hos_main.c finds Link's; 0 none) */
    uint64_t p = ld64(actor + 0x270);
    static const unsigned offsets[] = {80, 32, 16, 8};
    for (unsigned i = 0; p && i < 4; i++) p = ld64(p + offsets[i]);
    return p && ld64(p) == CCT_VTABLE ? p : 0;
}
static uint64_t as_ctl(uint64_t actor) {   /* (its animations' controller: [[[comps + 0x40] + 0x18] + 0x18], slots counted at +0x18) */
    const uint64_t as = component(actor, 0x40), inner = as ? ld64(as + 0x18) : 0, ctl = inner ? ld64(inner + 0x18) : 0;
    return ctl && (int32_t)ld32(ctl + 0x18) >= 1 ? ctl : 0;
}

/* ---- the settings: each kind's General modifiers and each named one's own, in hundredths ---- */
static int general(int kind, int r) {
    static const int ids[2][3] = {{HOS_OPT_NP_SCALING, HOS_OPT_NP_ENEMY_DAMAGE, HOS_OPT_NP_ENEMY_SPEED},
                                  {HOS_OPT_NP_BOSS_HP, HOS_OPT_NP_BOSS_DAMAGE, HOS_OPT_NP_BOSS_SPEED}};
    return rx_option(kind == OOT_TGT_MINI ? HOS_OPT_NP_MINI_SET + r * 2 : ids[kind == OOT_TGT_BOSS][r], 0);
}
static uint32_t pct_of(int v) {
    const uint32_t p = 100u + (uint32_t)(v > 0 ? v : 0);
    return p > PCT_MOST ? PCT_MOST : p;
}
static uint32_t kind_pct[3][3];   /* ([kind][row]) */
static uint32_t own_pct[OOT_TARGET_COUNT][3];
static uint32_t tgt_dmg_pct[OOT_TARGET_COUNT];   /* (for the hit on Link a named one made: hook S, any thread) */
static void settings_read(void) {
    for (int k = 0; k < 3; k++)
        for (int r = 0; r < 3; r++) kind_pct[k][r] = pct_of(general(k, r));
    for (int t = 0; t < OOT_TARGET_COUNT; t++) {
        const int kind = oot_target_kind(t), on = rx_option(HOS_OPT_NP_TARGET_ON_BASE + t, 0) == 1;
        for (int r = 0; r < 3; r++) own_pct[t][r] = on ? pct_of(rx_option(HOS_OPT_NP_TARGET_BASE + t * 6 + r * 2, 0)) : kind_pct[kind][r];
        __atomic_store_n(&tgt_dmg_pct[t], own_pct[t][OOT_TGT_DMG], __ATOMIC_RELAXED);
    }
}

/* ---- the scaled Life components, published once a frame for hook S (any thread) ---- */
static uint64_t scale_key[FOUND_MOST];   /* (its component | 1 for Link's, multiplied; 0 none) */
static uint32_t scale_pct[FOUND_MOST];
static int32_t scale_carry[FOUND_MOST];
static uint32_t scale_n;
static int64_t scale_at;
static void scale_set(const uint64_t *lives, const uint32_t *pct, const uint8_t *mul, size_t n) {
    uint32_t count = 0;
    for (size_t j = 0; j < n && count < FOUND_MOST; j++) {
        if (!lives[j] || (lives[j] & 7) || (pct[j] == 100 && !mul[j]) || pct[j] < PCT_LEAST || pct[j] > PCT_MOST) continue;
        const uint64_t want = lives[j] | (mul[j] ? 1ULL : 0);
        if (__atomic_load_n(&scale_key[count], __ATOMIC_RELAXED) != want) {   /* (another's slot now: its carry starts at 0) */
            __atomic_store_n(&scale_key[count], 0, __ATOMIC_RELEASE);
            __atomic_store_n(&scale_carry[count], 0, __ATOMIC_RELAXED);
            __atomic_store_n(&scale_pct[count], pct[j], __ATOMIC_RELAXED);
            __atomic_store_n(&scale_key[count], want, __ATOMIC_RELEASE);
        } else __atomic_store_n(&scale_pct[count], pct[j], __ATOMIC_RELAXED);
        count++;
    }
    for (uint32_t i = count; i < FOUND_MOST; i++)
        if (__atomic_load_n(&scale_key[i], __ATOMIC_RELAXED)) __atomic_store_n(&scale_key[i], 0, __ATOMIC_RELEASE);
    __atomic_store_n(&scale_n, count, __ATOMIC_RELAXED);
    __atomic_store_n(&scale_at, hos_now_ns(), __ATOMIC_RELEASE);
}
/* (the named one Link's Life's hit record names: its own DMG percent, else pct) */
static uint32_t attacker_pct(uint64_t life, uint32_t pct) {
    if (!ok(life + LIFE_RECORD, 16)) return pct;
    uint64_t handle;
    memcpy(&handle, GP(life + LIFE_RECORD), 8);
    const uint64_t a = handle && ok(handle + 0x40, 0x10) ? ld64(handle + 0x40) : 0;
    const uint32_t st = a && ok(a + 0x2c, 4) ? ld32(a + 0x2c) : 0;
    if (!a || (st >= 7 && st <= 11)) return pct;
    char name[64];
    name_of(a, name, sizeof name);
    const int t = name[0] ? oot_target_of(name) : -1;
    return t >= 0 ? __atomic_load_n(&tgt_dmg_pct[t], __ATOMIC_RELAXED) : pct;
}
/* hook S, any thread: this frame's damage sum for that Life component (now: its life before the step): an enemy's divided by its
   HP percent, Link's multiplied by his attacker's DMG percent */
int32_t hos_oot_difficulty_life_step(uint64_t life, int32_t now, int32_t sum) {
    (void)now;
    if (sum <= 0 || !life || (life & 7) || !__atomic_load_n(&scale_n, __ATOMIC_RELAXED)) return sum;
    if (hos_now_ns() - __atomic_load_n(&scale_at, __ATOMIC_ACQUIRE) > STALE_NS) return sum;
    for (int i = 0; i < FOUND_MOST; i++) {
        const uint64_t k = __atomic_load_n(&scale_key[i], __ATOMIC_ACQUIRE);
        if (!k || (k & ~7ULL) != life) continue;
        int64_t p = (int64_t)__atomic_load_n(&scale_pct[i], __ATOMIC_RELAXED);
        if (k & 1ULL) p = (int64_t)attacker_pct(life, (uint32_t)p);
        if (p == 100 || p < PCT_LEAST) return sum;
        const int64_t carry = __atomic_load_n(&scale_carry[i], __ATOMIC_RELAXED);
        if (k & 1ULL) {
            const int64_t total = (int64_t)sum * p + carry;
            __atomic_store_n(&scale_carry[i], (int32_t)(total % 100), __ATOMIC_RELAXED);
            return total / 100 > INT32_MAX ? INT32_MAX : (int32_t)(total / 100);
        }
        const int64_t total = (int64_t)sum * 100 + carry;
        __atomic_store_n(&scale_carry[i], (int32_t)(total % p), __ATOMIC_RELAXED);
        return (int32_t)(total / p);
    }
    return sum;
}

/* ---- the animations' rates: each slot's +0xd4 as the game set it, times the factor; put back once no longer sped up (while it
   is still that actor's and the rate still ours) ---- */
#define RATES_MOST 256
#define AS_SLOTS_MOST 8
typedef struct {
    uint64_t actor, slot;
    float base, wrote;
} Rate;
static Rate rates[RATES_MOST];
static int n_rates;
static void rates_frame(const uint64_t *actors, const float *factor, int n) {
    static Rate next[RATES_MOST];
    int m = 0;
    for (int i = 0; i < n; i++) {
        const uint64_t ctl = as_ctl(actors[i]), arr = ctl ? ld64(ctl + 0x20) : 0;
        const int32_t count = ctl ? (int32_t)ld32(ctl + 0x18) : 0;
        for (int k = 0; arr && k < count && k < AS_SLOTS_MOST && m < RATES_MOST; k++) {
            const uint64_t slot = ld64(arr + 0x48 * (uint64_t)k);
            if (!slot || !ok(slot + 0xd4, 4)) continue;
            const float cur = ldf(slot + 0xd4);
            float base = cur;
            for (int j = 0; j < n_rates; j++)
                if (rates[j].slot == slot && rates[j].actor == actors[i]) {
                    if (cur == rates[j].wrote) base = rates[j].base;
                    break;
                }
            if (!isfinite(base) || fabsf(base) > 8.0f) continue;
            const float w = base * factor[i];
            if (w != cur) memcpy(GP(slot + 0xd4), &w, 4);
            next[m].actor = actors[i], next[m].slot = slot, next[m].base = base, next[m].wrote = w, m++;
        }
    }
    for (int j = 0; j < n_rates; j++) {
        int kept = 0;
        for (int i = 0; i < m && !kept; i++) kept = next[i].slot == rates[j].slot && next[i].actor == rates[j].actor;
        if (!kept && alive(rates[j].actor) && ok(rates[j].slot + 0xd4, 4) && ldf(rates[j].slot + 0xd4) == rates[j].wrote)
            memcpy(GP(rates[j].slot + 0xd4), &rates[j].base, 4);
    }
    memcpy(rates, next, sizeof *next * (size_t)m), n_rates = m;
}

/* ---- the map's enemies: walked 4 times a second ---- */
typedef struct {
    uint64_t actor;
    int t, kind;
} Found;
static Found found[FOUND_MOST];
static int n_found;
static void walk(void) {
    n_found = 0;
    const uint64_t manager = ld64(MANAGER_AT), lists = manager ? ld64(manager + LISTS) : 0;
    if (!lists) return;
    const uint64_t head = lists + LIST_HEAD;
    uint64_t node = ld64(head);
    for (uint32_t walked = 0; node && node != head && walked < WALK_MOST && n_found < FOUND_MOST; walked++, node = ld64(node)) {
        const uint64_t a = ld64(node + NODE_OWNER);
        if (!a || a + ACTOR_NODE != node || !alive(a)) continue;
        char name[96];
        name_of(a, name, sizeof name);
        if (strncmp(name, "Enemy_", 6) || strstr(name, "_Dictionary") || strstr(name, "_Attention")) continue;
        const int t = oot_target_of(name);
        found[n_found].actor = a, found[n_found].t = t, found[n_found].kind = t >= 0 ? oot_target_kind(t) : OOT_TGT_ENEMY, n_found++;
    }
}

static int64_t lobby_at;
/* host/netplay_mobs.c, the game's thread, each frame of a lobby's scaling: none applied here for a moment */
void hos_oot_difficulty_lobby(void) { __atomic_store_n(&lobby_at, hos_now_ns(), __ATOMIC_RELAXED); }

/* host/hos_main.c, Link's update (the game's thread): event 1 while an event plays */
void hos_oot_difficulty_frame(int event) {
    static int64_t ran_at, walked_at;
    const int64_t now = hos_now_ns();
    if (ran_at && now - ran_at < 2000000LL) return;   /* (once a frame) */
    ran_at = now;
    static uint64_t lives[FOUND_MOST + 1], ctls[FOUND_MOST], sped[FOUND_MOST];
    static uint32_t pct[FOUND_MOST + 1], pcts[FOUND_MOST];
    static uint8_t mul[FOUND_MOST + 1];
    static float sped_by[FOUND_MOST];
    int n = 0, nc = 0, ns = 0;
    if (now - __atomic_load_n(&lobby_at, __ATOMIC_RELAXED) < STALE_NS) {   /* (NetPlay's lobby plays its own) */
        if (n_rates) rates_frame(sped, sped_by, 0);
        if (__atomic_load_n(&scale_n, __ATOMIC_RELAXED)) scale_set(lives, pct, mul, 0);
        return;
    }
    if (now - walked_at >= SCAN_NS) walked_at = now, walk(), settings_read();
    int boss = 0, mini = 0;
    for (int i = 0; i < n_found; i++) {
        const Found *f = &found[i];
        if (!alive(f->actor)) continue;
        boss |= f->kind == OOT_TGT_BOSS, mini |= f->kind == OOT_TGT_MINI;
        const uint32_t *p = f->t >= 0 ? own_pct[f->t] : kind_pct[f->kind];
        const uint32_t hp = p[OOT_TGT_HP], sp = p[OOT_TGT_SPEED];
        const uint64_t life = hp != 100 ? component(f->actor, LIFE_AT) : 0;
        if (life) lives[n] = life, pct[n] = hp, mul[n] = 0, n++;
        if (sp == 100) continue;
        const uint64_t ctl = cct_of(f->actor);
        if (ctl) ctls[nc] = ctl, pcts[nc] = sp, nc++;
        if (!event) sped[ns] = f->actor, sped_by[ns] = (float)sp / 100.0f, ns++;
    }
    const uint64_t link = oot_link_actor(), life = link ? component(link, LIFE_AT) : 0;
    if (life) lives[n] = life, pct[n] = kind_pct[boss ? OOT_TGT_BOSS : mini ? OOT_TGT_MINI : OOT_TGT_ENEMY][OOT_TGT_DMG], mul[n] = 1, n++;
    scale_set(lives, pct, mul, (size_t)n);
    hos_oot_enemy_speed_set(ctls, pcts, (size_t)nc);
    rates_frame(sped, sped_by, ns);
}
