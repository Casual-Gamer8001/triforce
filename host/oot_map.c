/* (Triforce) the N64 menu's Map page's questions of the game (gpu/vk/vk_menu.cpp draw_n64_map, host->map_query): where Link
   is, the places visited (the game's IsVisitLocation.<place>), a dungeon's items (its DungeonInfo.<dungeon>), Link's place,
   the way into his room he last came through (the N64's red arrow: the game keeps none) */
#include "hos.h"
#include "hos_paths.h"
#include "oot_game.h"
#include "../gpu/vk/vk_api.h"
#include "../gpu/vk/oot_game_data.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int hos_oot_discord_map(char *out, size_t cap);                     /* host/hos_main.c */
int hos_oot_discord_state(int *event, int *loading, int *child);

/* a place visited: 1, 0 not, -1 not known */
static int visited(const char *place) {
    const OotDataMem m = oot_data_host_mem();
    char key[96];
    int v = 0;
    snprintf(key, sizeof key, "IsVisitLocation.%s", place);
    return oot_data_flag(&m, key, &v) ? v != 0 : -1;
}
/* a dungeon's items: bit 0 its Dungeon Map, 1 its Compass, 2 its Boss Key (held, or its boss door opened), bits 8 on its
   small keys; -1 not a dungeon the game knows */
static int dungeon_items(const char *dungeon) {
    const OotDataMem m = oot_data_host_mem();
    char key[96];
    int map = 0, compass = 0, boss = 0;
    int32_t keys = 0;
    snprintf(key, sizeof key, "DungeonInfo.%s.IsGetMap", dungeon);
    if (!oot_data_flag(&m, key, &map)) return -1;
    snprintf(key, sizeof key, "DungeonInfo.%s.IsGetCompass", dungeon), oot_data_flag(&m, key, &compass);
    snprintf(key, sizeof key, "DungeonInfo.%s.IsGetBossKey", dungeon), oot_data_flag(&m, key, &boss);
    /* (its boss door opened: the Boss Key used, still shown as the N64's. The doors' flags by their name's hash, each found by opening
       the door: each lock again cleared, saved and loaded (their names not known)) */
    static const struct { const char *dungeon; uint32_t door; } doors[] = {
        {"ForestTemple", 0xc894dccfu}, {"FireTemple", 0x222ff0e0u},  {"WaterTemple", 0x860d27e3u},
        {"ShadowTemple", 0x3f04ac16u}, {"SpiritTemple", 0x285a8443u}, {"InsideGanonCastle", 0x41d7e4ceu}};
    for (size_t i = 0; i < sizeof doors / sizeof doors[0] && !boss; i++)
        if (!strcmp(dungeon, doors[i].dungeon)) oot_data_flag_hash(&m, doors[i].door, &boss);
    snprintf(key, sizeof key, "DungeonInfo.%s.SmallKeyNum", dungeon), oot_data_int(&m, key, &keys);
    return (map != 0) | (compass != 0) << 1 | (boss != 0) << 2 | (keys > 0 ? (keys > 255 ? 255 : keys) : 0) << 8;
}

/* ---- the last way in: each room's ways in (<game folder>/n64_map/dungeons.txt, scripts/n64_map/map_data.py); passing one of
   another room than his own makes it his room and that way the one he came in by, the way he faced then the arrow's ---- */
#define WAYS_MOST 400
typedef struct { int room; float x, y, z; } Way;
static Way ways[WAYS_MOST];
static int ways_n;
static char ways_of[96];
static SRWLOCK came_lock = SRWLOCK_INIT;
static int came_room = -1;
static float came[5];   /* (x y z, the way he faced: x z) */

/* ---- the chests opened, live: the game's own list for the map it plays (what its minimap ticks as a chest opens), records of
   0x20 bytes {u64 the chest's placement, f32 x y z, u32 its floor, u32 opened}, its chests in MapParam's order. Not reached from
   anything known: found once a dungeon by its first chest's placement and place (scanned for on a thread of its own), each read
   checked against it. The save's Bool64bitKeys (gdm+0xc58) hold the chests' keys but never their opening */
