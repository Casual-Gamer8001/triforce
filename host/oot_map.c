/* (Triforce) the N64 menu's Map page's questions of the game (gpu/vk/vk_menu.cpp draw_n64_map, host->map_query): where Link
   is, the places visited (the game's IsVisitLocation.<place>), a dungeon's items (its DungeonInfo.<dungeon>) */
#include "hos.h"
#include "../gpu/vk/vk_api.h"
#include "../gpu/vk/oot_game_data.h"
#include <stdio.h>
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
/* a dungeon's items: bit 0 its Dungeon Map, 1 its Compass, 2 its Boss Key (held: the game's own, gone once used), bits 8 on its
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
    snprintf(key, sizeof key, "DungeonInfo.%s.SmallKeyNum", dungeon), oot_data_int(&m, key, &keys);
    return (map != 0) | (compass != 0) << 1 | (boss != 0) << 2 | (keys > 0 ? (keys > 255 ? 255 : keys) : 0) << 8;
}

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
    default: return -1;
    }
}
