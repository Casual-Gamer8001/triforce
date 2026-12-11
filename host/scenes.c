/* (Triforce, 11-24) Lighter scenes for lower-end PCs: the Graphics page's Foliage and Rain rows (gpu/vk/vk_menu.cpp; kept in
   triforce_options.ini as foliage= and rain=, HOS_FOLIAGE and HOS_RAIN over them: scene_rules.h scene_row).

   The game keeps what each place grows and what each weather does in small settings files of its own. Setup's build makes
   lighter copies of them from the player's own files (nx2/scene_assets.py, into <game>/scenes: foliage-reduced/,
   foliage-off/ and rain-off/, each name in lower case), and this serves a copy in place of the game's file when a row asks
   for it (scene_rules.h scene_folder): the places' foliage settings and the foliage pack by the Foliage row, the weathers'
   pack by the Rain row. The rows are read once, at the first file the game opens: a change applies at the next start (the
   game reads the weathers as it starts, and a place's foliage as it goes there).

   A copy holds only what changed, so a file not in the folder is the game's own, served as it is. Without the folder (a game
   folder built before the rows came: Setup's next Update makes it) the game's files are served and the log says so once.
   A mod's file of the same name wins: mods.c asks here only when no mod has the file. */
#include "hos.h"
#include "hos_paths.h"
#include "scene_rules.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

int hos_ini_option(const char *key, int otherwise);   /* nn_applet.c */

static volatile LONG rows_state;   /* 0 not read, 1 being read, 2 read */
static int foliage_row, rain_row;
static char scenes_dir[MAX_PATH];   /* <game>/scenes/, "" without a game folder */

static int folder_there(const char *name) {
    char path[MAX_PATH];
    return (size_t)snprintf(path, sizeof path, "%s%s", scenes_dir, name) < sizeof path && GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES;
}

static void read_rows(void) {
    if (InterlockedCompareExchange(&rows_state, 1, 0) == 0) {
        foliage_row = scene_row(getenv("HOS_FOLIAGE"), hos_ini_option("foliage", 0), SCENE_FOLIAGE_OFF);
        rain_row = scene_row(getenv("HOS_RAIN"), hos_ini_option("rain", 0), SCENE_RAIN_OFF);
        char path[MAX_PATH];
        const DWORD len = hos_game_path_a(path, MAX_PATH);
        char *slash = len && len < MAX_PATH ? (strrchr(path, 92) ? strrchr(path, 92) : strrchr(path, 47)) : NULL;   /* (linux: '/') */
        if (slash) {
            slash[1] = 0;
            snprintf(scenes_dir, sizeof scenes_dir, "%sscenes/", path);
        }
        static const char *const foliage_names[] = {"Full", "Reduced", "Off"};
        const char *foliage_dir = foliage_row == SCENE_FOLIAGE_REDUCED ? "foliage-reduced" : foliage_row == SCENE_FOLIAGE_OFF ? "foliage-off" : NULL;
        const int foliage_missing = foliage_dir && !folder_there(foliage_dir), rain_missing = rain_row && !folder_there("rain-off");
        hos_log("scenes: Foliage %s, Rain %s%s", foliage_names[foliage_row], rain_row ? "Off" : "On",
                foliage_missing || rain_missing ? ": their files are not in the game folder yet (Setup's next Update makes them), "
                                                  "the game's own are served" : "");
        InterlockedExchange(&rows_state, 2);
    }
    while (rows_state == 1) Sleep(1);
}

/* mods.c: the file for a RomFS path the rows replace (key: lower case, '/'), 1 with one. Asked only when no mod has the
   file, and after the button prompts' own (prompts.c) */
int hos_scenes_romfs(const char *key, char *out, size_t cap) {
    read_rows();
    const char *folder = scene_folder(key, foliage_row, rain_row);
    if (!folder || !scenes_dir[0]) return 0;
    if ((size_t)snprintf(out, cap, "%s%s/%s", scenes_dir, folder, key) >= cap) return 0;
    if (GetFileAttributesA(out) == INVALID_FILE_ATTRIBUTES) return 0;   /* (unchanged by the row: the game's own) */
    static volatile LONG logged;
    if (InterlockedIncrement(&logged) <= 64) hos_log("scenes: %s from scenes/%s", key, folder);
    return 1;
}
