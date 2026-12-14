/* ((Triforce) NetPlay, the save) The progress a lobby shares (netplay/sync.bin, scripts/netplay/sync_list.py: progress Bools,
   the opened-for-good Bool64bitKeys, the quests' steps, the values: the pouch's items, the counts, what the lobby's rules
   share), on the game's thread from the frame's head (host/netplay_puppet.c), as save items (netplay_proto.h NP_SV_*, each by
   the game's own hash of its name), queued for host/netplay.c, which sends NP_SAVE_BATCH bytes of them a quarter second. An
   item this game's list does not hold is passed over, so a lobby of other builds shares what both lists hold.

   The lobby's save is the first save to reach it, and every other is made the same (a vanilla lobby, as the modloader's):
   once our save is loaded we ask for it (NP_SAVE_ASK). A lobby with none takes ours whole (SEED: everything told, then
   SEEDED). Else its whole save comes (then ALL) and ours is made to match it, progress past it taken back too (MIRROR), and
   again after every load of a map (a save loaded, a death's reload: nothing of another save's slips in). A mirror runs a
   pass each frame it can (an event or a map's load costs it nothing: in the lab, 12-08, a 5 s clock ran out during a load
   with 4777 differences left), until nothing is left or MIRROR_STALL passes in a row take nothing more back; what it could
   not take back is then held: never told as ours while it stays as it is, so a joiner's save past the lobby's never reaches
   it, and let go once a later mirror takes it back or play changes it. Then (LIVE) every
   frame our changes are told: a flag up, a key, a down flag lowered, a quest further, a value's change (a count's as the
   difference, the server summing everyone's; a value's as itself), and the lobby's are set: a flag up, a quest further, a
   value as the lobby has it. Never written in place: through the game's own setters, which queue the change for the
   frame's applier (live and saved together). Never while an event plays, never before Link is in a map.

   The flags the game lowers itself are not progress (saved as progress is): the list's build gives each a class
   (scripts/netplay/lowered_flags.txt). Own (a conversation's state, Link's side of an NPC): never shared. Once (a cutscene's
   or a trigger's, lowered again at once): when it rises in our game and not from the network, sent as a one-off
   (NP_EV_FLAG) that the server gives only to those in our scene, who set it once (in the same map of the place alone: a
   place's maps for either age share a scene) and never send it on. Down (progress that
   goes down: Mido stops blocking, a carpenter is freed): its lowering is what is shared; read only once the save has every
   start flag (past the intro). A flag outside the classes that our game lowers while Link stays in a map is taken as own
   from then on, for this run. The netplay-flag-hunting branch (NETPLAY_FLAG_HUNTING 1) also writes it to
   netplay/lowered.txt, read again at the next start, for scripts/netplay/lowered_review.py to compare with the list's.
   Values by class: owned items (0 or 1; the bottles too, their contents apart), counts (tokens, heart pieces, the hearts'
   and magic's most), and as the lobby's rules say: ammo, masks, rupees, the bottles' contents; a randomizer lobby keeps the
   counts and the trade sequences each player's own (its counts from the collected flags: to come).

   The game data's manager gdm (gpu/vk/oot_game_data.h), a section a kind (+0x60 each): the Bools' at +0 (entries 0x18
   bytes, the live bit +0x16), the Ints' at +0xc0 (0x28 bytes: +0x18 the default, +0x1c the live value, +0x20 the saved),
   the Enums' at +0x240 (0x38 bytes: values as their names' hashes, +0x18 the default, +0x1c live, +0x20 saved; +0x28 the
   count of its values, +0x30 their hashes), each with its count +0x10, entries +0x18, hash table +0x20 of +0x2c, queue's
   capacity +0x30 and count in the low 20 bits of +0x40; the Bool64bitKeys' at +0xc58 (+0 the count, +8 the entries, 16
   bytes {u64 key, u32 reset type, live bit +0xc}, ascending; the queue's capacity +0x10, its count +0x20). Setters (gdm,
   value, name): f_806a2b20 Bool, f_80183b70 Int, f_80400980 Enum (the value's hash), f_83781720 key. A full queue ends the
   game: a frame queues at most a quarter of any */
#include "hos.h"
#include "hos_paths.h"
#include "netplay_proto.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int hos_netplay_save_session(void);   /* host/netplay.c */
int hos_netplay_save_out(int session, const uint8_t *items, size_t n);
size_t hos_netplay_save_in(int session, uint8_t *out, size_t cap, int *lost);
int hos_netplay_save_rules(int session, NpRules *out);
void hos_netplay_save_ask(int session);
void hos_netplay_save_seeded(int session);
int hos_netplay_save_state(int session);
void hos_netplay_flag_out(const NpFlagEvent *e);
int hos_netplay_flag_in(NpFlagEvent *e);

