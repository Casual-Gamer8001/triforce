/* (Triforce, 11-24) The Graphics page's Foliage and Rain rows (host/scenes.c): which of nx2/scene_assets.py's folders serves a
   RomFS file, by the rows' values. Apart from the host so that tests/test_scene_assets.py can compile and run it.
   key: the file's path under the RomFS, lower case, '/' (host/mods.c's keys). */
#pragma once
#include <string.h>

enum { SCENE_FOLIAGE_FULL = 0, SCENE_FOLIAGE_REDUCED = 1, SCENE_FOLIAGE_OFF = 2 };   /* foliage= (triforce_options.ini) */
enum { SCENE_RAIN_ON = 0, SCENE_RAIN_OFF = 1 };                                     /* rain= */

/* The folder under the game folder's scenes/ that has key's lighter copy, NULL when the game's own file is the one: the
   places' foliage settings (foliage/resfoliagescene/<place>.game__foliage__resfoliagescene.bgyml) and the pack that holds
   them too (pack/foliage.pack.zs) by the Foliage row, and at Off the falling leaves' effect actors too
   (pack/actor/eftloc_<...>.pack.zs: only the ones the folder has); the weathers' pack (pack/envpalette.pack.zs) by the Rain row */
static inline const char *scene_folder(const char *key, int foliage, int rain) {
    static const char *const foliage_dirs[] = {NULL, "foliage-reduced", "foliage-off"};
    static const char dir[] = "foliage/resfoliagescene/", ext[] = ".bgyml", actor[] = "pack/actor/eftloc_", pack[] = ".pack.zs";
    const size_t n = strlen(key);
    if (foliage >= SCENE_FOLIAGE_REDUCED && foliage <= SCENE_FOLIAGE_OFF) {
        if (!strcmp(key, "pack/foliage.pack.zs")) return foliage_dirs[foliage];
        if (n > sizeof dir - 1 + sizeof ext - 1 && !strncmp(key, dir, sizeof dir - 1) && !strchr(key + sizeof dir - 1, '/') &&
            !strcmp(key + n - (sizeof ext - 1), ext))
            return foliage_dirs[foliage];
        if (foliage == SCENE_FOLIAGE_OFF && n > sizeof actor - 1 + sizeof pack - 1 && !strncmp(key, actor, sizeof actor - 1) &&
            !strchr(key + sizeof actor - 1, '/') && !strcmp(key + n - (sizeof pack - 1), pack))
            return "foliage-off";
    }
    if (rain == SCENE_RAIN_OFF && !strcmp(key, "pack/envpalette.pack.zs")) return "rain-off";
    return NULL;
}

/* A row's value: its environment variable when it is set to digits alone (HOS_FOLIAGE, HOS_RAIN: as the file's line), else the
   options file's, each held to the row (0..hi; anything else is the row's first value, the game as it is) */
static inline int scene_row(const char *env, int file_value, int hi) {
    int v = file_value;
    if (env && *env) {
        int digits = 1, n = 0;
        for (const char *p = env; *p; p++) {
            if (*p < '0' || *p > '9' || n > 9) { digits = 0; break; }
            n = n * 10 + (*p - '0');
        }
        if (digits) v = n;
    }
    return v >= 0 && v <= hi ? v : 0;
}
