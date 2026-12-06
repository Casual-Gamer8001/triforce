/* ((Triforce) NetPlay, the save) The world flags a lobby shares (netplay/sync.bin, scripts/netplay/sync_list.py: progress
   Bools and the opened-for-good Bool64bitKeys), on the game's thread from the frame's head (host/netplay_puppet.c).

   Read from the game data 4 times a second (as bits by the list's order: the Bools, then the keys, then the quests' steps)
   and told to the lobby as save items (netplay_proto.h NP_SV_*: a flag up, a key, a flag lowered, a quest's step, each by
   the game's own hash of its name), only what this join has not told and the lobby has not, queued for host/netplay.c,
   which sends NP_SAVE_BATCH bytes of them a quarter second. The lobby's items come back the same way; one this game's list
   has not is passed over, so a lobby of other builds (another list) shares what both lists hold. What the lobby has and
   ours lacks is set through the game's own setters, never written in place: they queue the change for the frame's
   applier, which keeps the live and the saved value together. Never while an event plays, never before Link is in a map.
   The flags the game lowers itself are not progress (saved as progress is): the list's build gives each a class
   (scripts/netplay/lowered_flags.txt). Own (a conversation's state, Link's side of an NPC): never shared. Once (a cutscene's
   or a trigger's, lowered again at once): when it rises in our game and not from the network, sent as a one-off
   (NP_EV_FLAG) that the server gives only to those in our scene, who set it once and never send it on. A flag outside both
   Down (progress that goes down: Mido stops blocking, a carpenter is freed): its bit in the pages says it was lowered,
   merged as the others are, and the lobby's lowers ours; read only once the save has every start flag (past the intro,
   before which a new save has none of them up yet). A flag outside the classes
   that our game lowers while Link stays in a map is taken as own from then on, for this run. The netplay-flag-hunting branch
   (NETPLAY_FLAG_HUNTING 1) also writes it to netplay/lowered.txt, read again at the next start, for
   scripts/netplay/lowered_review.py to compare with the list's for the list's next build.
   Quest steps (the list's Enums, their values in the order a quest goes): after the flags' bits, n - 1 bits for an Enum of
   n values, the first k up for its step k; the server keeps a quest's furthest step, set in ours through the game's setter
   when it is further than ours (never back).

   The game data's manager gdm (gpu/vk/oot_game_data.h): the Bools' section at +0 (entries 0x18 bytes, the live bit +0x16;
   the queue's capacity +0x30, its count in the low 20 bits of +0x40); the Bool64bitKeys' at +0xc58 (+0 the count, +8 the
   entries, 16 bytes {u64 key, u32 reset type, live bit +0xc}, ascending by key; the queue's capacity +0x10, its count +0x20).
   The Enums' section at +0x240 as the Bools' is (its count +0x250, entries +0x258, the hash table +0x260 of +0x26c, the
   queue's capacity +0x270, its count +0x280): entries 0x38 bytes, values as their names' hashes: +0x18 the default, +0x1c the live one, +0x20 the saved one.
   Setters: f_806a2b20 (gdm, value, name hash), f_83781720 (gdm, value, key), f_80400980 (gdm, the value's hash, name hash). A
   full queue ends the game: a frame queues at most a quarter of any */
#include "hos.h"
#include "hos_paths.h"
#include "netplay_proto.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int hos_netplay_save_session(void);   /* host/netplay.c */
int hos_netplay_save_out(int session, const uint8_t *items, size_t n);
size_t hos_netplay_save_in(int session, uint8_t *out, size_t cap, int *lost);
void hos_netplay_flag_out(const NpFlagEvent *e);
int hos_netplay_flag_in(NpFlagEvent *e);

#define GDM_SLOT (0x80020000ULL + 0x4c7e180)
#define BOOL_SET 0x806a2b20ULL
#define KEY_SET 0x83781720ULL
#define ENUM_SET 0x80400980ULL
#define ENUMS 0x240ULL
#ifndef NETPLAY_FLAG_HUNTING
#define NETPLAY_FLAG_HUNTING 0   /* (1 on the netplay-flag-hunting branch: netplay/lowered.txt kept) */
#endif
#define PAGE 32   /* (bytes: 256 flags) */
#define MAX_PAGES 511