typedef struct { uint64_t id; float x, z; } Chest;
#define CHESTS_MOST 64
static Chest chests[CHESTS_MOST];
static int chests_n;
static volatile uint64_t live_base;   /* (the first chest's record) */
static volatile LONG live_scanning;
static int64_t live_scan_at;

static DWORD WINAPI live_scan(void *arg) {
    const Chest c = *(const Chest *)arg;
    free(arg);
    const uint64_t used = hos_heap_used < hos_heap_size ? hos_heap_used : hos_heap_size;
    const uint8_t *p = (const uint8_t *)GP(HOS_HEAP_BASE);
    uint64_t found = 0;
    for (uint64_t o = 0; o + 0x20 <= used && !found; o += 8) {
        uint64_t v;
        memcpy(&v, p + o, 8);
        if (v != c.id) continue;
        float f[3];
        memcpy(f, p + o + 8, 12);
        if (fabsf(f[0] - c.x) < 0.05f && fabsf(f[2] - c.z) < 0.05f) found = HOS_HEAP_BASE + o;
    }
    live_base = found;
    InterlockedExchange(&live_scanning, 0);
    return 0;
}
/* a chest opened (its placement): 1, 0 not, -1 not known (the list not found yet: its scan begun) */
static int chest_opened(uint64_t id) {
    AcquireSRWLockExclusive(&came_lock);
    const int n = chests_n;
    const Chest first = n ? chests[0] : (Chest){0};
    ReleaseSRWLockExclusive(&came_lock);
    if (!n) return -1;
    const uint64_t b = live_base;
    uint64_t at;
    if (b && oot_game_rd(b, &at, 8) && at == first.id) {
        for (int i = 0; i < CHESTS_MOST; i++) {
            uint8_t r[0x20];
            if (!oot_game_rd(b + (uint64_t)i * 0x20, r, sizeof r)) break;
            memcpy(&at, r, 8);
            if (at == id) {
                uint32_t opened;
                memcpy(&opened, r + 0x18, 4);
                return opened != 0;
            }
        }
        return -1;
    }
    live_base = 0;
    const int64_t now = hos_now_ns();
    if (now - live_scan_at > 3000000000LL && !InterlockedCompareExchange(&live_scanning, 1, 0)) {
        live_scan_at = now;
        Chest *arg = (Chest *)malloc(sizeof *arg);
        HANDLE t = arg ? (*arg = first, CreateThread(NULL, 0, live_scan, arg, 0, NULL)) : NULL;
        if (t) CloseHandle(t);
        else free(arg), InterlockedExchange(&live_scanning, 0);
    }
    return -1;
}

static void ways_load(const char *dungeon) {
    char path[MAX_PATH + 32], line[160], name[96] = "";
    ways_n = 0;
    DWORD n = hos_game_path_a(path, MAX_PATH);
    while (n > 0 && path[n - 1] != '\\' && path[n - 1] != '/') n--;
    snprintf(path + n, sizeof path - n, "n64_map/dungeons.txt");
    AcquireSRWLockExclusive(&came_lock);
    chests_n = 0, live_base = 0;
    FILE *f = fopen(path, "r");
    int in = 0;
    while (f && fgets(line, sizeof line, f)) {
        Way w;
        Chest c;
        int level;
        unsigned long long id;
        if (sscanf(line, "D %95s", name) == 1) in = !strcmp(name, dungeon);
        else if (in && ways_n < WAYS_MOST && sscanf(line, "E %d %f %f %f", &w.room, &w.x, &w.y, &w.z) == 4) ways[ways_n++] = w;
        else if (in && chests_n < CHESTS_MOST && sscanf(line, "C %d %f %f %llu", &level, &c.x, &c.z, &id) == 4) c.id = id, chests[chests_n++] = c;
    }
    if (f) fclose(f);
    ReleaseSRWLockExclusive(&came_lock);
}