#define GDM_SLOT (0x80020000ULL + 0x4c7e180)
#define BOOL_SET 0x806a2b20ULL
#define INT_SET 0x80183b70ULL
#define ENUM_SET 0x80400980ULL
#define KEY_SET 0x83781720ULL
#define INTS 0xc0ULL
#define ENUMS 0x240ULL
#ifndef NETPLAY_FLAG_HUNTING
#define NETPLAY_FLAG_HUNTING 0   /* (1 on the netplay-flag-hunting branch: netplay/lowered.txt kept) */
#endif
#define PAGE 32   /* (bytes: 256 flags) */
#define MAX_PAGES 511
#define MIRROR_STALL 120   /* (a mirror's passes in a row that took nothing more back: done, what is left held back) */
#define PENDING_MOST 2000000000LL  /* (a value set and not read back by then: taken as it reads) */

enum { V_OWNED = 1, V_COUNT, V_AMMO, V_MASK, V_RUPEES, V_BOTTLE, V_TRADE, V_MOST };   /* (sync_list.py's VALUE_*; V_MOST a count that
                                                                                      only grows: a drop never told) */
enum { P_IDLE, P_WAIT, P_SEED, P_MIRROR, P_LIVE };

static struct {
    int tried, ok, pages;
    uint32_t nb, nk;
    uint32_t *bools;
    uint64_t *keys;
    int32_t *at;   /* (each flag's entry in the game data, -1 none; nb + nk) */
    uint8_t *cls;  /* (each flag's class: 0 shared, 1 once, 2 own, 3 down) */
    uint32_t *once, n_once;   /* (the once flags' places) */
    uint32_t *down, n_down, *start, n_start;   /* (the down flags' places; the start flags') */
    uint32_t ne, *ename, *en, *efirst, *evals;   /* (the quests: name hash, values, first in evals) */
    int32_t *eat;
    uint32_t nv, *vname;   /* (the values: name hash, type 0 Int 1 Enum, class V_*) */
    uint8_t *vtype, *vcls;
    int32_t *vat;
} list;
static uint8_t once_was[4096], once_net[4096];   /* (by once flag: up at the last frame; set from the network) */
static uint64_t gdm_was, bents_was, kents_was, eents_was, ients_was;
static uint8_t local[MAX_PAGES][PAGE], lobby[MAX_PAGES][PAGE];   /* (the flags and keys: ours; the lobby's, heard or told) */
static uint8_t prev[MAX_PAGES][PAGE], own[MAX_PAGES][PAGE];   /* (the last frame's; the flags not shared: not class 0) */
static uint8_t told[MAX_PAGES][PAGE];
/* (what a mirror that gave up left of ours: never told to the lobby as progress, as long as it stays as it was) */
static uint8_t held[MAX_PAGES][PAGE];
static int32_t *elevel, *estep, *etold, *ehold;   /* (each quest's step: ours, -1 not known; the lobby's, -1 none; told; held, -1 none) */
static int32_t *vlocal, *vlobby, *vlast, *vtarget, *vhold, *vrefused;   /* (each value: ours; the lobby's; ours as last told or set; being set to;
                                                                 an Enum's held, INT32_MIN none) */
static uint8_t *vread, *vhas, *vpend;   /* (ours read; the lobby's heard; a set not read back yet) */
static int64_t *vpend_at;
/* the game's own handle of a value, where it has one (a GameData-bound Int: +8 the value it keeps, +0xc its name's hash,
   written back over the game data from the game's threads by f_80183b20, nx2/oot_patches.py's hook), and when it was last
   seen written: set too when the value is, or its next write undoes ours (PlayerStatus.MaxLife: the life's handles) */
static volatile uint64_t *vhandle;
static volatile int64_t *vhandle_at;
#define HANDLE_FRESH 1000000000LL
static NpRules rules;
static int phase, session, prev_ok, started, applied;
static int64_t prev_map;
static int mirror_best, mirror_stall;   /* (the fewest differences a mirror has had, -1 none yet; its passes since) */

static int ok(uint64_t a, uint64_t n) { return a >= 0x10000 && hos_guest_range(a, n); }
static uint64_t ld64(uint64_t a) { return ok(a, 8) ? *(const uint64_t *)GP(a) : 0; }
static uint32_t ld32(uint64_t a) { return ok(a, 4) ? *(const uint32_t *)GP(a) : 0; }
static uint8_t ld8(uint64_t a) { return ok(a, 1) ? *(const uint8_t *)GP(a) : 0; }

#define BIT(a, g) (((a)[(g) >> 8][((g) >> 3) & 31] >> ((g) & 7)) & 1)
#define SET(a, g) ((a)[(g) >> 8][((g) >> 3) & 31] |= (uint8_t)(1u << ((g) & 7)))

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

/* a name in an ascending list of hashes, -1 none */
static int32_t named(const uint32_t *names, uint32_t n, uint32_t name) {
    uint32_t lo = 0, hi = n;
    while (lo < hi) {
        const uint32_t mid = lo + (hi - lo) / 2;
        if (names[mid] == name) return (int32_t)mid;
        if (names[mid] < name) lo = mid + 1;
        else hi = mid;
    }
    return -1;
}