static struct {
    int tried, ok, pages;
    uint32_t digest, nb, nk;
    uint32_t *bools;
    uint64_t *keys;
    int32_t *at;   /* (each flag's entry in the game data, -1 none; nb + nk) */
    uint8_t *cls;  /* (each flag's class: 0 shared, 1 once, 2 own, 3 down) */
    uint32_t *once, n_once;   /* (the once flags' places) */
    uint32_t *down, n_down, *start, n_start;   /* (the down flags' places; the start flags') */
    uint32_t ne, nbits;   /* (the quests; every bit, the flags' and the steps') */
    uint32_t *ename, *en, *ebase, *efirst, *evals;   /* (each quest's name hash, values, first bit, first in evals) */
    int32_t *eat;   /* (each quest's entry, -1 none) */
} list;
static uint8_t once_was[4096], once_net[4096];   /* (by once flag: up at the last frame; set from the network) */
static uint64_t gdm_was, bents_was, kents_was, eents_was;
static int32_t *elevel;   /* (each quest's step in our game at the last read, -1 not known) */
static uint8_t local[MAX_PAGES][PAGE], lobby[MAX_PAGES][PAGE], want[MAX_PAGES][PAGE];
static uint8_t prev[MAX_PAGES][PAGE], own[MAX_PAGES][PAGE];   /* (the last frame's; the flags not shared: not class 0) */
static uint8_t told[MAX_PAGES][PAGE];   /* (what this join told the lobby; lobby: what it has, told or heard) */
static uint8_t *told_step, *lobby_step;   /* (by quest) */
static int wanting, applied, prev_ok, session;
static int64_t next_read, prev_map;

static int ok(uint64_t a, uint64_t n) { return a >= 0x10000 && hos_guest_range(a, n); }
static uint64_t ld64(uint64_t a) { return ok(a, 8) ? *(const uint64_t *)GP(a) : 0; }
static uint32_t ld32(uint64_t a) { return ok(a, 4) ? *(const uint32_t *)GP(a) : 0; }
static uint8_t ld8(uint64_t a) { return ok(a, 1) ? *(const uint8_t *)GP(a) : 0; }

static void game_file(char *path, size_t cap, const char *name) {
    hos_game_path_a(path, MAX_PATH);
    char *b = strrchr(path, '\\'), *f = strrchr(path, '/'), *slash = b > f ? b : f;
    snprintf(slash ? slash + 1 : path, cap - (size_t)(slash ? slash + 1 - path : 0), "%s", name);
}

/* a flag's place in the list (-1 none): b a Bool's hash, else a key */
static int64_t place(int key, uint64_t v) {
    uint32_t lo = key ? list.nb : 0, hi = key ? list.nb + list.nk : list.nb;
    while (lo < hi) {
        const uint32_t mid = lo + (hi - lo) / 2;
        const uint64_t at = key ? list.keys[mid - list.nb] : list.bools[mid];
        if (at == v) return mid;
        if (at < v) lo = mid + 1;
        else hi = mid;
    }
    return -1;
}

static int once_of(uint32_t g) {
    uint32_t lo = 0, hi = list.n_once;
    while (lo < hi) {
        const uint32_t mid = lo + (hi - lo) / 2;
        if (list.once[mid] == g) return (int)mid;
        if (list.once[mid] < g) lo = mid + 1;
        else hi = mid;
    }
    return -1;
}