/* (host/hos_main.c, on the game's thread as Link updates) */
void hos_oot_map_tick(void) {
    char where[96];
    int ev = 0, ld = 0, child = 0;
    if (!hos_oot_discord_map(where, sizeof where) || !where[0] || !hos_oot_discord_state(&ev, &ld, &child) || ld) return;
    if (strcmp(where, ways_of)) {
        snprintf(ways_of, sizeof ways_of, "%s", where), ways_load(where);
        AcquireSRWLockExclusive(&came_lock), came_room = -1, ReleaseSRWLockExclusive(&came_lock);
    }
    if (!ways_n) return;
    const uint64_t a = oot_link_actor();
    float p[3], r[9];
    if (!a || !oot_game_rd(a + 0x31c, p, sizeof p) || !oot_game_rd(a + 0x328, r, sizeof r) || p[0] != p[0] || r[2] != r[2]) return;
    const float reach = came_room < 0 ? 6.0f : 1.5f;   /* (come into the dungeon: the way in nearest where he stands) */
    int best = -1;
    float best_d = reach * reach;
    for (int i = 0; i < ways_n; i++) {
        const float dx = ways[i].x - p[0], dz = ways[i].z - p[2], d = dx * dx + dz * dz;
        if (ways[i].room != came_room && fabsf(ways[i].y - p[1]) < 4.0f && d < best_d) best = i, best_d = d;
    }
    if (best < 0) return;
    AcquireSRWLockExclusive(&came_lock);
    came_room = ways[best].room, came[0] = ways[best].x, came[1] = ways[best].y, came[2] = ways[best].z, came[3] = r[2], came[4] = r[8];
    ReleaseSRWLockExclusive(&came_lock);
}

/* other players for the page, from whoever knows of any (host/netplay.c sets it); none without */
int (*hos_oot_map_others)(char *text, int capacity);

int hos_oot_map_query(int op, char *text, int capacity) {
    if (!text || capacity <= 0) return op == HOS_MAP_WHERE ? 0 : -1;
    switch (op) {
    case HOS_MAP_WHERE: {
        int ev = 0, ld = 0, child = 0;
        if (!hos_oot_discord_map(text, (size_t)capacity) || !text[0] || !hos_oot_discord_state(&ev, &ld, &child) || ld) return 0;
        return child ? 2 : 1;
    }
    case HOS_MAP_VISITED: return text[0] ? visited(text) : -1;
    case HOS_MAP_DUNGEON_ITEMS: return text[0] ? dungeon_items(text) : -1;
    case HOS_MAP_KEY: {   /* (a chest opened: its placement) */
        const uint64_t id = strtoull(text, NULL, 10);
        return id ? chest_opened(id) : -1;
    }
    case HOS_MAP_LINK: {   /* (where Link stands and the way he faces) */
        const uint64_t a = oot_link_actor();
        float p[3], r[9];
        if (!a || !oot_game_rd(a + 0x31c, p, sizeof p) || !oot_game_rd(a + 0x328, r, sizeof r)) return 0;
        if (p[0] != p[0] || p[1] != p[1] || p[2] != p[2] || r[2] != r[2] || r[8] != r[8]) return 0;
        snprintf(text, (size_t)capacity, "%.3f %.3f %.3f %.4f %.4f", p[0], p[1], p[2], r[2], r[8]);
        return 1;
    }
    case HOS_MAP_ENTRANCE: {
        AcquireSRWLockExclusive(&came_lock);
        const int known = came_room >= 0;
        if (known) snprintf(text, (size_t)capacity, "%.3f %.3f %.3f %.4f %.4f", came[0], came[1], came[2], came[3], came[4]);
        ReleaseSRWLockExclusive(&came_lock);
        return known;
    }
    case HOS_MAP_OTHERS: text[0] = 0; return hos_oot_map_others ? hos_oot_map_others(text, capacity) : 0;
    case HOS_MAP_POINTER: {
        int hos_mouse_pointer(MkwVkPointer *out);   /* (host/display.c, host/posix/display_sdl.c) */
        void hos_mouse_free_for(int64_t ns);
        MkwVkPointer p;
        hos_mouse_free_for(250000000LL);
        if (!hos_mouse_pointer(&p)) return 0;
        snprintf(text, (size_t)capacity, "%d %d %d %d", p.x, p.y, p.width, p.height);
        return 1;
    }
    default: return -1;
    }
}