static int once_of(uint32_t g) { return named(list.once, list.n_once, g); }

static void lowered_load(void) {
    if (!NETPLAY_FLAG_HUNTING) return;
    char path[MAX_PATH + 32], line[64];
    game_file(path, sizeof path, "netplay/lowered.txt");
    FILE *f = fopen(path, "r");
    int n = 0;
    if (!f) return;
    while (fgets(line, sizeof line, f)) {
        const int64_t g = (line[0] == 'b' || line[0] == 'k') ? place(line[0] == 'k', strtoull(line + 1, NULL, 0)) : -1;
        if (g >= 0) SET(own, (uint32_t)g), n++;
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

static void *take(size_t n) { return calloc(n ? n : 1, 1); }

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
    uint32_t head[4] = {0};
    if (read) memcpy(head, d, 16);
    const uint64_t at_start = 16 + 5ULL * head[2] + 9ULL * head[3];
    uint32_t n_start = 0, ne = 0, nvals = 0, nv = 0;
    if (read && (uint64_t)size >= at_start + 4) memcpy(&n_start, d + at_start, 4);
    const uint64_t at_enums = at_start + 4 + 4ULL * n_start;
    uint64_t at = at_enums + 4;
    if (read && (uint64_t)size >= at) memcpy(&ne, d + at_enums, 4);
    for (uint32_t k = 0; read && k < ne && ne < 4096 && at + 8 <= (uint64_t)size; k++) {
        uint32_t n;
        memcpy(&n, d + at + 4, 4);
        if (n < 2 || n > 4096) break;
        at += 8 + 4ULL * n, nvals += n;
    }
    const uint64_t at_values = at;
    if (read && (uint64_t)size >= at + 4) memcpy(&nv, d + at, 4), at += 4 + 8ULL * nv;
    if (!read || memcmp(head, "TFSY", 4) || head[1] != 5 || at != (uint64_t)size || ne >= 4096 || nv >= 65536 ||
        (head[2] + head[3] + 255) / 256 > MAX_PAGES) {
        hos_log("netplay: netplay/sync.bin did not read: the save is not shared");
        free(d);
        return;
    }
    list.nb = head[2], list.nk = head[3], list.ne = ne, list.nv = nv;
    const uint32_t total = list.nb + list.nk;
    list.bools = take(4ULL * list.nb), list.keys = take(8ULL * list.nk), list.at = take(4ULL * total), list.cls = take(total);
    list.once = take(4ULL * total), list.down = take(4ULL * total), list.start = take(4ULL * n_start);
    list.ename = take(4ULL * ne), list.en = take(4ULL * ne), list.efirst = take(4ULL * ne), list.evals = take(4ULL * nvals);
    list.eat = take(4ULL * ne), elevel = take(4ULL * ne), estep = take(4ULL * ne), etold = take(4ULL * ne), ehold = take(4ULL * ne);
    list.vname = take(4ULL * nv), list.vtype = take(nv), list.vcls = take(nv), list.vat = take(4ULL * nv);
    vlocal = take(4ULL * nv), vlobby = take(4ULL * nv), vlast = take(4ULL * nv), vtarget = take(4ULL * nv), vhold = take(4ULL * nv), vrefused = take(4ULL * nv);
    for (uint32_t i = 0; vrefused && i < nv; i++) vrefused[i] = INT32_MIN;
    vread = take(nv), vhas = take(nv), vpend = take(nv), vpend_at = take(8ULL * nv);
    vhandle = take(8ULL * nv), vhandle_at = take(8ULL * nv);
    if (!list.bools || !list.keys || !list.at || !list.cls || !list.once || !list.down || !list.start || !list.ename || !list.en ||
        !list.efirst || !list.evals || !list.eat || !elevel || !estep || !etold || !ehold || !list.vname || !list.vtype || !list.vcls ||
        !list.vat || !vlocal || !vlobby || !vlast || !vtarget || !vhold || !vread || !vhas || !vpend || !vpend_at || !vhandle ||
        !vhandle_at) {
        free(d);
        return;
    }
    memcpy(list.bools, d + 16, 4ULL * list.nb), memcpy(list.keys, d + 16 + 4ULL * list.nb, 8ULL * list.nk);
    memcpy(list.cls, d + 16 + 4ULL * list.nb + 8ULL * list.nk, total);
    memcpy(list.start, d + at_start + 4, 4ULL * n_start), list.n_start = n_start;
    for (uint32_t k = 0, o = (uint32_t)at_enums + 4, v = 0; k < ne; k++) {
        memcpy(&list.ename[k], d + o, 4), memcpy(&list.en[k], d + o + 4, 4);
        memcpy(list.evals + v, d + o + 8, 4ULL * list.en[k]);
        list.efirst[k] = v, list.eat[k] = -1, elevel[k] = -1;
        o += 8 + 4 * list.en[k], v += list.en[k];
    }
    for (uint32_t i = 0; i < nv; i++) {
        const uint8_t *e = d + at_values + 4 + 8ULL * i;
        memcpy(&list.vname[i], e, 4), list.vtype[i] = e[4], list.vcls[i] = e[5], list.vat[i] = -1;
    }
    free(d);
    for (uint32_t k = 0; k < list.n_start; k++)
        if (list.start[k] >= total) list.n_start = 0;
    uint32_t n_own = 0;
    for (uint32_t g = 0; g < total; g++) {
        if (list.cls[g] == 1 && list.n_once < sizeof once_was) list.once[list.n_once++] = g;
        if (list.cls[g] == 3) list.down[list.n_down++] = g;
        if (list.cls[g]) SET(own, g), n_own += list.cls[g] == 2;
    }
    list.pages = (int)((total + 255) / 256), list.ok = 1;
    hos_log("netplay: the save's shared flags: %u flags, %u keys, %u quests, %u values; %u one-off, %u the player's own, %u going "
            "down", list.nb, list.nk, list.ne, list.nv, list.n_once, n_own, list.n_down);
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

/* each flag's, quest's and value's entry, again whenever the game data's tables moved */
static int resolve(uint64_t gdm) {
    const uint64_t table = ld64(gdm + 0x20), bents = ld64(gdm + 0x18), kents = ld64(gdm + 0xc60), eents = ld64(gdm + ENUMS + 0x18),
                   ients = ld64(gdm + INTS + 0x18);
    const uint32_t size = ld32(gdm + 0x2c), kn = ld32(gdm + 0xc58);
    if (!table || !bents || !size || size > 200000 || !kents || !kn || !eents || !ients) return 0;
    if (gdm == gdm_was && bents == bents_was && kents == kents_was && eents == eents_was && ients == ients_was) return 1;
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
    for (uint32_t i = 0; i < list.nv; i++)
        list.vat[i] = entry(gdm + (list.vtype[i] ? ENUMS : INTS), list.vname[i]), missing += list.vat[i] < 0;
    gdm_was = gdm, bents_was = bents, kents_was = kents, eents_was = eents, ients_was = ients;
    hos_log("netplay: the save's shared game data found (%d not)", missing);
    return 1;
}

static int live(uint64_t bents, uint64_t kents, uint32_t g) {
    const int32_t at = list.at[g];
    if (at < 0) return 0;
    return g < list.nb ? ld8(bents + 0x18ULL * (uint32_t)at + 0x16) & 1 : ld8(kents + 16ULL * (uint32_t)at + 0xc) & 1;
}

/* a quest's step in our game (its value's place in the list's order), -1 not known */
static int32_t step_of(uint64_t eents, uint32_t k) {
    if (list.eat[k] < 0) return -1;
    const uint32_t v = ld32(eents + 0x38ULL * (uint32_t)list.eat[k] + 0x1c);
    for (uint32_t i = 0; i < list.en[k]; i++)
        if (list.evals[list.efirst[k] + i] == v) return (int32_t)i;
    return -1;
}

/* whether this lobby shares a value (its class, the lobby's rules) */
static int value_shared(uint32_t i) {
    const int rando = rules.type == NP_LOBBY_RANDOMIZER;
    switch (list.vcls[i]) {
    case V_OWNED: return 1;
    case V_COUNT: case V_TRADE: case V_MOST: return !rando;
    case V_AMMO: return (rules.sync & NP_SYNC_AMMO) != 0;
    case V_MASK: return (rules.sync & NP_SYNC_MASKS) != 0;
    case V_RUPEES: return (rules.sync & NP_SYNC_RUPEES) != 0;
    case V_BOTTLE: return (rules.sync & NP_SYNC_BOTTLES) != 0;
    default: return 0;
    }
}

/* what a value is to be from the lobby's (an owned item 0 or 1, a count not below 0; one the lobby has not: 0, a bottle's
   contents as they are) */
static int32_t value_target(uint32_t i) {
    if (list.vtype[i]) return vhas[i] ? vlobby[i] : vlocal[i];
    if (list.vcls[i] == V_MOST) return vhas[i] && vlobby[i] > vlocal[i] ? vlobby[i] : vlocal[i];
    const int32_t v = vhas[i] ? vlobby[i] : 0;
    if (list.vcls[i] == V_OWNED || list.vcls[i] == V_TRADE || list.vcls[i] == V_MASK) return v > 0;
    return v > 0 ? v : 0;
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

/* the lobby's items new to us (one our list has not: passed over) */
static void heard(void) {
    static uint8_t in[16 << 10];
    int lost = 0;
    for (size_t n; (n = hos_netplay_save_in(session, in, sizeof in, &lost));)
        for (size_t at = 0; at < n; at += np_sv_size(in[at])) {
            const uint8_t kind = in[at];
            uint64_t v = 0;
            uint32_t x = 0;
            memcpy(&v, in + at + 1, kind == NP_SV_KEY ? 8 : 4);
            if (np_sv_size(kind) == 9 && kind != NP_SV_KEY) memcpy(&x, in + at + 5, 4);
            if (kind == NP_SV_STEP) {
                const int32_t k = named(list.ename, list.ne, (uint32_t)v);
                if (k >= 0 && in[at + 5] > estep[k]) estep[k] = in[at + 5];
            } else if (kind == NP_SV_COUNT || kind == NP_SV_SET) {
                const int32_t i = named(list.vname, list.nv, (uint32_t)v);
                if (i >= 0 && !(kind == NP_SV_COUNT && list.vcls[i] == V_MOST)) vlobby[i] = (int32_t)x, vhas[i] = 1;
            } else {
                const int64_t g = place(kind == NP_SV_KEY, v);
                if (g >= 0 && (list.cls[g] == 3) == (kind == NP_SV_DOWN)) SET(lobby, (uint32_t)g);
            }
        }
    if (lost) hos_log("netplay: %d of the lobby's save frames found no room and were lost", lost);
}

/* ours the lobby has not: a flag up, a key, a down flag lowered (offer), a quest further, a value's change (all: our whole
   save, a seed). 1 all queued, 0 not (no room: the rest next time) */
static int tell_lobby(const uint8_t offer[MAX_PAGES][PAGE], int all) {
    static uint8_t out[8 << 10];
    static uint32_t pending[1500];
    size_t n = 0;
    uint32_t np = 0;
    for (uint32_t g = 0; g <= list.nb + list.nk; g++) {
        const int end = g == list.nb + list.nk;
        if (!end && !(BIT(offer, g) && !BIT(told, g) && !BIT(lobby, g) && !BIT(held, g))) continue;
        if (end || n + 9 > sizeof out || np == sizeof pending / sizeof *pending) {
            if (n && !hos_netplay_save_out(session, out, n)) return 0;
            for (uint32_t i = 0; i < np; i++) SET(told, pending[i]), SET(lobby, pending[i]);
            n = 0, np = 0;
            if (end) break;
        }
        if (g < list.nb) out[n] = list.cls[g] == 3 ? NP_SV_DOWN : NP_SV_FLAG, memcpy(out + n + 1, &list.bools[g], 4), n += 5;
        else out[n] = NP_SV_KEY, memcpy(out + n + 1, &list.keys[g - list.nb], 8), n += 9;
        pending[np++] = g;
    }
    for (uint32_t k = 0; k < list.ne; k++)   /* (a quest's step further than told or heard, and not one a mirror left held) */
        if (elevel[k] > 0 && elevel[k] < 256 && elevel[k] > etold[k] && elevel[k] > estep[k] && elevel[k] != ehold[k]) {
            if (n + 6 > sizeof out) {
                if (!hos_netplay_save_out(session, out, n)) return 0;
                n = 0;
            }
            out[n] = NP_SV_STEP, memcpy(out + n + 1, &list.ename[k], 4), out[n + 5] = (uint8_t)elevel[k], n += 6;
            etold[k] = elevel[k], estep[k] = elevel[k];
        }
    for (uint32_t i = 0; i < list.nv; i++) {   /* (a value: a count's change, a value's own) */
        if (!vread[i] || vpend[i] || !value_shared(i)) continue;
        const int enm = list.vtype[i] != 0;
        const int32_t d = vlocal[i] - vlast[i];
        const int most = !enm && list.vcls[i] == V_MOST;   /* (the highest kept: told as set, only above the lobby's) */
        if (most) {
            vlast[i] = vlocal[i];
            if (vhas[i] && vlocal[i] <= vlobby[i]) continue;
            if (n + 9 > sizeof out) {
                if (!hos_netplay_save_out(session, out, n)) return 0;
                n = 0;
            }
            out[n] = NP_SV_SET, memcpy(out + n + 1, &list.vname[i], 4), memcpy(out + n + 5, &vlocal[i], 4), n += 9;
            vlobby[i] = vlocal[i], vhas[i] = 1;
            continue;
        }
        if (enm ? (vhas[i] && vlocal[i] == vlobby[i] && !all) || vlocal[i] == vhold[i] : !d) continue;
        if (n + 9 > sizeof out) {
            if (!hos_netplay_save_out(session, out, n)) return 0;
            n = 0;
        }
        const uint32_t x = enm ? (uint32_t)vlocal[i] : (uint32_t)d;
        out[n] = enm ? NP_SV_SET : NP_SV_ADD, memcpy(out + n + 1, &list.vname[i], 4), memcpy(out + n + 5, &x, 4), n += 9;
        vlast[i] = vlocal[i], vlobby[i] = enm ? vlocal[i] : vlobby[i] + d, vhas[i] = 1;
    }
    return !n || hos_netplay_save_out(session, out, n);
}

/* a value set through the game's setter, read back before it is told again */
static void value_set(Ctx *c, uint64_t gdm, uint32_t i, int32_t to, int64_t now) {
    call3(c, list.vtype[i] ? ENUM_SET : INT_SET, gdm, (uint32_t)to, list.vname[i]);
    const uint64_t hdl = vhandle[i];   /* (its handle too, when the game keeps one: written lately, still this value's) */
    const int handled = hdl && now - vhandle_at[i] < HANDLE_FRESH && ok(hdl + 8, 8) && ld32(hdl + 0xc) == list.vname[i];
    if (handled) *(int32_t *)GP(hdl + 8) = to;
    hos_log("netplay: value 0x%08x set from %d to the lobby's %d%s", list.vname[i], vlocal[i], to, handled ? " (and its handle)" : "");
    vpend[i] = 1, vtarget[i] = to, vpend_at[i] = now, applied++;
}

/* ours made as the lobby's: every difference (mirror: progress past the lobby's taken back too; else only the lobby's news:
   a flag up, a down flag lowered, a quest further, a value as the lobby has it). The differences left (0: ours is the same) */
static int apply(Ctx *c, uint64_t gdm, int mirror, int64_t now) {
    uint32_t rb = room(gdm + 0x40, gdm + 0x30), rk = room(gdm + 0xc78, gdm + 0xc68), re = room(gdm + ENUMS + 0x40, gdm + ENUMS + 0x30),
             ri = room(gdm + INTS + 0x40, gdm + INTS + 0x30);
    int left = 0;
    for (uint32_t g = 0; g < list.nb + list.nk; g++) {
        if (list.at[g] < 0 || (list.cls[g] && list.cls[g] != 3) || (!list.cls[g] && BIT(own, g))) continue;
        const int up = BIT(local, g), has = BIT(lobby, g);
        int to;
        if (list.cls[g] == 3) {   /* (a down flag: lowered when the lobby's is; up again, in a mirror, past the intro) */
            if (has) to = 0;
            else if (mirror && started) to = 1;
            else continue;
        } else if (mirror) to = has;
        else if (has) to = 1;
        else continue;
        if (up == to) continue;
        uint32_t *r = g < list.nb ? &rb : &rk;
        if (!*r) {
            left++;
            continue;
        }
        if (g < list.nb) call3(c, BOOL_SET, gdm, (uint64_t)to, list.bools[g]);
        else call3(c, KEY_SET, gdm, (uint64_t)to, list.keys[g - list.nb]);
        (*r)--, applied++, left++;   /* (read back next frame: a mirror ends on a pass with nothing to set) */
    }
    for (uint32_t k = 0; k < list.ne; k++) {
        if (list.eat[k] < 0 || elevel[k] < 0) continue;
        const int32_t to = estep[k] > 0 ? estep[k] : 0;
        if (to == elevel[k] || (!mirror && to < elevel[k]) || to >= (int32_t)list.en[k]) continue;
        if (!re) {
            left++;
            continue;
        }
        call3(c, ENUM_SET, gdm, list.evals[list.efirst[k] + (uint32_t)to], list.ename[k]), re--, applied++, left++;
        hos_log("netplay: quest 0x%08x from step %d to the lobby's %d", list.ename[k], elevel[k], to);
    }
    for (uint32_t i = 0; i < list.nv; i++) {
        if (!vread[i] || !value_shared(i)) continue;
        if (vpend[i]) {
            left++;
            continue;
        }
        const int32_t to = value_target(i);
        if (to == vlocal[i] || to == vrefused[i]) continue;
        uint32_t *r = list.vtype[i] ? &re : &ri;
        if (!*r) {
            left++;
            continue;
        }
        value_set(c, gdm, i, to, now), (*r)--, left++;
    }
    return left;
}

/* a mirror that gave up: what it left of ours that the lobby has not, held back (never told to the lobby as progress) while it
   stays as it is, so a joiner's save past the lobby's does not reach it through a cut-short mirror (the lab, 12-08: a mirror
   timed out during a map's load with 4777 differences left, all told as progress then). The next mirror takes it back. The
   count held */
static int hold_back(const uint8_t offer[MAX_PAGES][PAGE]) {
    int n = 0;
    for (uint32_t g = 0; g < list.nb + list.nk; g++)
        if (BIT(offer, g) && !BIT(lobby, g) && !BIT(held, g)) SET(held, g), n++;
    for (uint32_t k = 0; k < list.ne; k++)
        if (elevel[k] > estep[k] && elevel[k] > etold[k]) ehold[k] = elevel[k], n++;
    for (uint32_t i = 0; i < list.nv; i++)
        if (list.vtype[i] && vread[i] && vhas[i] && vlocal[i] != vlobby[i]) vhold[i] = vlocal[i], n++;
    return n;
}

/* each frame: a hold let go once its flag, quest or value is no longer as the mirror left it (taken back, or changed in play) */
static void holds_release(const uint8_t offer[MAX_PAGES][PAGE]) {
    for (int p = 0; p < list.pages; p++)
        for (int i = 0; i < PAGE; i++) held[p][i] &= offer[p][i];
    for (uint32_t k = 0; k < list.ne; k++)
        if (ehold[k] >= 0 && elevel[k] != ehold[k]) ehold[k] = -1;
    for (uint32_t i = 0; i < list.nv; i++)
        if (vhold[i] != INT32_MIN && vlocal[i] != vhold[i]) vhold[i] = INT32_MIN;
}

static void holds_clear(void) {
    memset(held, 0, sizeof held);
    for (uint32_t k = 0; k < list.ne; k++) ehold[k] = -1;
    for (uint32_t i = 0; i < list.nv; i++) vhold[i] = INT32_MIN;
}

/* host/netplay_puppet.c: once a frame while Link is in a steady map (event: one plays; map: when that map began; scene: its
   place's np_scene_id; variant: the map's of its place, np_place) */
void hos_netplay_save_frame(Ctx *c, int event, int64_t map, uint32_t scene, unsigned variant) {
    if (!list.tried) load();
    if (!list.ok) return;
    const uint64_t gdm = ld64(ld64(GDM_SLOT));
    if (!gdm || !resolve(gdm)) return;
    const int64_t now = hos_now_ns();
    memset(local, 0, sizeof local);   /* (every frame: a one-off is up a frame or a few) */
    const uint64_t bents = ld64(gdm + 0x18), kents = ld64(gdm + 0xc60), eents = ld64(gdm + ENUMS + 0x18), ients = ld64(gdm + INTS + 0x18);
    for (uint32_t g = 0; g < list.nb + list.nk; g++)
        if (live(bents, kents, g)) SET(local, g);
    for (uint32_t k = 0; k < list.ne; k++) elevel[k] = step_of(eents, k);
    for (uint32_t i = 0; i < list.nv; i++) {
        vread[i] = list.vat[i] >= 0;
        if (!vread[i]) continue;
        const uint64_t e = list.vtype[i] ? eents + 0x38ULL * (uint32_t)list.vat[i] : ients + 0x28ULL * (uint32_t)list.vat[i];
        vlocal[i] = (int32_t)ld32(e + 0x1c);
        if (vpend[i] && (vlocal[i] == vtarget[i] || now - vpend_at[i] > PENDING_MOST)) {   /* (one the game would not take: not again) */
            if (vlocal[i] != vtarget[i]) vrefused[i] = vtarget[i], hos_log("netplay: value 0x%08x kept %d, the game refused %d", list.vname[i], vlocal[i], vtarget[i]);
            vpend[i] = 0, vlast[i] = vlocal[i];
        }
    }
    started = list.n_start > 0;   /* (past the intro: the down flags read) */
    for (uint32_t k = 0; k < list.n_start; k++) started &= BIT(local, list.start[k]);
    const int same = prev_ok && map == prev_map;
    if (!same) memset(once_net, 0, sizeof once_net);
    if (same && phase == P_LIVE)   /* (lowered since the last frame, in the same map: by the game) */
        for (int p = 0; p < list.pages; p++)
            for (int i = 0; i < PAGE; i++) {
                const uint8_t down = prev[p][i] & (uint8_t)~local[p][i] & (uint8_t)~own[p][i];
                if (!down) continue;
                for (int b = 0; b < 8; b++)
                    if (down & (1u << b)) lowered_add((uint32_t)(p * 256 + i * 8 + b));
                own[p][i] |= down;
            }
    for (uint32_t k = 0; k < list.n_once; k++) {   /* (a one-off risen: ours sent to our scene, the network's not again) */
        const uint32_t g = list.once[k];
        const int up = BIT(local, g);
        if (up && !once_was[k] && same && scene) {
            if (once_net[k]) once_net[k] = 0;
            else {
                NpFlagEvent e;
                memset(&e, 0, sizeof e);
                e.scene = scene, e.variant = (uint8_t)variant, e.key = g >= list.nb, e.value = g < list.nb ? list.bools[g] : list.keys[g - list.nb];
                hos_netplay_flag_out(&e);
                hos_log("netplay: one-off %s 0x%llx sent to our scene", e.key ? "key" : "flag", (unsigned long long)e.value);
            }
        }
        once_was[k] = (uint8_t)up;
    }
    memcpy(prev, local, sizeof prev), prev_ok = 1;
    NpFlagEvent in;
    while (!event && hos_netplay_flag_in(&in)) {   /* (another's one-off: set once, in the scene it rose in, the same map of it) */
        const int64_t g = place(in.key, in.value);
        const int k = g >= 0 ? once_of((uint32_t)g) : -1;
        const uint32_t rb = room(gdm + 0x40, gdm + 0x30), rk = room(gdm + 0xc78, gdm + 0xc68);
        if (k < 0 || in.scene != scene || in.variant != variant || list.at[g] < 0 || !(in.key ? rk : rb)) continue;
        once_net[k] = 1;
        call3(c, in.key ? KEY_SET : BOOL_SET, gdm, 1, in.value);
        hos_log("netplay: another's one-off %s 0x%llx set", in.key ? "key" : "flag", (unsigned long long)in.value);
    }

    const int s = hos_netplay_save_session();
    if (s != session) {   /* (another join, or none: nothing told or heard yet) */
        session = s, phase = P_IDLE;
        memset(told, 0, sizeof told), memset(lobby, 0, sizeof lobby);
        for (uint32_t k = 0; k < list.ne; k++) estep[k] = etold[k] = -1;
        for (uint32_t i = 0; i < list.nv; i++) vlast[i] = vlobby[i] = 0, vhas[i] = vpend[i] = 0, vrefused[i] = INT32_MIN;
        holds_clear();
        memset(&rules, 0, sizeof rules);
    }
    const int new_map = !(prev_map == map);
    prev_map = map;
    if (!session) return;
    heard();
    hos_netplay_save_rules(session, &rules);
    static uint8_t offer[MAX_PAGES][PAGE];
    for (int p = 0; p < list.pages; p++)
        for (int i = 0; i < PAGE; i++) offer[p][i] = local[p][i] & (uint8_t)~own[p][i];
    for (uint32_t k = 0; started && k < list.n_down; k++)   /* (a down flag's bit: it was lowered) */
        if (!BIT(local, list.down[k]) && list.at[list.down[k]] >= 0) SET(offer, list.down[k]);
    switch (phase) {
    case P_IDLE:   /* (our save loaded: the lobby's asked for) */
        hos_netplay_save_ask(session), phase = P_WAIT;
        hos_log("netplay: our save is loaded: the lobby's asked for");
        return;
    case P_WAIT: {
        const int st = hos_netplay_save_state(session);
        if (st == NP_SAVE_SEED) phase = P_SEED, hos_log("netplay: the lobby has no save yet: ours seeds it");
        else if (st == NP_SAVE_ALL) {
            heard();   /* (every item before ALL) */
            phase = P_MIRROR, mirror_best = -1, mirror_stall = 0;
            hos_log("netplay: the lobby's save came: ours is made the same");
        }
        return;
    }
    case P_SEED:
        if (tell_lobby((const uint8_t (*)[PAGE])offer, 1)) hos_netplay_save_seeded(session), phase = P_LIVE;
        return;
    case P_MIRROR: {
        /* (done when nothing is left, or when MIRROR_STALL passes in a row took nothing more back: only the passes it runs
           count, so an event or a map's load while it runs costs it nothing, and another map's load counts afresh) */
        if (new_map) mirror_best = -1, mirror_stall = 0;
        if (event) return;
        const int left = apply(c, gdm, 1, now);
        if (mirror_best < 0 || left < mirror_best) mirror_best = left, mirror_stall = 0;
        else mirror_stall++;
        if (!left || mirror_stall >= MIRROR_STALL) {
            if (left) {
                const int h = hold_back((const uint8_t (*)[PAGE])offer);
                hos_log("netplay: %d of our save's values did not take the lobby's: %d held back, not told", left, h);
            }
            hos_log("netplay: our save is the lobby's (%d set)", applied), applied = 0;
            for (uint32_t i = 0; i < list.nv; i++) vlast[i] = vlocal[i], vpend[i] = 0;
            phase = P_LIVE;
        }
        return;
    }
    default: break;
    }
    if (new_map) {   /* (a map loaded: a save's or a reload's, nothing of it the lobby has not) */
        phase = P_MIRROR, mirror_best = -1, mirror_stall = 0;
        return;
    }
    holds_release((const uint8_t (*)[PAGE])offer);
    tell_lobby((const uint8_t (*)[PAGE])offer, 0);
    static int64_t next_apply;
    if (!event && now >= next_apply) next_apply = now + 250000000LL, apply(c, gdm, 0, now);   /* (4 times a second) */
    static int64_t said;
    if (applied && now - said > 1000000000LL) hos_log("netplay: %d of the lobby's changes set", applied), applied = 0, said = now;
}

/* the flush's head (f_80183b20, nx2/oot_patches.py), any of the game's threads: a handle of one of our values, learned */
void hos_netplay_value_handle(Ctx *c) {
    if (!list.ok) return;
    const uint64_t hdl = c->x[0];
    const int32_t i = ok(hdl, 0x10) ? named(list.vname, list.nv, ld32(hdl + 0xc)) : -1;
    if (i >= 0) vhandle[i] = hdl, vhandle_at[i] = hos_now_ns();
}