static void lowered_load(void) {
    if (!NETPLAY_FLAG_HUNTING) return;
    char path[MAX_PATH + 32], line[64];
    game_file(path, sizeof path, "netplay/lowered.txt");
    FILE *f = fopen(path, "r");
    int n = 0;
    if (!f) return;
    while (fgets(line, sizeof line, f)) {
        const int64_t g = (line[0] == 'b' || line[0] == 'k') ? place(line[0] == 'k', strtoull(line + 1, NULL, 0)) : -1;
        if (g >= 0) own[g >> 8][(g >> 3) & 31] |= (uint8_t)(1u << (g & 7)), n++;
    }
    fclose(f);
    if (n) hos_log("netplay: %d more flags the game lowers itself (netplay/lowered.txt): not shared", n);
}

static void lowered_add(uint32_t g) {
    if (!NETPLAY_FLAG_HUNTING) return;
    char path[MAX_PATH + 32];
    game_file(path, sizeof path, "netplay/lowered.txt");
    FILE *f = fopen(path, "a");
    if (f) {
        if (g < list.nb) fprintf(f, "b 0x%08x\n", list.bools[g]);
        else fprintf(f, "k 0x%llx\n", (unsigned long long)list.keys[g - list.nb]);
        fclose(f);
    }
    if (g < list.nb) hos_log("netplay: the game lowered flag 0x%08x itself: not shared from now on", list.bools[g]);
    else hos_log("netplay: the game lowered key 0x%llx itself: not shared from now on", (unsigned long long)list.keys[g - list.nb]);
}

static void load(void) {
    list.tried = 1;
    char path[MAX_PATH + 32];
    game_file(path, sizeof path, "netplay/sync.bin");
    FILE *in = fopen(path, "rb");
    if (!in) {
        hos_log("netplay: no netplay/sync.bin: the save is not shared");
        return;
    }
    fseek(in, 0, SEEK_END);
    const long size = ftell(in);
    fseek(in, 0, SEEK_SET);
    uint8_t *d = size > 16 && size < (8 << 20) ? (uint8_t *)malloc((size_t)size) : NULL;
    const int read = d && fread(d, 1, (size_t)size, in) == (size_t)size;
    fclose(in);
    uint32_t head[4];
    if (read) memcpy(head, d, 16);
    const uint64_t at_start = 16 + 5ULL * head[2] + 9ULL * head[3];
    uint32_t n_start = 0;
    if (read && (uint64_t)size >= at_start + 4) memcpy(&n_start, d + at_start, 4);
    uint64_t at_enums = at_start + 4 + 4ULL * n_start, e_end = at_enums + 4;
    uint32_t ne = 0, nvals = 0, ebits = 0;
    if (read && (uint64_t)size >= e_end) memcpy(&ne, d + at_enums, 4);
    for (uint32_t k = 0; read && k < ne && e_end + 8 <= (uint64_t)size && ne < 4096; k++) {
        uint32_t n;
        memcpy(&n, d + e_end + 4, 4);
        if (n < 2 || n > 4096) break;
        e_end += 8 + 4ULL * n, nvals += n, ebits += n - 1;
    }
    if (!read || memcmp(head, "TFSY", 4) || head[1] != 4 || e_end != (uint64_t)size || ne >= 4096 ||
        (head[2] + head[3] + ebits + 255) / 256 > MAX_PAGES) {
        hos_log("netplay: netplay/sync.bin did not read: the save is not shared");
        free(d);
        return;
    }
    uint32_t h = 2166136261u;
    for (long i = 0; i < size; i++) h = (h ^ d[i]) * 16777619u;
    list.digest = h ? h : 1, list.nb = head[2], list.nk = head[3];
    list.bools = (uint32_t *)malloc(4ULL * list.nb + 1), list.keys = (uint64_t *)malloc(8ULL * list.nk + 1);
    const uint32_t total = list.nb + list.nk;
    list.at = (int32_t *)malloc(4ULL * total + 1), list.cls = (uint8_t *)malloc(total + 1);
    list.once = (uint32_t *)malloc(4ULL * total + 1), list.down = (uint32_t *)malloc(4ULL * total + 1);
    list.start = (uint32_t *)malloc(4ULL * n_start + 1);
    list.ename = (uint32_t *)malloc(4ULL * ne + 1), list.en = (uint32_t *)malloc(4ULL * ne + 1);
    list.ebase = (uint32_t *)malloc(4ULL * ne + 1), list.efirst = (uint32_t *)malloc(4ULL * ne + 1);
    list.evals = (uint32_t *)malloc(4ULL * nvals + 1), list.eat = (int32_t *)malloc(4ULL * ne + 1);
    elevel = (int32_t *)malloc(4ULL * ne + 1);
    told_step = (uint8_t *)calloc(ne + 1, 1), lobby_step = (uint8_t *)calloc(ne + 1, 1);
    if (!list.bools || !list.keys || !list.at || !list.cls || !list.once || !list.down || !list.start || !list.ename || !list.en ||
        !list.ebase || !list.efirst || !list.evals || !list.eat || !elevel || !told_step || !lobby_step) {
        free(d);
        return;
    }
    memcpy(list.bools, d + 16, 4ULL * list.nb), memcpy(list.keys, d + 16 + 4ULL * list.nb, 8ULL * list.nk);
    memcpy(list.cls, d + 16 + 4ULL * list.nb + 8ULL * list.nk, total);
    memcpy(list.start, d + at_start + 4, 4ULL * n_start), list.n_start = n_start;
    list.ne = ne, list.nbits = head[2] + head[3] + ebits;
    for (uint32_t k = 0, o = (uint32_t)at_enums + 4, v = 0, b = head[2] + head[3]; k < ne; k++) {
        memcpy(&list.ename[k], d + o, 4), memcpy(&list.en[k], d + o + 4, 4);
        memcpy(list.evals + v, d + o + 8, 4ULL * list.en[k]);
        list.efirst[k] = v, list.ebase[k] = b, list.eat[k] = -1, elevel[k] = -1;
        o += 8 + 4 * list.en[k], v += list.en[k], b += list.en[k] - 1;
    }
    free(d);
    for (uint32_t k = 0; k < list.n_start; k++)
        if (list.start[k] >= total) list.n_start = 0;
    uint32_t n_own = 0;
    for (uint32_t g = 0; g < total; g++) {
        if (list.cls[g] == 1 && list.n_once < sizeof once_was) list.once[list.n_once++] = g;
        if (list.cls[g] == 3) list.down[list.n_down++] = g;
        if (list.cls[g]) own[g >> 8][(g >> 3) & 31] |= (uint8_t)(1u << (g & 7)), n_own += list.cls[g] == 2;
    }
    list.pages = (int)((list.nbits + 255) / 256), list.ok = 1;
    hos_log("netplay: the save's shared flags: %u flags, %u keys, %u quests (%d pages); %u one-off, %u the player's own, %u going "
            "down", list.nb, list.nk, list.ne, list.pages, list.n_once, n_own, list.n_down);
    lowered_load();
}

/* a name's entry in a section of the game data (its hash table +0x20 of +0x2c, its count +0x10), -1 none */
static int32_t entry(uint64_t sec, uint32_t hash) {
    const uint64_t table = ld64(sec + 0x20);
    const uint32_t count = ld32(sec + 0x10), size = ld32(sec + 0x2c);
    if (!table || !size || size > 200000) return -1;
    for (uint32_t i = hash % size, n = 0; n < size; i = i + 1 < size ? i + 1 : 0, n++) {
        const uint32_t got = ld32(table + 8ULL * i);
        if (!got) break;
        if (got == hash) {
            const uint32_t idx = ld32(table + 8ULL * i + 4);
            return idx < count ? (int32_t)idx : -1;
        }
    }
    return -1;
}

/* a quest's step in our game (its value's place in the list's order), -1 not known */
static int32_t step_of(uint64_t eents, uint32_t k) {
    if (list.eat[k] < 0) return -1;
    const uint32_t v = ld32(eents + 0x38ULL * (uint32_t)list.eat[k] + 0x1c);
    for (uint32_t i = 0; i < list.en[k]; i++)
        if (list.evals[list.efirst[k] + i] == v) return (int32_t)i;
    return -1;
}

/* the quest a bit is of (the steps' bits, after the flags'), by its first bit */
static uint32_t quest_of(uint32_t g) {
    uint32_t lo = 0, hi = list.ne;
    while (hi - lo > 1) {
        const uint32_t mid = lo + (hi - lo) / 2;
        if (list.ebase[mid] <= g) lo = mid;
        else hi = mid;
    }
    return lo;
}

/* a quest by its name's hash (the list's ascending), -1 none */
static int32_t quest_named(uint32_t name) {
    uint32_t lo = 0, hi = list.ne;
    while (lo < hi) {
        const uint32_t mid = lo + (hi - lo) / 2;
        if (list.ename[mid] == name) return (int32_t)mid;
        if (list.ename[mid] < name) lo = mid + 1;
        else hi = mid;
    }
    return -1;
}

#define BIT(a, g) (((a)[(g) >> 8][((g) >> 3) & 31] >> ((g) & 7)) & 1)
#define SET(a, g) ((a)[(g) >> 8][((g) >> 3) & 31] |= (uint8_t)(1u << ((g) & 7)))

/* the lobby's items new to us, into its bits (one our list has not: passed over) */
static void heard(void) {
    static uint8_t in[16 << 10];
    int lost = 0;
    for (size_t n; (n = hos_netplay_save_in(session, in, sizeof in, &lost));)
        for (size_t at = 0; at < n; at += np_sv_size(in[at])) {
            const uint8_t kind = in[at];
            uint64_t v = 0;
            memcpy(&v, in + at + 1, kind == NP_SV_KEY ? 8 : 4);
            if (kind == NP_SV_STEP) {
                const int32_t k = quest_named((uint32_t)v);
                const uint8_t st = in[at + 5];
                if (k < 0 || st <= lobby_step[k]) continue;
                lobby_step[k] = st;
                for (uint32_t b = 0; b < st && b < list.en[k] - 1; b++) SET(lobby, list.ebase[k] + b);
                continue;
            }
            const int64_t g = place(kind == NP_SV_KEY, v);
            if (g >= 0 && (list.cls[g] == 3) == (kind == NP_SV_DOWN)) SET(lobby, (uint32_t)g);
        }
    if (lost) hos_log("netplay: %d of the lobby's save frames found no room and were lost", lost);
}

/* ours the lobby has not had from us or anyone: queued as items (a down flag's bit: lowered) */
static void tell(const uint8_t offer[MAX_PAGES][PAGE]) {
    static uint8_t out[8 << 10];
    size_t n = 0;
    static uint32_t pending[2048];
    uint32_t np = 0;
    for (uint32_t g = 0; g <= list.nb + list.nk; g++) {
        const int end = g == list.nb + list.nk;
        if (!end && !(BIT(offer, g) && !BIT(told, g) && !BIT(lobby, g))) continue;
        if (end || n + 9 > sizeof out || np == sizeof pending / sizeof *pending) {
            if (n && !hos_netplay_save_out(session, out, n)) return;   /* (no room: the rest next time) */
            for (uint32_t i = 0; i < np; i++) SET(told, pending[i]);
            n = 0, np = 0;
            if (end) break;
        }
        if (g < list.nb) {
            out[n] = list.cls[g] == 3 ? NP_SV_DOWN : NP_SV_FLAG;
            memcpy(out + n + 1, &list.bools[g], 4), n += 5;
        } else {
            out[n] = NP_SV_KEY;
            memcpy(out + n + 1, &list.keys[g - list.nb], 8), n += 9;
        }
        pending[np++] = g;
    }
    n = 0;
    for (uint32_t k = 0; k < list.ne; k++) {   /* (a quest's step further than told or heard) */
        if (elevel[k] <= 0 || elevel[k] > 255 || (uint8_t)elevel[k] <= told_step[k] || (uint8_t)elevel[k] <= lobby_step[k]) continue;
        out[n] = NP_SV_STEP, memcpy(out + n + 1, &list.ename[k], 4), out[n + 5] = (uint8_t)elevel[k], n += 6;
        told_step[k] = (uint8_t)elevel[k];
    }
    if (n && !hos_netplay_save_out(session, out, n))
        for (uint32_t k = 0; k < list.ne; k++) told_step[k] = 0;   /* (no room: told again next time) */
}

/* each flag's entry, again whenever the game data's tables moved */
static int resolve(uint64_t gdm) {
    const uint64_t table = ld64(gdm + 0x20), bents = ld64(gdm + 0x18), kents = ld64(gdm + 0xc60), eents = ld64(gdm + ENUMS + 0x18);
    const uint32_t size = ld32(gdm + 0x2c), kn = ld32(gdm + 0xc58);
    if (!table || !bents || !size || size > 200000 || !kents || !kn || (list.ne && !eents)) return 0;
    if (gdm == gdm_was && bents == bents_was && kents == kents_was && eents == eents_was) return 1;
    int missing = 0;
    for (uint32_t k = 0; k < list.nb; k++) list.at[k] = entry(gdm, list.bools[k]), missing += list.at[k] < 0;
    uint32_t j = 0;   /* (both ascending: one walk) */
    for (uint32_t k = 0; k < list.nk; k++) {
        while (j < kn && ld64(kents + 16ULL * j) < list.keys[k]) j++;
        list.at[list.nb + k] = j < kn && ld64(kents + 16ULL * j) == list.keys[k] ? (int32_t)j : -1;
        missing += list.at[list.nb + k] < 0;
    }
    for (uint32_t k = 0; k < list.ne; k++) {
        const int32_t at = entry(gdm + ENUMS, list.ename[k]);   /* (its values as the list's, or not used) */
        const uint64_t e = eents + 0x38ULL * (uint32_t)(at < 0 ? 0 : at), vals = ld64(e + 0x30);
        int same = at >= 0 && ld32(e + 0x28) == list.en[k] && vals;
        for (uint32_t v = 0; same && v < list.en[k]; v++) same = ld32(vals + 4ULL * v) == list.evals[list.efirst[k] + v];
        list.eat[k] = same ? at : -1, missing += !same;
    }
    gdm_was = gdm, bents_was = bents, kents_was = kents, eents_was = eents;
    hos_log("netplay: the save's flags found in the game data (%d not)", missing);
    return 1;
}

static int live(uint64_t bents, uint64_t kents, uint32_t g) {
    const int32_t at = list.at[g];
    if (at < 0) return 0;
    return g < list.nb ? ld8(bents + 0x18ULL * (uint32_t)at + 0x16) & 1 : ld8(kents + 16ULL * (uint32_t)at + 0xc) & 1;
}

static void call3(Ctx *c, uint64_t fn, uint64_t a0, uint64_t a1, uint64_t a2) {
    const A64Fn f = a64_lookup(fn);
    if (!f) return;
    const Ctx saved = *c;
    c->x[31] = (c->x[31] - 0x100) & ~15ULL;
    c->x[0] = a0, c->x[1] = a1, c->x[2] = a2, c->x[3] = 0;
    f(c);
    *c = saved;
}

static uint32_t room(uint64_t count_at, uint64_t cap_at) {
    const uint32_t n = ld32(count_at) & 0xfffff, cap = ld32(cap_at) / 4;
    return n < cap ? cap - n : 0;
}

/* host/netplay_puppet.c: once a frame while Link is in a steady map (event: one plays; map: when that map began; scene: its
   np_scene_id) */
void hos_netplay_save_frame(Ctx *c, int event, int64_t map, uint32_t scene) {
    if (!list.tried) load();
    if (!list.ok) return;
    const uint64_t gdm = ld64(ld64(GDM_SLOT));
    if (!gdm || !resolve(gdm)) return;
    const int64_t now = hos_now_ns();
    memset(local, 0, sizeof local);   /* (every frame: a one-off is up a frame or a few) */
    const uint64_t bents = ld64(gdm + 0x18), kents = ld64(gdm + 0xc60);
    for (uint32_t g = 0; g < list.nb + list.nk; g++)
        if (live(bents, kents, g)) local[g >> 8][(g >> 3) & 31] |= (uint8_t)(1u << (g & 7));
    const uint64_t eents = ld64(gdm + ENUMS + 0x18);
    const int same = prev_ok && map == prev_map;
    for (uint32_t k = 0; k < list.ne; k++) {   /* (a quest's step: its first bits) */
        const int32_t st = step_of(eents, k);
        if (same && st >= 0 && elevel[k] > st)
            hos_log("netplay: quest 0x%08x went back from step %d to %d in the same map", list.ename[k], elevel[k], st);
        elevel[k] = st;
        for (int32_t b = 0; b < st; b++) {
            const uint32_t g = list.ebase[k] + (uint32_t)b;
            local[g >> 8][(g >> 3) & 31] |= (uint8_t)(1u << (g & 7));
        }
    }
    if (!same) memset(once_net, 0, sizeof once_net);
    if (same)   /* (lowered since the last frame, in the same map: by the game; a flag's, not a step's) */
        for (int p = 0; p < list.pages; p++)
            for (int i = 0; i < PAGE; i++) {
                uint8_t down = prev[p][i] & (uint8_t)~local[p][i] & (uint8_t)~own[p][i];
                for (int b = 0; b < 8; b++)
                    if ((uint32_t)(p * 256 + i * 8 + b) >= list.nb + list.nk) down &= (uint8_t)~(1u << b);
                if (!down) continue;
                for (int b = 0; b < 8; b++)
                    if (down & (1u << b)) lowered_add((uint32_t)(p * 256 + i * 8 + b));
                own[p][i] |= down;
            }
    for (uint32_t k = 0; k < list.n_once; k++) {   /* (a one-off risen: ours sent to our scene, the network's not again) */
        const uint32_t g = list.once[k];
        const int up = (local[g >> 8][(g >> 3) & 31] >> (g & 7)) & 1;
        if (up && !once_was[k] && same && scene) {
            if (once_net[k]) once_net[k] = 0;
            else {
                NpFlagEvent e;
                memset(&e, 0, sizeof e);
                e.scene = scene, e.key = g >= list.nb, e.value = g < list.nb ? list.bools[g] : list.keys[g - list.nb];
                hos_netplay_flag_out(&e);
                hos_log("netplay: one-off %s 0x%llx sent to our scene", e.key ? "key" : "flag", (unsigned long long)e.value);
            }
        }
        once_was[k] = (uint8_t)up;
    }
    memcpy(prev, local, sizeof prev), prev_ok = 1, prev_map = map;
    NpFlagEvent in;
    while (!event && hos_netplay_flag_in(&in)) {   /* (another's one-off: set once, in the scene it rose in) */
        const int64_t g = place(in.key, in.value);
        const int k = g >= 0 ? once_of((uint32_t)g) : -1;
        const uint32_t rb = room(gdm + 0x40, gdm + 0x30), rk = room(gdm + 0xc78, gdm + 0xc68);
        if (k < 0 || in.scene != scene || list.at[g] < 0 || !(in.key ? rk : rb)) continue;
        once_net[k] = 1;
        call3(c, in.key ? KEY_SET : BOOL_SET, gdm, 1, in.value);
        hos_log("netplay: another's one-off %s 0x%llx set", in.key ? "key" : "flag", (unsigned long long)in.value);
    }
    const int s = hos_netplay_save_session();
    if (s != session) {   /* (another join, or none: nothing told or heard yet) */
        session = s, wanting = 0;
        memset(told, 0, sizeof told), memset(lobby, 0, sizeof lobby), memset(want, 0, sizeof want);
        memset(told_step, 0, list.ne + 1), memset(lobby_step, 0, list.ne + 1);
    }
    if (session) heard();
    if (now >= next_read && session) {   /* (4 times a second: ours for the lobby, and what the lobby has that we lack) */
        next_read = now + 250000000LL;
        static uint8_t offer[MAX_PAGES][PAGE];
        int started = list.n_start > 0;   /* (past the intro: the down flags read) */
        for (uint32_t k = 0; k < list.n_start; k++) started &= (local[list.start[k] >> 8][(list.start[k] >> 3) & 31] >> (list.start[k] & 7)) & 1;
        for (int p = 0; p < list.pages; p++)
            for (int i = 0; i < PAGE; i++) offer[p][i] = local[p][i] & (uint8_t)~own[p][i];
        for (uint32_t k = 0; started && k < list.n_down; k++) {   /* (a down flag's bit: it was lowered) */
            const uint32_t g = list.down[k];
            if (!((local[g >> 8][(g >> 3) & 31] >> (g & 7)) & 1) && list.at[g] >= 0) offer[g >> 8][(g >> 3) & 31] |= (uint8_t)(1u << (g & 7));
        }
        tell((const uint8_t (*)[PAGE])offer);
        wanting = 0;
        {
            for (int p = 0; p < list.pages; p++)
                for (int i = 0; i < PAGE; i++)
                    wanting |= (want[p][i] = lobby[p][i] & (uint8_t)~local[p][i] & (uint8_t)~own[p][i]) != 0;
            for (uint32_t k = 0; started && k < list.n_down; k++) {   /* (lowered in the lobby, up in ours) */
                const uint32_t g = list.down[k], bit = 1u << (g & 7);
                if ((lobby[g >> 8][(g >> 3) & 31] & bit) && (local[g >> 8][(g >> 3) & 31] & bit))
                    want[g >> 8][(g >> 3) & 31] |= (uint8_t)bit, wanting = 1;
            }
        }
        if (applied) hos_log("netplay: %d of the lobby's flags set", applied), applied = 0;
    }
    if (!wanting || event) return;
    uint32_t rb = room(gdm + 0x40, gdm + 0x30), rk = room(gdm + 0xc78, gdm + 0xc68), re = room(gdm + ENUMS + 0x40, gdm + ENUMS + 0x30), g = 0;
    int left = 0;
    for (const uint32_t total = list.nbits; g < total && (rb || rk || re); g++) {
        uint8_t *w = &want[g >> 8][(g >> 3) & 31];
        if (!*w) {
            g |= 7;
            continue;
        }
        if (!(*w & (1u << (g & 7)))) continue;
        if (g >= list.nb + list.nk) {   /* (a quest the lobby has further: its furthest step, never back) */
            const uint32_t k = quest_of(g), end = list.ebase[k] + list.en[k] - 1;
            if (!re) {
                left = 1, g = end - 1;
                continue;
            }
            int32_t to = 0;
            while ((uint32_t)to < list.en[k] - 1 && (lobby[(list.ebase[k] + to) >> 8][((list.ebase[k] + to) >> 3) & 31] >> ((list.ebase[k] + to) & 7)) & 1) to++;
            for (uint32_t b = list.ebase[k]; b < end; b++) want[b >> 8][(b >> 3) & 31] &= (uint8_t)~(1u << (b & 7));
            const int32_t st = step_of(eents, k);
            if (st >= 0 && to > st) {
                call3(c, ENUM_SET, gdm, list.evals[list.efirst[k] + (uint32_t)to], list.ename[k]), re--, applied++;
                hos_log("netplay: quest 0x%08x from step %d to the lobby's %d", list.ename[k], st, to);
            }
            g = end - 1;
            continue;
        }
        if (g < list.nb ? !rb : !rk) {
            left = 1;
            continue;
        }
        *w &= (uint8_t)~(1u << (g & 7));
        if (list.at[g] < 0) continue;
        const uint64_t value = list.cls[g] != 3;   /* (a down flag lowered) */
        if (g < list.nb) call3(c, BOOL_SET, gdm, value, list.bools[g]), rb--;
        else call3(c, KEY_SET, gdm, value, list.keys[g - list.nb]), rk--;
        applied++;
    }
    if (g >= list.nbits && !left) wanting = 0;
}
