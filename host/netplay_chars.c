/* ((Triforce) NetPlay's characters) A puppet shown as the character its player plays (Linkle, ...), from that character's mod
   in this game's mods folder, on or off: a player who has the mod sees them as they are, one who has not sees Link.

   A character's puppet edition is made the first time a puppet asks for it (NetPlay alone, never at the start), in
   <game>/netplay_chars/<id>/: its model for each age, with every texture its mod carries in place of the game's renamed (the
   same length: "~" and the character's tag over the first two letters, so a puppet never takes our own Link's, nor a mod
   that is off its own), and those textures under their new names. A texture of its own name is served from its mod as it is
   (renamed, Linkle's iris was not drawn: her eyes showed the back of her head). Link himself is such a character while our own
   mods change his model or animations (Playable Linkle on: a plain Link puppet would be her): made from the game's files, the
   textures and animations our mods have in place of his under names of his own.

   The game keeps a model and its textures by name for the whole run, so each puppet slot has actors of its own
   (scripts/netplay/puppet_pack.py: NetPuppet_<Age>_<slot><gen>, gen a to c, rows in the actor tables), each bound to one
   character the first time it is made. Its pack is made here from NetPuppet_<Age>'s, its ModelInfo naming the slot's own
   model (NP<A|C><slot><gen>), which is the character's model under that name. Served through host/mods.c
   (hos_netplay_romfs), its size given room there too. Made again at each run's first ask: no stamp. */
#include "hos.h"
#include "hos_paths.h"
#include "netplay_proto.h"
#include "../gpu/vk/vk_api.h"   /* (HOS_OPT_NP_TINT_*) */
#include "../third_party/zstd/lib/zstd.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

extern const char *hos_romfs_dir;   /* (host/nn_fs.c) */
#define SLOTS (NP_MAX_PLAYERS + 1)   /* (as host/netplay_puppet.c) */
#define GEAR_VARIANTS 4   /* (scripts/netplay/puppet_pack.py GEAR_VARIANTS: the characters whose own gear one run shows) */
#define GENS 3

typedef struct { const char *id; char tag; const char *signature; } Character;
static const Character characters[] = {
    {"link", 'K', NULL},   /* (the game's own Link: made only while our mods change his files, LINK below) */
    {"linkle", 'L', "Model/Npc_Kokiri_WC_002.Player_Linkle_Child.bfres.zs"},   /* (Playable Linkle, ThatGuyOnCops: launcher Linkle.cs) */
};
#define LINK 0
#define NCHARS ((int)(sizeof characters / sizeof *characters))

/* ---- the aliases: a RomFS path (lower case, '/') to a host file (a mod's texture of its own name, under the mods' own when that
   mod is on: the same file) */
typedef struct { char key[160]; char host[MAX_PATH]; volatile LONG told; } Alias;
static Alias *aliases;
static int naliases, cap_aliases;
static SRWLOCK alias_lock = SRWLOCK_INIT;

static void key_of(const char *rel, char *out, size_t cap) {
    snprintf(out, cap, "%s", rel);
    for (char *p = out; *p; p++) *p = *p == 92 ? '/' : (char)(*p >= 'A' && *p <= 'Z' ? *p + 32 : *p);
}
static void alias(const char *rel, const char *host) {
    char key[160];
    key_of(rel, key, sizeof key);
    AcquireSRWLockExclusive(&alias_lock);
    int i = 0;
    while (i < naliases && strcmp(aliases[i].key, key)) i++;
    if (i == naliases) {
        if (naliases == cap_aliases) aliases = (Alias *)realloc(aliases, sizeof *aliases * (size_t)(cap_aliases = cap_aliases ? cap_aliases * 2 : 64));
        naliases++;
    }
    snprintf(aliases[i].key, sizeof aliases[i].key, "%s", key);
    snprintf(aliases[i].host, sizeof aliases[i].host, "%s", host);
    aliases[i].told = 0;
    ReleaseSRWLockExclusive(&alias_lock);
}
/* host/mods.c, any thread: the host file for a RomFS key (lower case, '/'), 0 none */
int hos_netplay_romfs(const char *key, char *out, size_t cap) {
    if (strncmp(key, "pack/actor/netpuppet_", 21) && strncmp(key, "pack/actor/netgear", 18) && strncmp(key, "model/np", 8) &&
        strncmp(key, "model/ng", 8) && strncmp(key, "tex/", 4) && strncmp(key, "animationevent/animation/np", 27)) return 0;
    int got = 0;
    AcquireSRWLockShared(&alias_lock);
    for (int i = 0; i < naliases && !got; i++)
        if (!strcmp(aliases[i].key, key)) {
            snprintf(out, cap, "%s", aliases[i].host), got = 1;
            if (!InterlockedExchange(&aliases[i].told, 1)) hos_log("netplay: %s <- %s", key, aliases[i].host);   /* (each once, as host/mods.c) */
        }
    ReleaseSRWLockShared(&alias_lock);
    return got;
}

/* ---- files */
static uint8_t *read_file(const char *path, size_t *n) {
    HANDLE h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return NULL;
    LARGE_INTEGER sz = {0};
    uint8_t *d = NULL;
    if (GetFileSizeEx(h, &sz) && sz.QuadPart > 0 && sz.QuadPart < (1LL << 30) && (d = (uint8_t *)malloc((size_t)sz.QuadPart))) {
        size_t done = 0;
        DWORD got = 0;
        while (done < (size_t)sz.QuadPart && ReadFile(h, d + done, (DWORD)((size_t)sz.QuadPart - done), &got, NULL) && got) done += got;
        if (done != (size_t)sz.QuadPart) free(d), d = NULL;
    }
    CloseHandle(h);
    *n = d ? (size_t)sz.QuadPart : 0;
    return d;
}
static int write_file(const char *path, const uint8_t *a, size_t an, const uint8_t *b, size_t bn) {
    char tmp[MAX_PATH];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    HANDLE h = CreateFileA(tmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    DWORD put = 0;
    int ok = 1;
    for (size_t o = 0; ok && o < an; o += put) ok = WriteFile(h, a + o, (DWORD)(an - o > (1u << 30) ? (1u << 30) : an - o), &put, NULL) && put;
    for (size_t o = 0; ok && o < bn; o += put) ok = WriteFile(h, b + o, (DWORD)(bn - o > (1u << 30) ? (1u << 30) : bn - o), &put, NULL) && put;
    CloseHandle(h);
    if (ok) ok = MoveFileExA(tmp, path, MOVEFILE_REPLACE_EXISTING) != 0;
    if (!ok) DeleteFileA(tmp);
    return ok;
}
/* a zstd frame of raw blocks holding d (the game's decoder takes a frame made without a dictionary: host/prompts.c) */
static uint64_t zs_size(const char *path) {   /* (a .zs file's unpacked size from its frame header, else its size; 0 none) */
    HANDLE h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    uint8_t b[18] = {0};
    DWORD got = 0;
    LARGE_INTEGER sz = {0};
    ReadFile(h, b, sizeof b, &got, NULL), GetFileSizeEx(h, &sz);
    CloseHandle(h);
    const unsigned long long n = got >= 6 ? ZSTD_getFrameContentSize(b, got) : ZSTD_CONTENTSIZE_ERROR;
    return n != ZSTD_CONTENTSIZE_ERROR && n != ZSTD_CONTENTSIZE_UNKNOWN ? n : (uint64_t)sz.QuadPart;
}
static int write_zs(const char *path, const uint8_t *d, size_t n) {
    const size_t blocks = n ? (n + (128u << 10) - 1) / (128u << 10) : 1;
    uint8_t *out = (uint8_t *)malloc(9 + blocks * 3 + n);
    if (!out) return 0;
    size_t o = 0;
    out[o++] = 0x28, out[o++] = 0xb5, out[o++] = 0x2f, out[o++] = 0xfd, out[o++] = 0xa0;   /* (single segment, 4-byte content size) */
    for (int k = 0; k < 4; k++) out[o++] = (uint8_t)(n >> (8 * k));
    size_t at = 0;
    do {
        const size_t part = n - at > (128u << 10) ? (128u << 10) : n - at;
        const uint32_t head = (uint32_t)(at + part >= n) | (uint32_t)(part << 3);
        out[o++] = (uint8_t)head, out[o++] = (uint8_t)(head >> 8), out[o++] = (uint8_t)(head >> 16);
        memcpy(out + o, d + at, part), o += part, at += part;
    } while (at < n);
    const int ok = write_file(path, out, o, NULL, 0);
    free(out);
    return ok;
}
static void make_dirs(const char *path) {   /* (every parent of a file's path) */
    char t[MAX_PATH];
    snprintf(t, sizeof t, "%s", path);
    for (char *p = t + 1; *p; p++)
        if (*p == 92 || *p == '/') { const char c = *p; *p = 0; CreateDirectoryA(t, NULL); *p = c; }
}
static int game_dir(char *out, size_t cap) {   /* (the folder the game is in, with its separator) */
    hos_game_path_a(out, (DWORD)cap);
    char *s = strrchr(out, 92), *f = strrchr(out, '/');
    if (f > s) s = f;
    if (!s) return 0;
    s[1] = 0;
    return 1;
}

/* ---- zstd, with the game's dictionaries (Pack/ZsDic.pack.zs) found by a frame's dictionary id */
static ZSTD_DDict *dicts[4];
static int ndicts;
static size_t sarc_find(const uint8_t *d, size_t n, const char *name, size_t *start);
static uint8_t *unzs(const uint8_t *src, size_t n, size_t *out_n) {
    const unsigned long long size = ZSTD_getFrameContentSize(src, n);
    if (size == ZSTD_CONTENTSIZE_UNKNOWN || size == ZSTD_CONTENTSIZE_ERROR || !size || size > (1ull << 30)) return NULL;
    const unsigned id = ZSTD_getDictID_fromFrame(src, n);
    const ZSTD_DDict *dd = NULL;
    for (int i = 0; i < ndicts && id; i++) if (ZSTD_getDictID_fromDDict(dicts[i]) == id) dd = dicts[i];
    if (id && !dd) return NULL;
    uint8_t *out = (uint8_t *)malloc((size_t)size);
    ZSTD_DCtx *dc = out ? ZSTD_createDCtx() : NULL;
    const size_t got = dc ? (dd ? ZSTD_decompress_usingDDict(dc, out, (size_t)size, src, n, dd) : ZSTD_decompressDCtx(dc, out, (size_t)size, src, n)) : 0;
    if (dc) ZSTD_freeDCtx(dc);
    if (!dc || ZSTD_isError(got) || got != size) { free(out); return NULL; }
    *out_n = (size_t)size;
    return out;
}
static uint8_t *read_zs(const char *path, size_t *n) {
    size_t pn = 0;
    uint8_t *p = read_file(path, &pn), *d = p ? unzs(p, pn, n) : NULL;
    free(p);
    return d;
}
static void load_dicts(void) {   /* (once, under a lock: two characters' bakes at once filled the table twice, past its end) */
    static SRWLOCK lock = SRWLOCK_INIT;
    static int done;
    if (!hos_romfs_dir) return;
    AcquireSRWLockExclusive(&lock);
    if (!done) {
        done = 1;
        char path[MAX_PATH];
        snprintf(path, sizeof path, "%s/Pack/ZsDic.pack.zs", hos_romfs_dir);
        size_t n = 0;
        uint8_t *pack = read_zs(path, &n);
        static const char *const names[] = {"zs.zsdic", "pack.zsdic", "bcett.byml.zsdic"};
        int got = 0;
        for (int i = 0; pack && i < 3; i++) {
            size_t s = 0, len = sarc_find(pack, n, names[i], &s);
            if (len && (dicts[got] = ZSTD_createDDict(pack + s, len))) got++;
        }
        free(pack);
        InterlockedExchange((volatile LONG *)&ndicts, got);
    }
    ReleaseSRWLockExclusive(&lock);
}

/* ---- SARC (little-endian, as the game's packs and scripts/netplay/sarc.py) */
typedef struct { char name[192]; const uint8_t *d; size_t n; uint8_t *own; } SFile;
static uint32_t u32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static uint32_t u16(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8; }
static void put32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v, p[1] = (uint8_t)(v >> 8), p[2] = (uint8_t)(v >> 16), p[3] = (uint8_t)(v >> 24); }
static void put16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v, p[1] = (uint8_t)(v >> 8); }
static int sarc_files(const uint8_t *d, size_t n, SFile *out, int cap) {
    if (n < 0x20 || memcmp(d, "SARC", 4) || d[6] != 0xff) return -1;
    const size_t hl = u16(d + 4), base = u32(d + 12);
    if (hl + 12 > n || memcmp(d + hl, "SFAT", 4)) return -1;
    const int count = (int)u16(d + hl + 6);
    const size_t nodes = hl + 12, names = nodes + 16 * (size_t)count + 8;
    if (count > cap || names > n) return -1;
    for (int i = 0; i < count; i++) {
        const uint8_t *nd = d + nodes + 16 * (size_t)i;
        const size_t at = names + 4 * (size_t)(u32(nd + 4) & 0xffffff), s = base + u32(nd + 8), e = base + u32(nd + 12);
        if (!(u32(nd + 4) & 0x01000000) || at >= n || s > e || e > n) return -1;
        const size_t len = strnlen((const char *)d + at, n - at);
        if (len >= sizeof out[i].name) return -1;
        memcpy(out[i].name, d + at, len), out[i].name[len] = 0;
        out[i].d = d + s, out[i].n = e - s, out[i].own = NULL;
    }
    return count;
}
static size_t sarc_find(const uint8_t *d, size_t n, const char *name, size_t *start) {
    static SFile f[64];   /* (load_dicts alone, once) */
    const int k = sarc_files(d, n, f, 64);
    for (int i = 0; i < k; i++) if (!strcmp(f[i].name, name)) { *start = (size_t)(f[i].d - d); return f[i].n; }
    return 0;
}
static uint32_t sarc_hash(const char *s) { uint32_t h = 0; for (; *s; s++) h = h * 0x65 + (uint8_t)*s; return h; }
static int by_hash(const void *a, const void *b) {
    const uint32_t x = sarc_hash(((const SFile *)a)->name), y = sarc_hash(((const SFile *)b)->name);
    return x < y ? -1 : x > y;
}
/* (a file's alignment in a pack: BYML on 8 bytes as the game's packs (scripts/netplay/sarc.py), anything else (a gear's AI, .ainb,
   on 16 in the game's) on 128: on 8 a gear's pack was refused, its actor never made) */
static size_t sarc_align(const char *name) {
    const size_t n = strlen(name);
    return n > 6 && !strcmp(name + n - 6, ".bgyml") ? 8 : 128;
}
static uint8_t *sarc_build(SFile *f, int count, size_t *out_n) {
    qsort(f, (size_t)count, sizeof *f, by_hash);
    size_t names = 0, data = 0;
    for (int i = 0; i < count; i++) names += (strlen(f[i].name) + 4) & ~(size_t)3, data += f[i].n + sarc_align(f[i].name);
    const size_t head = 0x14 + 0xc + 16 * (size_t)count + 8 + names, at = (head + 0x7f) & ~(size_t)0x7f;
    uint8_t *o = (uint8_t *)calloc(1, at + data + 8);
    if (!o) return NULL;
    memcpy(o, "SARC", 4), put16(o + 4, 0x14), put16(o + 6, 0xfeff), put32(o + 12, (uint32_t)at), put16(o + 16, 0x100);
    memcpy(o + 0x14, "SFAT", 4), put16(o + 0x18, 0xc), put16(o + 0x1a, (uint32_t)count), put32(o + 0x1c, 0x65);
    uint8_t *nodes = o + 0x20, *sfnt = nodes + 16 * (size_t)count;
    memcpy(sfnt, "SFNT", 4), put16(sfnt + 4, 8);
    size_t name_at = 0, data_at = 0;
    for (int i = 0; i < count; i++) {
        put32(nodes + 16 * i, sarc_hash(f[i].name)), put32(nodes + 16 * i + 4, 0x01000000 | (uint32_t)(name_at / 4));
        memcpy(sfnt + 8 + name_at, f[i].name, strlen(f[i].name)), name_at += (strlen(f[i].name) + 4) & ~(size_t)3;
        data_at = (data_at + sarc_align(f[i].name) - 1) & ~(sarc_align(f[i].name) - 1);
        put32(nodes + 16 * i + 8, (uint32_t)data_at), memcpy(o + at + data_at, f[i].d, f[i].n), data_at += f[i].n;
        put32(nodes + 16 * i + 12, (uint32_t)data_at);
    }
    put32(o + 8, (uint32_t)(at + data_at));
    *out_n = at + data_at;
    return o;
}

/* ---- BYML v7, little-endian: dictionaries, arrays, strings and 32-bit scalars kept as they are (an ActorParam, a ModelInfo, an
   AnimationParam) */
typedef struct BNode { int dict, arr; const char *s; int n; const char *keys[64]; struct BNode *vals[64]; uint8_t type; uint32_t raw; } BNode;
static const char *byml_str(const uint8_t *d, size_t n, size_t table, uint32_t i) {
    if (table + 4 > n || d[table] != 0xc2 || i >= u32(d + table) >> 8) return NULL;
    const size_t at = table + u32(d + table + 4 + 4 * (size_t)i);
    return at < n && memchr(d + at, 0, n - at) ? (const char *)d + at : NULL;
}
static void byml_free(BNode *b);
static BNode *byml_node(const uint8_t *d, size_t n, size_t keys, size_t strs, size_t at, int depth);
static BNode *byml_value(const uint8_t *d, size_t n, size_t keys, size_t strs, uint8_t type, uint32_t raw, int depth) {
    if (type == 0xa0) {
        BNode *v = (BNode *)calloc(1, sizeof *v);
        if (v && !(v->s = byml_str(d, n, strs, raw))) free(v), v = NULL;
        return v;
    }
    if (type >= 0xd0 && type <= 0xd3) {   /* (bool, int, float, uint: the value in the cell) */
        BNode *v = (BNode *)calloc(1, sizeof *v);
        if (v) v->type = type, v->raw = raw;
        return v;
    }
    return type == 0xc1 || type == 0xc0 ? byml_node(d, n, keys, strs, raw, depth + 1) : NULL;   /* (other kinds: not ours) */
}
static BNode *byml_node(const uint8_t *d, size_t n, size_t keys, size_t strs, size_t at, int depth) {
    if (depth > 6 || at + 4 > n || (d[at] != 0xc1 && d[at] != 0xc0)) return NULL;
    BNode *b = (BNode *)calloc(1, sizeof *b);
    if (!b) return NULL;
    b->dict = d[at] == 0xc1, b->arr = !b->dict;
    const int count = (int)(u32(d + at) >> 8);
    const size_t values = b->arr ? at + 4 + (((size_t)count + 3) & ~(size_t)3) : 0;
    if (count > 64 || (b->dict ? at + 4 + 8 * (size_t)count : values + 4 * (size_t)count) > n) { free(b); return NULL; }
    for (int i = 0; i < count; i++) {
        const uint8_t *e = b->dict ? d + at + 4 + 8 * (size_t)i : NULL;
        if (b->dict && !(b->keys[i] = byml_str(d, n, keys, u32(e) & 0xffffff))) { byml_free(b); return NULL; }
        BNode *v = b->dict ? byml_value(d, n, keys, strs, e[3], u32(e + 4), depth) : byml_value(d, n, keys, strs, d[at + 4 + i], u32(d + values + 4 * (size_t)i), depth);
        if (!v) { byml_free(b); return NULL; }
        b->vals[b->n++] = v;
    }
    return b;
}
static BNode *byml_read(const uint8_t *d, size_t n) {
    if (n < 16 || memcmp(d, "YB", 2)) return NULL;
    return byml_node(d, n, u32(d + 4), u32(d + 8), u32(d + 12), 0);
}
static void byml_free(BNode *b) {
    if (!b) return;
    for (int i = 0; i < b->n; i++) byml_free(b->vals[i]);
    free(b);
}
static BNode *byml_get(BNode *b, const char *key) {
    for (int i = 0; b && b->dict && i < b->n; i++) if (!strcmp(b->keys[i], key)) return b->vals[i];
    return NULL;
}
static int cmp_str(const void *a, const void *b) { return strcmp(*(const char *const *)a, *(const char *const *)b); }
static void collect(BNode *b, const char **keys, int *nk, const char **strs, int *ns) {
    if (b->type) return;
    if (!b->dict && !b->arr) {
        int k = 0;
        while (k < *ns && strcmp(strs[k], b->s)) k++;
        if (k == *ns && *ns < 256) strs[(*ns)++] = b->s;
        return;
    }
    for (int i = 0; i < b->n; i++) {
        if (b->dict) {
            int k = 0;
            while (k < *nk && strcmp(keys[k], b->keys[i])) k++;
            if (k == *nk && *nk < 256) keys[(*nk)++] = b->keys[i];
        }
        collect(b->vals[i], keys, nk, strs, ns);
    }
}
static size_t table_bytes(uint8_t *o, const char **s, int n) {
    size_t at = 4 + 4 * ((size_t)n + 1);
    if (o) put32(o, 0xc2 | (uint32_t)n << 8);
    for (int i = 0; i < n; i++) {
        if (o) put32(o + 4 + 4 * i, (uint32_t)at), memcpy(o + at, s[i], strlen(s[i]) + 1);
        at += strlen(s[i]) + 1;
    }
    if (o) put32(o + 4 + 4 * n, (uint32_t)at);
    return (at + 3) & ~(size_t)3;
}
static int index_of(const char **s, int n, const char *x) { for (int i = 0; i < n; i++) if (!strcmp(s[i], x)) return i; return 0; }
static uint8_t type_of(const BNode *v) { return v->type ? v->type : v->dict ? 0xc1 : v->arr ? 0xc0 : 0xa0; }
/* (a container at `at`, its children first, as scripts/netplay/byml.py writes; where it starts in *start) */
static size_t node_bytes(uint8_t *o, size_t at, BNode *b, const char **keys, int nk, const char **strs, int ns, size_t *start) {
    uint32_t raw[64];
    for (int i = 0; i < b->n; i++) {
        size_t child = 0;
        if (b->vals[i]->dict || b->vals[i]->arr) at = node_bytes(o, at, b->vals[i], keys, nk, strs, ns, &child), raw[i] = (uint32_t)child;
        else raw[i] = b->vals[i]->type ? b->vals[i]->raw : (uint32_t)index_of(strs, ns, b->vals[i]->s);
    }
    *start = at;
    if (b->arr) {
        if (o) {
            put32(o + at, 0xc0 | (uint32_t)b->n << 8);
            for (int i = 0; i < b->n; i++) o[at + 4 + i] = type_of(b->vals[i]);
        }
        const size_t values = at + 4 + (((size_t)b->n + 3) & ~(size_t)3);
        for (int i = 0; o && i < b->n; i++) put32(o + values + 4 * (size_t)i, raw[i]);
        return values + 4 * (size_t)b->n;
    }
    int order[64];
    for (int i = 0; i < b->n; i++) order[i] = i;
    for (int i = 1; i < b->n; i++)   /* (by the key's place in the sorted key table) */
        for (int j = i; j > 0 && index_of(keys, nk, b->keys[order[j]]) < index_of(keys, nk, b->keys[order[j - 1]]); j--) {
            const int t = order[j]; order[j] = order[j - 1], order[j - 1] = t;
        }
    if (o) put32(o + at, 0xc1 | (uint32_t)b->n << 8);
    for (int k = 0; o && k < b->n; k++) {
        const int i = order[k];
        put32(o + at + 4 + 8 * k, (uint32_t)index_of(keys, nk, b->keys[i]) | (uint32_t)type_of(b->vals[i]) << 24);
        put32(o + at + 8 + 8 * k, raw[i]);
    }
    return at + 4 + 8 * (size_t)b->n;
}
static uint8_t *byml_write(BNode *root, size_t *out_n) {
    const char *keys[256], *strs[256];
    int nk = 0, ns = 0;
    collect(root, keys, &nk, strs, &ns);
    qsort(keys, (size_t)nk, sizeof *keys, cmp_str), qsort(strs, (size_t)ns, sizeof *strs, cmp_str);
    const size_t kt = table_bytes(NULL, keys, nk), st = ns ? table_bytes(NULL, strs, ns) : 0;
    size_t end = 0, root_at = 0;
    for (int pass = 0; pass < 2; pass++) {   /* (the size first) */
        uint8_t *o = pass ? (uint8_t *)calloc(1, end) : NULL;
        if (pass && !o) return NULL;
        end = node_bytes(o, 0x10 + kt + st, root, keys, nk, strs, ns, &root_at);
        if (o) {
            memcpy(o, "YB", 2), put16(o + 2, 7), put32(o + 4, 0x10), put32(o + 8, ns ? (uint32_t)(0x10 + kt) : 0), put32(o + 12, (uint32_t)root_at);
            table_bytes(o + 0x10, keys, nk);
            if (ns) table_bytes(o + 0x10 + kt, strs, ns);
            *out_n = end;
            return o;
        }
    }
    return NULL;
}

/* ---- a character's puppet edition */
typedef struct { char fmdb[96], project[96]; char model[MAX_PATH]; } Edition;
typedef struct { char file[160]; char path[MAX_PATH]; } GearModel;   /* (a gear model the character has: Model/<file>, baked to path) */
#define GEAR_MODELS 64
/* (state: 0 not asked, 1 making, 2 ready, 3 none) */
#define DIFF_ANIMS 64
typedef struct { volatile LONG state; Edition age[2]; char mod[MAX_PATH]; GearModel gear[GEAR_MODELS]; int ngear; uint64_t need[2];
                 char diff[DIFF_ANIMS][96]; int ndiff; } Baked;
/* (diff: the animation projects whose file the mod has unlike Link's own: only those are loaded for its puppets, the others are
   Link's, already loaded, and shared) */
/* (need: by age, the bytes its puppet loads that our own Link has not: its body, textures, gear and animations, unpacked) */
static Baked baked[NCHARS];

static int find_mod(const char *dir, const char *sig, int depth, char *out, size_t cap) {
    char probe[MAX_PATH];
    snprintf(probe, sizeof probe, "%s/romfs/%s", dir, sig);
    if (depth > 0 && GetFileAttributesA(probe) != INVALID_FILE_ATTRIBUTES) { snprintf(out, cap, "%s", dir); return 1; }
    if (depth >= 4) return 0;
    char pat[MAX_PATH];
    snprintf(pat, sizeof pat, "%s/*", dir);
    WIN32_FIND_DATAA fd;
    HANDLE f = FindFirstFileA(pat, &fd);
    if (f == INVALID_HANDLE_VALUE) return 0;
    int got = 0;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || fd.cFileName[0] == '.') continue;
        char sub[MAX_PATH];
        snprintf(sub, sizeof sub, "%s/%s", dir, fd.cFileName);
        got = find_mod(sub, sig, depth + 1, out, cap);
    } while (!got && FindNextFileA(f, &fd));
    FindClose(f);
    return got;
}

/* (name's renamed form: "~", the tag, then name from its third letter) */
static void renamed(const char *name, char tag, char *out, size_t cap) { snprintf(out, cap, "~%c%s", tag, name + 2); }
/* every "<u16 length><name>\0" in d made new's (the same length): how many */
static int rename_in(uint8_t *d, size_t n, const char *name, const char *with) {
    const size_t len = strlen(name);
    uint8_t pat[260];
    if (len + 3 > sizeof pat) return 0;
    put16(pat, (uint32_t)len), memcpy(pat + 2, name, len), pat[len + 2] = 0;
    int k = 0;
    for (size_t i = 0; i + len + 3 <= n; i++)
        if (d[i] == pat[0] && !memcmp(d + i, pat, len + 3)) memcpy(d + i + 2, with, len), k++, i += len + 2;
    return k;
}

/* (the model a pack's ActorParam names: Actor/Player_<Age>'s ModelInfoRef, its FmdbName and ModelProjectName) */
static int pack_model(const uint8_t *pack, size_t n, const char *age, char *fmdb, char *project, size_t cap) {
    SFile *f = (SFile *)malloc(sizeof *f * 8192);
    const int k = f ? sarc_files(pack, n, f, 8192) : -1;
    char want[160];
    snprintf(want, sizeof want, "Actor/Player_%s.engine__actor__ActorParam.bgyml", age);
    const char *ref = NULL;
    BNode *ap = NULL, *mi = NULL;
    for (int i = 0; i < k && !ref; i++)
        if (!strcmp(f[i].name, want) && (ap = byml_read(f[i].d, f[i].n))) {
            BNode *r = byml_get(byml_get(ap, "Components"), "ModelInfoRef");
            ref = r && r->s ? r->s : NULL;
        }
    int ok = 0;
    if (ref) {
        char path[192];
        snprintf(path, sizeof path, "%s", ref[0] == '?' ? ref + 1 : ref);
        if (!strncmp(path, "Work/", 5)) memmove(path, path + 5, strlen(path + 5) + 1);
        const size_t pl = strlen(path);
        if (pl > 5 && !strcmp(path + pl - 5, ".gyml")) snprintf(path + pl - 5, sizeof path - (pl - 5), ".bgyml");
        for (int i = 0; i < k && !ok; i++)
            if (!strcmp(f[i].name, path) && (mi = byml_read(f[i].d, f[i].n))) {
                BNode *fm = byml_get(mi, "FmdbName"), *pr = byml_get(mi, "ModelProjectName");
                if (fm && pr && fm->s && pr->s) snprintf(fmdb, cap, "%s", fm->s), snprintf(project, cap, "%s", pr->s), ok = 1;
            }
    }
    byml_free(ap), byml_free(mi);
    free(f);
    return ok;
}

/* (the models being made, and the texture names they share) */
/* ---- colours: a character's part texture is marked for the renderer (gpu/vk/np_tint.h) in its last level's first block ('NP' 'TI'
   <id>: an ASTC void-extent block, a BC1/BC3 colour block, a BC7 block of the reserved mode); the renderer dyes each puppet's copy
   by the tint the host named for its slot and that id (HOS_OPT_NP_TINT_*) */
static int tint_mark(uint8_t *bntx, size_t n, const char *name, unsigned id) {
    uint8_t *brti = NULL;
    for (size_t i = 0; !brti && i + 4 <= n && i < 0x10000; i++) if (!memcmp(bntx + i, "BRTI", 4)) brti = bntx + i;   /* (no memmem on Windows) */
    if (!brti || (size_t)(brti - bntx) + 0x78 > n) return 0;
    const uint32_t kind = u32(brti + 0x1c) >> 8, levels = u16(brti + 0x16);
    const uint64_t table = (uint64_t)u32(brti + 0x70) | (uint64_t)u32(brti + 0x74) << 32;
    const int astc = kind >= 0x2d && kind <= 0x3a, bc = kind == 0x1a ? 1 : kind == 0x1c ? 3 : kind == 0x20 ? 7 : 0;
    if ((!astc && !bc) || !levels || table + 8ull * levels > n) return 0;   /* (ASTC, BC1, BC3 and BC7: the renderer decodes those) */
    const uint8_t *e = bntx + table + 8ull * (levels - 1);
    const uint64_t last = (uint64_t)u32(e) | (uint64_t)u32(e + 4) << 32;
    if (last + 16 > n) return 0;
    if (astc) {
        const uint8_t mark[16] = {0xfc, 0xfd, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x4e, 0x50, 0x49, 0x54, (uint8_t)id, (uint8_t)(id >> 8), 0xff, 0xff};
        memcpy(bntx + last, mark, 16);
    } else if (bc == 7) {   /* (a BC7 block of its reserved mode (a first byte of 0: no texture's), then 'NPTI', the id and A5 5A) */
        const uint8_t mark[16] = {0, 0x4e, 0x50, 0x54, 0x49, (uint8_t)id, (uint8_t)(id >> 8), 0xa5, 0x5a, 0, 0, 0, 0, 0, 0, 0};
        memcpy(bntx + last, mark, 16);
    } else {   /* (a BC1 block, or BC3's colour half: colours 'NP' > 'TI', then the id and A5 5A as its indices) */
        const uint8_t mark[8] = {0x50, 0x4e, 0x54, 0x49, (uint8_t)id, (uint8_t)(id >> 8), 0xa5, 0x5a};
        memcpy(bntx + last + (bc == 3 ? 8 : 0), mark, 8);
    }
    hos_log("netplay: %s marked for tint %u (its last level at %#llx)", name, id, (unsigned long long)last);
    return 1;
}
void rx_option_set(int id, int value);   /* (host/rx_backend.c: the renderer's options) */
#define NP_TINT_BYTES 512   /* (gpu/vk/np_tint.h kBytes) */
/* (a tint to the renderer: u8 its parts, then each part's colour (r, g, b), its band (u16 hues x 10, u8 saturation and the values'
   least and most x 250) and u8 its areas, each four u16 x 10000: gpu/vk/np_tint.h option) */
static void tint_say(unsigned id, const uint8_t *say, int n, int parts) {
    for (int i = 0; i < n; i++) rx_option_set(HOS_OPT_NP_TINT_BYTE, say[i]);
    rx_option_set(HOS_OPT_NP_TINT_SAID, (int)id);
    hos_log("netplay: tint %u: %d part(s), the first #%02x%02x%02x", id, parts, say[1], say[2], say[3]);
}

typedef struct { uint8_t *d; size_t n; } Loaded;
typedef struct { int c; const char *mod, *out_dir; Loaded *models; int nmodels, textures, unique; } TexWalk;
static void take_texture(TexWalk *w, const char *file) {   /* (file: <name>.bntx.zs in the mod's Tex) */
    char name[200], with[200];
    const size_t len = strlen(file);
    if (len <= 8 || len - 8 >= sizeof name) return;
    memcpy(name, file, len - 8), name[len - 8] = 0;
    if (strlen(name) < 4) return;
    char src[MAX_PATH], dst[MAX_PATH], rel[260], game[MAX_PATH];
    snprintf(src, sizeof src, "%s/romfs/Tex/%s", w->mod, file);
    snprintf(game, sizeof game, "%s/Tex/%s", hos_romfs_dir, file);
    if (GetFileAttributesA(game) == INVALID_FILE_ATTRIBUTES) {   /* (its own name, not the game's: served as it is) */
        if (w->c == LINK) return;   /* (a mod's own texture: not Link's) */
        snprintf(rel, sizeof rel, "Tex/%s", file);
        alias(rel, src), w->unique++;
        return;
    }
    renamed(name, characters[w->c].tag, with, sizeof with);
    int used = 0;
    for (int i = 0; i < w->nmodels; i++) used += rename_in(w->models[i].d, w->models[i].n, name, with);
    if (!used) return;
    snprintf(rel, sizeof rel, "Tex/%s.bntx.zs", with);
    snprintf(dst, sizeof dst, "%s/%s", w->out_dir, rel);
    size_t tn = 0;
    uint8_t *tex = read_zs(src, &tn);
    if (!tex) return;
    rename_in(tex, tn, name, with);
    make_dirs(dst);
    if (write_zs(dst, tex, tn)) alias(rel, dst), w->textures++;
    free(tex);
}
void hos_mods_each(const char *prefix, void (*fn)(void *arg, const char *key, const char *host), void *arg);   /* host/mods.c */
int hos_mods_from_mod(const char *key);   /* host/mods.c */
static const char *base_name(const char *host) {
    const char *s = strrchr(host, 92), *f = strrchr(host, '/');
    if (f > s) s = f;
    return s ? s + 1 : host;
}
static void link_texture(void *arg, const char *key, const char *host) {   /* (a texture our mods have: the game's, under Link's name) */
    if (!hos_mods_from_mod(key)) return;   /* (Triforce's own folders' files are Link's) */
    const char *file = base_name(host);
    const size_t len = strlen(file);
    if (len > 8 && !strcmp(file + len - 8, ".bntx.zs")) take_texture((TexWalk *)arg, file);
}
/* (a gear model's file: Weapon_, Armor_ or Item_, a model, not its animations or skeleton) */
static int gear_model(const char *file) {
    const size_t n = strlen(file);
    return (!_strnicmp(file, "Weapon_", 7) || !_strnicmp(file, "Armor_", 6) || !_strnicmp(file, "Item_", 5)) && n > 9 &&
           !_stricmp(file + n - 9, ".bfres.zs") && !strstr(file, ".anim.") && !strstr(file, ".Skeleton.");
}
static void link_gear(void *arg, const char *key, const char *host) {   /* (a gear model our mods have in place of the game's) */
    Baked *b = (Baked *)arg;
    const char *file = base_name(host);
    if (b->ngear < GEAR_MODELS && hos_mods_from_mod(key) && gear_model(file)) snprintf(b->gear[b->ngear++].file, sizeof b->gear[0].file, "%s", file);
}
static int link_source(const char *rel, char *out, size_t cap);

/* (an age's body model: its mod's Player_<Age> pack's ModelInfo, else Link's names) */
static uint8_t *body_model(int c, const char *mod, int child, Edition *ed, size_t *n) {
    const char *age = child ? "Child" : "Adult";
    char path[MAX_PATH];
    snprintf(ed->project, sizeof ed->project, "Player_%s", age), snprintf(ed->fmdb, sizeof ed->fmdb, "Player_%s", age);
    snprintf(path, sizeof path, "%s/romfs/Pack/Actor/Player_%s.pack.zs", mod, age);
    uint8_t *pack = c == LINK ? NULL : read_zs(path, n);
    if (pack && !pack_model(pack, *n, age, ed->fmdb, ed->project, sizeof ed->fmdb)) hos_log("netplay: %s: its Player_%s pack names no model: Link's", characters[c].id, age);
    free(pack);
    char rel[260];
    snprintf(rel, sizeof rel, "Model/%s.%s.bfres.zs", ed->project, ed->fmdb);
    snprintf(path, sizeof path, "%s/romfs/%s", mod, rel);
    if (c == LINK ? !link_source(rel, path, sizeof path) : GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES)
        snprintf(path, sizeof path, "%s/%s", hos_romfs_dir, rel);
    uint8_t *model = read_zs(path, n);
    if (!model) hos_log("netplay: %s: no %s model (%s)", characters[c].id, age, path);
    return model;
}

static int gear_pack(const char *mod, const char *row, uint8_t **pack, size_t *pn, SFile **files, int *nf, char *mi_path, size_t mcap,
                     char *project, char *fmdb, size_t cap);
/* (1: the character's animations are the ones the game has loaded already, its mod on as our own character: its puppets use them
   by their own names, none loaded twice. Linkle's adult ones are 267 MB, each file the game's with her face's tracks changed
   throughout) */
const char *hos_netplay_char_local(void);
int hos_netplay_skel_on(void);   /* (host/netplay_skel.c: posed by the skeleton, a puppet's animations are ours, whatever its character) */
static int anims_shared(int c) { return hos_netplay_skel_on() || (c != LINK && !strcmp(hos_netplay_char_local(), characters[c].id)); }
static int anim_differs(int c, const char *project) {   /* (its file not Link's own: its puppets load it) */
    for (int i = 0; i < baked[c].ndiff; i++) if (!_stricmp(baked[c].diff[i], project)) return 1;
    return 0;
}
static int link_source(const char *rel, char *out, size_t cap);
/* (in the bake: the mod's animation files of Link's projects (Player_*: a cut scene's are not a puppet's, and Linkle's mod has
   dozens: they filled the list first) unlike Link's own (as Triforce serves them, add_anims' or the game's), by unpacked
   bytes; for Link, those our mods have in place of his) */
static void diff_anims(int c, Baked *b) {
    char pat[MAX_PATH];
    snprintf(pat, sizeof pat, "%s/romfs/Model/Player_*.anim.bfres.zs", b->mod);   /* (a puppet's: Link's projects, not the cut scenes') */
    WIN32_FIND_DATAA fd;
    HANDLE f = FindFirstFileA(pat, &fd);
    b->ndiff = 0;
    if (f == INVALID_HANDLE_VALUE) return;
    int same = 0;
    do {
        const size_t len = strlen(fd.cFileName);
        if (len <= 14 || len - 14 >= sizeof b->diff[0] || b->ndiff == DIFF_ANIMS) continue;
        char rel[260], key[260], mine[MAX_PATH], link[MAX_PATH];
        snprintf(rel, sizeof rel, "Model/%s", fd.cFileName);
        if (c == LINK) {
            key_of(rel, key, sizeof key);
            if (!hos_mods_from_mod(key)) continue;
            char hos_mods_host[MAX_PATH];
            int hos_mods_romfs(const char *rel, char *out, size_t cap);
            if (!hos_mods_romfs(rel, hos_mods_host, sizeof hos_mods_host)) continue;
            snprintf(mine, sizeof mine, "%s", hos_mods_host);
        } else snprintf(mine, sizeof mine, "%s/romfs/%s", b->mod, rel);
        if (!link_source(rel, link, sizeof link)) {   /* (an animation of its own: not Link's, its own name) */
            continue;
        }
        size_t an = 0, bn = 0;
        uint8_t *a = read_zs(mine, &an), *l = a ? read_zs(link, &bn) : NULL;
        const int differs = !a || !l || an != bn || memcmp(a, l, an);
        free(a), free(l);
        if (differs) memcpy(b->diff[b->ndiff], fd.cFileName, len - 14), b->diff[b->ndiff][len - 14] = 0, b->ndiff++;
        else same++;
    } while (FindNextFileA(f, &fd));
    FindClose(f);
    hos_log("netplay: %s's animations: %d unlike Link's (loaded for its puppets), %d the same (shared)", characters[c].id, b->ndiff, same);
}
/* (the character's edition: its body for each age and its gear, the textures they name renamed together) */
static int bake_char(int c, Baked *b, const char *out_dir) {
    const char *mod = b->mod;
    Loaded m[2 + GEAR_MODELS] = {{0}};
    int ok = (m[0].d = body_model(c, mod, 0, &b->age[0], &m[0].n)) && (m[1].d = body_model(c, mod, 1, &b->age[1], &m[1].n));
    b->ngear = 0;
    if (ok) diff_anims(c, b);
    if (ok && c == LINK) hos_mods_each("model/", link_gear, b);
    else if (ok) {
        char pat[MAX_PATH];
        snprintf(pat, sizeof pat, "%s/romfs/Model/*.bfres.zs", mod);
        WIN32_FIND_DATAA fd;
        HANDLE f = FindFirstFileA(pat, &fd);
        if (f != INVALID_HANDLE_VALUE) {
            do if (b->ngear < GEAR_MODELS && gear_model(fd.cFileName)) snprintf(b->gear[b->ngear++].file, sizeof b->gear[0].file, "%s", fd.cFileName);
            while (FindNextFileA(f, &fd));
            FindClose(f);
        }
    }
    if (ok && c != LINK) {   /* (and the models the mod's own gear packs name: Linkle's Zora Tunic, Npc_Hylia_WU_Zelda_Adult.Player_Zelda_Adult_Zora) */
        char pat[MAX_PATH];
        snprintf(pat, sizeof pat, "%s/romfs/Pack/Actor/*.pack.zs", mod);
        WIN32_FIND_DATAA fd;
        HANDLE f = FindFirstFileA(pat, &fd);
        if (f != INVALID_HANDLE_VALUE) {
            do {
                char row[160];
                const size_t len = strlen(fd.cFileName);
                if (len <= 8 || len - 8 >= sizeof row || (_strnicmp(fd.cFileName, "Weapon_", 7) && _strnicmp(fd.cFileName, "Armor_", 6))) continue;
                memcpy(row, fd.cFileName, len - 8), row[len - 8] = 0;
                uint8_t *pack = NULL;
                size_t pn = 0;
                SFile *files = NULL;
                int nf = 0;
                char mi_path[200], project[96], fmdb[96], file[200], path[MAX_PATH];
                if (gear_pack(mod, row, &pack, &pn, &files, &nf, mi_path, sizeof mi_path, project, fmdb, sizeof fmdb)) {
                    snprintf(file, sizeof file, "%s.%s.bfres.zs", project, fmdb);
                    snprintf(path, sizeof path, "%s/romfs/Model/%s", mod, file);
                    int have = 0;
                    for (int i = 0; i < b->ngear; i++) have |= !_stricmp(b->gear[i].file, file);
                    if (!have && b->ngear < GEAR_MODELS && GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES)
                        snprintf(b->gear[b->ngear++].file, sizeof b->gear[0].file, "%s", file);
                }
                free(files), free(pack);
            } while (FindNextFileA(f, &fd));
            FindClose(f);
        }
    }
    int ng = 0;
    for (int i = 0; ok && i < b->ngear; i++) {
        char rel[260], path[MAX_PATH];
        snprintf(rel, sizeof rel, "Model/%s", b->gear[i].file);
        if (c == LINK) link_source(rel, path, sizeof path);
        else snprintf(path, sizeof path, "%s/romfs/%s", mod, rel);
        if ((m[2 + ng].d = read_zs(path, &m[2 + ng].n))) b->gear[ng] = b->gear[i], ng++;
    }
    b->ngear = ng;
    if (ok) {
        TexWalk w = {c, mod, out_dir, m, 2 + ng, 0, 0};
        if (c == LINK) hos_mods_each("tex/", link_texture, &w);
        else {
            char pat[MAX_PATH];
            snprintf(pat, sizeof pat, "%s/romfs/Tex/*.bntx.zs", mod);
            WIN32_FIND_DATAA fd;
            HANDLE f = FindFirstFileA(pat, &fd);
            if (f != INVALID_HANDLE_VALUE) {
                do take_texture(&w, fd.cFileName);
                while (FindNextFileA(f, &fd));
                FindClose(f);
            }
        }
        for (int a = 0; ok && a < 2; a++) {
            snprintf(b->age[a].model, sizeof b->age[a].model, "%s/Model_%s.bfres.zs", out_dir, a ? "Child" : "Adult");
            make_dirs(b->age[a].model);
            ok = write_zs(b->age[a].model, m[a].d, m[a].n);
        }
        for (int i = 0; ok && i < ng; i++) {
            snprintf(b->gear[i].path, sizeof b->gear[i].path, "%s/Gear/%s", out_dir, b->gear[i].file);
            make_dirs(b->gear[i].path);
            ok = write_zs(b->gear[i].path, m[2 + i].d, m[2 + i].n);
        }
        /* (what its puppet loads that our Link has not, by age: the body, every texture and gear model, the animations its mod has) */
        uint64_t shared = 0;
        for (int i = 0; i < ng; i++) shared += m[2 + i].n;
        for (int i = 0; i < naliases; i++)
            if (!strncmp(aliases[i].key, "tex/", 4)) shared += zs_size(aliases[i].host);
        for (int a = 0; a < 2; a++) {
            b->need[a] = shared + m[a].n;
            if (anims_shared(c)) continue;   /* (its animations ours: none loaded for it) */
            char pat[MAX_PATH];
            snprintf(pat, sizeof pat, "%s/romfs/Model/Player_%s*.anim.bfres.zs", mod, a ? "Child" : "Adult");
            WIN32_FIND_DATAA fd;
            HANDLE f = FindFirstFileA(pat, &fd);
            if (f != INVALID_HANDLE_VALUE) {
                do {
                    char rel[260], path[MAX_PATH], key[260];
                    snprintf(rel, sizeof rel, "Model/%s", fd.cFileName);
                    key_of(rel, key, sizeof key);
                    if (c == LINK && !hos_mods_from_mod(key)) continue;   /* (Link's own: loaded already) */
                    if (strlen(fd.cFileName) > 14) {   /* (the same as Link's: shared) */
                        char project[96];
                        snprintf(project, sizeof project, "%.*s", (int)(strlen(fd.cFileName) - 14), fd.cFileName);
                        if (!anim_differs(c, project)) continue;
                    }
                    snprintf(path, sizeof path, "%s/romfs/%s", mod, rel);
                    b->need[a] += zs_size(path);
                } while (FindNextFileA(f, &fd));
                FindClose(f);
            }
        }
        hos_log("netplay: %s's puppet: models %s.%s and %s.%s, %d gear models, %d of the game's textures renamed, %d of its own%s",
                characters[c].id, b->age[0].project, b->age[0].fmdb, b->age[1].project, b->age[1].fmdb, ng, w.textures, w.unique,
                ok ? "" : " (not written)");
        hos_log("netplay: %s's puppet loads %llu MB as an adult, %llu MB as a child, beside our own", characters[c].id,
                (unsigned long long)(b->need[0] >> 20), (unsigned long long)(b->need[1] >> 20));
    }
    for (int i = 0; i < 2 + GEAR_MODELS; i++) free(m[i].d);
    return ok;
}

static DWORD WINAPI bake_main(void *p) {
    const int c = (int)(intptr_t)p;
    Baked *b = &baked[c];
    load_dicts();
    char dir[MAX_PATH], mods_dir[MAX_PATH], out_dir[MAX_PATH];
    int ok = game_dir(dir, sizeof dir);
    if (ok) {
        snprintf(mods_dir, sizeof mods_dir, "%smods", dir);
        if (c == LINK) {   /* (the game's own files: the folder above its romfs) */
            snprintf(b->mod, sizeof b->mod, "%s", hos_romfs_dir ? hos_romfs_dir : "");
            char *s = strrchr(b->mod, 92), *f = strrchr(b->mod, '/');
            if (f > s) s = f;
            ok = s && !_stricmp(s + 1, "romfs");
            if (ok) *s = 0;
            else hos_log("netplay: the game's RomFS folder (%s) is not named romfs: Link's puppets as our mods make him", b->mod);
        } else {
            ok = find_mod(mods_dir, characters[c].signature, 0, b->mod, sizeof b->mod);
            if (!ok) hos_log("netplay: %s: its mod is not in %s: such players are shown as Link", characters[c].id, mods_dir);
        }
    }
    if (ok) {
        snprintf(out_dir, sizeof out_dir, "%snetplay_chars/%s", dir, characters[c].id);
        ok = bake_char(c, b, out_dir);
    }
    InterlockedExchange(&b->state, ok ? 2 : 3);
    return 0;
}

/* ---- the slots */
static int bound[2][SLOTS][GENS];   /* (the character + 1 each slot actor shows this run, 0 none yet) */
static SFile tmpl_files[2][128];
static uint8_t *tmpl[2];
static int tmpl_n[2] = {-1, -1};

/* (a component's reference as its pack names the file: '?X' and 'Work/X.gyml' are X.bgyml) */
static void ref_path(const char *ref, char *out, size_t cap) {
    snprintf(out, cap, "%s", ref[0] == '?' ? ref + 1 : ref);
    if (!strncmp(out, "Work/", 5)) memmove(out, out + 5, strlen(out + 5) + 1);
    const size_t pl = strlen(out);
    if (pl > 5 && !strcmp(out + pl - 5, ".gyml")) snprintf(out + pl - 5, cap - (pl - 5), ".bgyml");
}
/* (the character's own dir/<name><ext>: in its mod; for Link, one our mods have in place of the game's) */
static int char_has(int c, const char *mod, const char *dir, const char *name, const char *ext) {
    char rel[260], key[260];
    snprintf(rel, sizeof rel, "%s/romfs/%s%s%s", mod, dir, name, ext);
    if (c != LINK) return GetFileAttributesA(rel) != INVALID_FILE_ATTRIBUTES;
    int hos_mods_from_mod(const char *key);
    snprintf(rel, sizeof rel, "%s%s%s", dir, name, ext);
    key_of(rel, key, sizeof key);
    return hos_mods_from_mod(key);
}
/* (Link's own rel as Triforce serves it without mods: add_anims' (its added clips), else the game's) */
static int link_source(const char *rel, char *out, size_t cap) {
    char dir[MAX_PATH];
    if (game_dir(dir, sizeof dir)) {
        snprintf(out, cap, "%sadd_anims/romfs/%s", dir, rel);
        if (GetFileAttributesA(out) != INVALID_FILE_ATTRIBUTES) return 1;
    }
    snprintf(out, cap, "%s/%s", hos_romfs_dir, rel);
    return GetFileAttributesA(out) != INVALID_FILE_ATTRIBUTES;
}
/* (rel in the mod's romfs, else the game's: the host path, 0 neither; Link's: link_source) */
static int mod_or_game(const char *mod, const char *rel, char *out, size_t cap) {
    if (mod && hos_romfs_dir && !strncmp(hos_romfs_dir, mod, strlen(mod)) && !strcmp(hos_romfs_dir + strlen(mod), "/romfs")) return link_source(rel, out, cap);
    snprintf(out, cap, "%s/romfs/%s", mod, rel);
    if (GetFileAttributesA(out) != INVALID_FILE_ATTRIBUTES) return 1;
    snprintf(out, cap, "%s/%s", hos_romfs_dir, rel);
    return GetFileAttributesA(out) != INVALID_FILE_ATTRIBUTES;
}

/* the slot actor's pack: NetPuppet_<Age>'s, its ModelInfo naming the slot's model and (a character) its AnimationParam naming
   the character's own animations where its mod has them: NP<tag>_<project>, its clips, skeleton and events from the mod (the
   game's where the mod has none). Linkle's eyes are drawn by her animations: Link's left holes, and on Link hers pushed his
   eyes out */
static int make_pack(int child, const char *actor, const char *project, const char *fmdb, int c, const char *mod) {
    const char *age = child ? "Child" : "Adult";
    if (tmpl_n[child] < 0) {
        char rel[96];
        snprintf(rel, sizeof rel, "Pack/Actor/NetPuppet_%s.pack.zs", age);
        uint64_t pn = 0;
        uint8_t *hos_fs_rom_file(const char *rel, uint64_t most, uint64_t *size);
        uint8_t *p = hos_fs_rom_file(rel, 64u << 20, &pn);
        size_t n = 0;
        tmpl[child] = p ? unzs(p, (size_t)pn, &n) : NULL;
        free(p);
        tmpl_n[child] = tmpl[child] ? sarc_files(tmpl[child], n, tmpl_files[child], 120) : -1;
        if (tmpl_n[child] < 0) { hos_log("netplay: NetPuppet_%s's pack could not be read", age); tmpl_n[child] = -2; return 0; }
    }
    if (tmpl_n[child] < 0) return 0;
    SFile f[130];
    int k = 0;
    char ap_old[128], ap_new[160], mi_new[160], mi_ref[200];
    snprintf(ap_old, sizeof ap_old, "Actor/NetPuppet_%s.engine__actor__ActorParam.bgyml", age);
    snprintf(ap_new, sizeof ap_new, "Actor/%s.engine__actor__ActorParam.bgyml", actor);
    snprintf(mi_new, sizeof mi_new, "Component/ModelInfo/%s.engine__component__ModelInfo.bgyml", actor);
    snprintf(mi_ref, sizeof mi_ref, "?%s", mi_new);
    BNode *ap = NULL;
    for (int i = 0; i < tmpl_n[child]; i++) {
        if (!strcmp(tmpl_files[child][i].name, ap_old)) ap = byml_read(tmpl_files[child][i].d, tmpl_files[child][i].n);
        else if (strncmp(tmpl_files[child][i].name, "Component/ModelInfo/", 20)) f[k++] = tmpl_files[child][i];
    }
    BNode *r = byml_get(byml_get(ap, "Components"), "ModelInfoRef");
    if (!r || !r->s) { byml_free(ap); hos_log("netplay: NetPuppet_%s's ActorParam has no ModelInfoRef", age); return 0; }
    r->s = mi_ref;
    /* (the animations) */
    BNode *ar = byml_get(byml_get(ap, "Components"), "AnimationRef"), *anim = NULL;
    char an_old[192] = "", an_new[160], an_ref[200], names[64][112];
    int renamed_n = 0;
    if (mod && ar && ar->s) {
        ref_path(ar->s, an_old, sizeof an_old);
        for (int i = 0; i < tmpl_n[child] && !anim; i++)
            if (!strcmp(tmpl_files[child][i].name, an_old)) anim = byml_read(tmpl_files[child][i].d, tmpl_files[child][i].n);
        BNode *list = byml_get(anim, "AnimationResources");
        for (int i = 0; list && list->arr && i < list->n && i < 64; i++) {
            BNode *pn_ = byml_get(list->vals[i], "ModelProjectName");
            char rel[260], host[MAX_PATH];
            if (!pn_ || !pn_->s) continue;
            if (!char_has(c, mod, "Model/", pn_->s, ".anim.bfres.zs")) continue;   /* (not the mod's: Link's own) */
            if (anims_shared(c) || !anim_differs(c, pn_->s)) continue;   /* (ours already, or Link's own: shared) */
            snprintf(names[i], sizeof names[i], "NP%c_%s", characters[c].tag, pn_->s);
            char src0[200];
            snprintf(src0, sizeof src0, "Model/%s.anim.bfres.zs", pn_->s);
            if (!mod_or_game(mod, src0, host, sizeof host)) continue;
            snprintf(rel, sizeof rel, "Model/%s.anim.bfres.zs", names[i]);
            alias(rel, host);
            char src[200];
            snprintf(src, sizeof src, "Model/%s.Skeleton.bfres.zs", pn_->s);
            if (mod_or_game(mod, src, host, sizeof host)) snprintf(rel, sizeof rel, "Model/%s.Skeleton.bfres.zs", names[i]), alias(rel, host);
            snprintf(src, sizeof src, "AnimationEvent/Animation/%s.anim.baev.zs", pn_->s);
            if (mod_or_game(mod, src, host, sizeof host)) snprintf(rel, sizeof rel, "AnimationEvent/Animation/%s.anim.baev.zs", names[i]), alias(rel, host);
            pn_->s = names[i], renamed_n++;
        }
        if (renamed_n) {
            snprintf(an_new, sizeof an_new, "Component/AnimationParam/%s.engine__component__AnimationParam.bgyml", actor);
            snprintf(an_ref, sizeof an_ref, "?%s", an_new);
            ar->s = an_ref;
            for (int i = 0; i < k; i++)
                if (!strcmp(f[i].name, an_old)) f[i] = f[--k];
        }
    }
    BNode mi = {.dict = 1, .n = 2, .keys = {"FmdbName", "ModelProjectName"}}, fm = {.s = fmdb}, pr = {.s = project};
    mi.vals[0] = &fm, mi.vals[1] = &pr;
    size_t apn = 0, min = 0, pn = 0, ann = 0;
    uint8_t *apb = byml_write(ap, &apn), *mib = byml_write(&mi, &min), *anb = renamed_n ? byml_write(anim, &ann) : NULL;
    byml_free(ap), byml_free(anim);
    int ok = 0;
    if (apb && mib && (!renamed_n || anb)) {
        snprintf(f[k].name, sizeof f[k].name, "%s", ap_new), f[k].d = apb, f[k].n = apn, k++;
        snprintf(f[k].name, sizeof f[k].name, "%s", mi_new), f[k].d = mib, f[k].n = min, k++;
        if (renamed_n) snprintf(f[k].name, sizeof f[k].name, "%s", an_new), f[k].d = anb, f[k].n = ann, k++;
        uint8_t *pack = sarc_build(f, k, &pn);
        char dir[MAX_PATH], path[MAX_PATH], rel[160];
        if (pack && game_dir(dir, sizeof dir)) {
            snprintf(rel, sizeof rel, "Pack/Actor/%s.pack.zs", actor);
            snprintf(path, sizeof path, "%snetplay_chars/slots/%s.pack.zs", dir, actor);
            make_dirs(path);
            if ((ok = write_zs(path, pack, pn))) alias(rel, path);
        }
        free(pack);
    }
    free(apb), free(mib), free(anb);
    if (ok && renamed_n) hos_log("netplay: %s plays %s's own animations (%d)", actor, characters[c].id, renamed_n);
    return ok;
}

/* ---- a character's own gear: NetGear<v>_<row>, its row a copy of the gear's (scripts/netplay/puppet_pack.py) naming the model
   project NG<v>_<project>; its pack the gear's (the mod's, else the game's), its ModelInfo naming that project, which is the
   character's own models of the gear's project */
static int gear_v[NCHARS], gear_vs;   /* (the variant each character's gear has this run, 0 none yet) */
typedef struct { int c; char row[64], name[80]; } GearMade;   /* (name "" : the character has no gear of its own for row) */
static GearMade gear_made[512];
static int ngear_made;

/* (the gear actor's ModelInfo in its pack: the ActorParam's ModelInfoRef, its FmdbName and ModelProjectName) */
static int gear_pack(const char *mod, const char *row, uint8_t **pack, size_t *pn, SFile **files, int *nf, char *mi_path, size_t mcap,
                     char *project, char *fmdb, size_t cap) {
    char rel[200], host[MAX_PATH], want[200];
    snprintf(rel, sizeof rel, "Pack/Actor/%s.pack.zs", row);
    if (!mod_or_game(mod, rel, host, sizeof host) || !(*pack = read_zs(host, pn))) return 0;
    *files = (SFile *)malloc(sizeof **files * 512);
    *nf = *files ? sarc_files(*pack, *pn, *files, 500) : -1;
    snprintf(want, sizeof want, "Actor/%s.engine__actor__ActorParam.bgyml", row);
    int ok = 0;
    for (int i = 0; i < *nf && !ok; i++) {
        if (strcmp((*files)[i].name, want)) continue;
        BNode *ap = byml_read((*files)[i].d, (*files)[i].n), *r = byml_get(byml_get(ap, "Components"), "ModelInfoRef");
        if (r && r->s) ref_path(r->s, mi_path, mcap), ok = 1;
        byml_free(ap);
    }
    for (int i = 0; ok && i < *nf; i++) {
        if (strcmp((*files)[i].name, mi_path)) continue;
        BNode *mi = byml_read((*files)[i].d, (*files)[i].n), *fm = byml_get(mi, "FmdbName"), *pr = byml_get(mi, "ModelProjectName");
        ok = fm && pr && fm->s && pr->s;
        if (ok) snprintf(fmdb, cap, "%s", fm->s), snprintf(project, cap, "%s", pr->s);
        byml_free(mi);
        return ok;
    }
    return 0;
}

static int room_for(int c, int child);   /* (below: room for a character's puppet) */
/* host/netplay_puppet.c, the game's thread: the actor to wear for a gear actor row (Weapon_Sword_Kokiri) on a puppet playing
   hero: the character's own gear's, or NULL (the game's own row: the character has none of its own, or is not ready) */
const char *hos_netplay_char_gear(const char *hero, const char *row) {
    int hos_netplay_link_changed(void);
    if ((!hero || !*hero) && hos_netplay_link_changed()) hero = "link";
    int c = 0;
    while (c < NCHARS && (!hero || strcmp(characters[c].id, hero))) c++;
    if (c == NCHARS || !row || strlen(row) >= sizeof gear_made[0].row || baked[c].state != 2) return NULL;
    if (!gear_v[c] && !room_for(c, 0)) return NULL;   /* (no room for its puppet: the game's pieces, as our own Link's) */
    for (int i = 0; i < ngear_made; i++)
        if (gear_made[i].c == c && !strcmp(gear_made[i].row, row)) return gear_made[i].name[0] ? gear_made[i].name : NULL;
    if (ngear_made == (int)(sizeof gear_made / sizeof *gear_made)) return NULL;
    GearMade *g = &gear_made[ngear_made++];
    g->c = c, snprintf(g->row, sizeof g->row, "%s", row), g->name[0] = 0;
    Baked *b = &baked[c];
    uint8_t *pack = NULL;
    size_t pn = 0;
    SFile *f = NULL;
    int nf = 0;
    char mi_path[200], project[96], fmdb[96];
    if (gear_pack(b->mod, row, &pack, &pn, &f, &nf, mi_path, sizeof mi_path, project, fmdb, sizeof fmdb)) {
        char prefix[110];
        snprintf(prefix, sizeof prefix, "%s.", project);
        int own = 0, models = 0;
        for (int i = 0; i < b->ngear; i++) models += !_strnicmp(b->gear[i].file, prefix, strlen(prefix));
        own = models || char_has(c, b->mod, "Pack/Actor/", row, ".pack.zs");   /* (its model, or its pack: Linkle's Zora Tunic) */
        if (own && !gear_v[c] && gear_vs < GEAR_VARIANTS) gear_v[c] = ++gear_vs;
        if (own && gear_v[c]) {
            const int v = gear_v[c];
            char name[80], ap_old[200], ap_new[200], mi_new[200], mi_ref[220], ng_project[110];
            snprintf(name, sizeof name, "NetGear%d_%s", v, row);
            snprintf(ap_old, sizeof ap_old, "Actor/%s.engine__actor__ActorParam.bgyml", row);
            snprintf(ap_new, sizeof ap_new, "Actor/%s.engine__actor__ActorParam.bgyml", name);
            snprintf(mi_new, sizeof mi_new, "Component/ModelInfo/%s.engine__component__ModelInfo.bgyml", name);
            snprintf(mi_ref, sizeof mi_ref, "?%s", mi_new);
            snprintf(ng_project, sizeof ng_project, "NG%d_%s", v, project);
            SFile *out = (SFile *)malloc(sizeof *out * 512);
            int k = 0, okp = out != NULL;
            uint8_t *apb = NULL, *mib = NULL;
            for (int i = 0; okp && i < nf; i++) {
                if (!strcmp(f[i].name, ap_old)) {
                    BNode *ap = byml_read(f[i].d, f[i].n), *cs = byml_get(ap, "Components"), *r = byml_get(cs, "ModelInfoRef");
                    size_t n = 0;
                    if (r && r->s) r->s = mi_ref, apb = byml_write(ap, &n);
                    byml_free(ap);
                    if (!apb) okp = 0;
                    else snprintf(out[k].name, sizeof out[k].name, "%s", ap_new), out[k].d = apb, out[k].n = n, out[k].own = NULL, k++;
                } else if (!strcmp(f[i].name, mi_path)) {
                    BNode *mi = byml_read(f[i].d, f[i].n), *pr = byml_get(mi, "ModelProjectName");
                    size_t n = 0;
                    if (pr && pr->s) pr->s = ng_project, mib = byml_write(mi, &n);
                    byml_free(mi);
                    if (!mib) okp = 0;
                    else snprintf(out[k].name, sizeof out[k].name, "%s", mi_new), out[k].d = mib, out[k].n = n, out[k].own = NULL, k++;
                } else out[k++] = f[i];
            }
            size_t on = 0;
            uint8_t *built = okp && apb && mib ? sarc_build(out, k, &on) : NULL;
            char dir[MAX_PATH], path[MAX_PATH], rel[220];
            if (built && game_dir(dir, sizeof dir)) {
                snprintf(rel, sizeof rel, "Pack/Actor/%s.pack.zs", name);
                snprintf(path, sizeof path, "%snetplay_chars/slots/%s.pack.zs", dir, name);
                make_dirs(path);
                if (write_zs(path, built, on)) {
                    alias(rel, path);
                    for (int i = 0; i < b->ngear; i++)   /* (every model of its project: the bow's arrows' too) */
                        if (!_strnicmp(b->gear[i].file, prefix, strlen(prefix)))
                            snprintf(rel, sizeof rel, "Model/NG%d_%s", v, b->gear[i].file), alias(rel, b->gear[i].path);
                    if (!models) {   /* (its pack alone the character's: the model it names, as it is) */
                        char src[260], host[MAX_PATH];
                        snprintf(src, sizeof src, "Model/%s.%s.bfres.zs", project, fmdb);
                        if (mod_or_game(b->mod, src, host, sizeof host)) snprintf(rel, sizeof rel, "Model/NG%d_%s.%s.bfres.zs", v, project, fmdb), alias(rel, host);
                    }
                    snprintf(g->name, sizeof g->name, "%s", name);
                    hos_log("netplay: %s wears its own %s (%s)", characters[c].id, row, name);
                }
            }
            free(built), free(apb), free(mib), free(out);
        }
    }
    free(f), free(pack);
    return g->name[0] ? g->name : NULL;
}

/* host/netplay_puppet.c: the name a player is told to get for hero (its mod is not in this game's mods folder), NULL none: a
   character we know whose mod was looked for and not found. Linkle's mod page names her "Playable Linkle" */
const char *hos_netplay_char_missing(const char *hero) {
    static const char *const shown[] = {NULL, "Linkle"};   /* (as characters[]) */
    for (int c = 1; c < NCHARS; c++)
        if (hero && !strcmp(characters[c].id, hero)) return baked[c].state == 3 ? shown[c] : NULL;
    return NULL;
}

/* host/netplay.c: the character we play (its mod on: its file in the mods' table), "" Link. The mods are read once, at the start */
const char *hos_netplay_char_local(void) {
    static volatile LONG looked;
    static const char *mine = "";
    if (!looked) {
        int hos_mods_has(const char *prefix, const char *suffix);
        for (int c = 0; c < NCHARS; c++) {
            if (!characters[c].signature) continue;
            char key[160];
            key_of(characters[c].signature, key, sizeof key);
            if (hos_mods_has(key, "")) mine = characters[c].id;
        }
        InterlockedExchange(&looked, 1);
    }
    return mine;
}

/* host/netplay_puppet.c: 1 while our mods change Link's models or animations (a Link puppet is then made from the game's files) */
int hos_netplay_link_changed(void) {
    static volatile LONG looked;
    static int changed;
    if (!looked) {
        int hos_mods_has(const char *prefix, const char *suffix);
        changed = hos_mods_has("model/player_", "");
        InterlockedExchange(&looked, 1);
    }
    return changed;
}

/* ---- room for a character's puppet: it loads models, textures and animations of its own (Linkle's adult: some 310 MB, 267 of
   them her animations), where a plain puppet shares our own Link's. Made only while this PC keeps a gigabyte of RAM free after
   it and the game's own memory (its root heap, NinVirtualAddressHeap) keeps 384 MB free after it, so the game can still make
   what it makes; else that puppet is a plain one (our own Link's model), its gear the game's. A puppet that has its character
   keeps it */
#define ROOM_RAM_SPARE (1024ull << 20)
#define ROOM_GAME_SPARE (384ull << 20)
static volatile uint64_t game_free = ~0ull;   /* (the game's root heap's free bytes, hos_netplay_game_free; ~0 not known) */
void hos_netplay_game_free(uint64_t bytes) { game_free = bytes; }   /* (host/netplay_puppet.c, once a second) */
static uint64_t ram_free(void) {   /* (this PC's memory free for more, bytes; ~0 not known) */
#ifdef _WIN32
    MEMORYSTATUSEX ms;
    ms.dwLength = sizeof ms;
    if (!GlobalMemoryStatusEx(&ms)) return ~0ull;
    return ms.ullAvailPhys < ms.ullAvailPageFile ? ms.ullAvailPhys : ms.ullAvailPageFile;
#else
    FILE *f = fopen("/proc/meminfo", "r");
    char line[128];
    unsigned long long kb = 0;
    int got = 0;
    while (f && !got && fgets(line, sizeof line, f)) got = sscanf(line, "MemAvailable: %llu kB", &kb) == 1;
    if (f) fclose(f);
    return got ? kb << 10 : ~0ull;
#endif
}
static int room_for(int c, int child) {
    static int64_t at;
    static uint64_t ram;
    const int64_t now = hos_now_ns();
    if (!at || now - at > 1000000000LL) at = now, ram = ram_free();
    const uint64_t need = baked[c].need[child ? 1 : 0], game = game_free;
    static int off = -1;   /* (HOS_NETPLAY_ROOM=0, a test: never refused) */
    if (off < 0) off = getenv("HOS_NETPLAY_ROOM") && atoi(getenv("HOS_NETPLAY_ROOM")) == 0;
    const int ok = off || ((ram == ~0ull || ram >= need + ROOM_RAM_SPARE) && (game == ~0ull || game >= need + ROOM_GAME_SPARE));
    static int told[NCHARS][2][2];   /* (each answer said once a character and age) */
    if (!told[c][child ? 1 : 0][ok]++) {
        char g[24] = "?";
        if (game != ~0ull) snprintf(g, sizeof g, "%llu", (unsigned long long)(game >> 20));
        hos_log("netplay: %s %s's puppet (%llu MB; %llu MB of RAM free, %s MB of the game's)%s", ok ? "room for" : "no room for",
                characters[c].id, (unsigned long long)(need >> 20), (unsigned long long)(ram >> 20), g, ok ? "" : ": shown as our own Link");
    }
    return ok;
}

/* host/netplay_puppet.c: 1 when there is room for a puppet of the age our Link is not, whose Link's body and animations our game
   has not loaded (adult 263 MB, child 159 MB). Asked once a frame while one waits; its free memory as room_for's */
int hos_netplay_room_other_age(int child) {
    static uint64_t base[2];
    static int64_t at;
    static uint64_t ram;
    child = child ? 1 : 0;
    if (!base[child] && hos_romfs_dir) {
        const char *age = child ? "Child" : "Adult";
        char pat[MAX_PATH], path[MAX_PATH];
        snprintf(path, sizeof path, "%s/Model/Player_%s.Player_%s.bfres.zs", hos_romfs_dir, age, age);
        base[child] = zs_size(path);
        snprintf(pat, sizeof pat, "%s/Model/Player_%s*.anim.bfres.zs", hos_romfs_dir, age);
        WIN32_FIND_DATAA fd;
        HANDLE f = FindFirstFileA(pat, &fd);
        if (f != INVALID_HANDLE_VALUE) {
            do snprintf(path, sizeof path, "%s/Model/%s", hos_romfs_dir, fd.cFileName), base[child] += zs_size(path);
            while (FindNextFileA(f, &fd));
            FindClose(f);
        }
        if (!base[child]) base[child] = 1;
    }
    const int64_t now = hos_now_ns();
    if (!at || now - at > 1000000000LL) at = now, ram = ram_free();
    const uint64_t need = base[child], game = game_free;
    static int off = -1;
    if (off < 0) off = getenv("HOS_NETPLAY_ROOM") && atoi(getenv("HOS_NETPLAY_ROOM")) == 0;
    const int ok = off || ((ram == ~0ull || ram >= need + ROOM_RAM_SPARE) && (game == ~0ull || game >= need + ROOM_GAME_SPARE));
    static int last[2] = {-1, -1};
    if (last[child] != ok) {
        char g[24] = "?";
        if (game != ~0ull) snprintf(g, sizeof g, "%llu", (unsigned long long)(game >> 20));
        hos_log("netplay: %s a%s puppet (%llu MB; %llu MB of RAM free, %s MB of the game's)", ok ? "room for" : "no room for",
                child ? " child's" : "n adult's", (unsigned long long)(need >> 20), (unsigned long long)(ram >> 20), g);
        last[child] = ok;
    }
    return ok;
}

/* ---- a player's colours (launcher LinkColors.cs: its part ids), dyed by the launcher's parts (launcher NetPlayParts.cs: the game's
   folder's netplay_parts.tsv, written as the launcher starts the game): each part's textures and its colour band on each (Linkle's;
   Link's are whole textures). Each texture a slot's colours touch is copied for the slot under a name of the slot's own (the same
   length), marked with a tint of the slot's and the texture's (100 + 32 x the slot's actor + the texture's place) and named to the
   renderer with each of its parts' band and colour (gpu/vk/np_tint.h dyes it as the launcher does); the slot's own copy of the
   model names them */
typedef struct { char hero[12], age[8], part[NP_LOOK_PART_MAX], tex[96]; float hue_lo, hue_hi, min_sat, min_val, max_val, rects[4][4];
                 int nrects; } PartRow;
#define PART_ROWS 160
static PartRow part_rows[PART_ROWS];
static int nparts = -1;
static SRWLOCK parts_lock = SRWLOCK_INIT;
static void parts_load(void) {
    AcquireSRWLockExclusive(&parts_lock);
    if (nparts >= 0) { ReleaseSRWLockExclusive(&parts_lock); return; }
    nparts = 0;
    char dir[MAX_PATH], path[MAX_PATH];
    size_t n = 0;
    uint8_t *f = game_dir(dir, sizeof dir) ? (snprintf(path, sizeof path, "%snetplay_parts.tsv", dir), read_file(path, &n)) : NULL;
    char *text = f ? (char *)realloc(f, n + 1) : NULL;
    if (f && !text) free(f);
    if (text) {
        text[n] = 0;
        for (char *line = text, *next; line && *line && nparts < PART_ROWS; line = next) {
            next = strchr(line, '\n');
            if (next) *next++ = 0;
            PartRow *r = &part_rows[nparts];
            char rects[256] = "";
            memset(r, 0, sizeof *r);
            if (sscanf(line, "%11[^\t]\t%7[^\t]\t%23[^\t]\t%95[^\t]\t%f\t%f\t%f\t%f\t%f\t%255s", r->hero, r->age, r->part, r->tex,
                       &r->hue_lo, &r->hue_hi, &r->min_sat, &r->min_val, &r->max_val, rects) != 10) continue;
            for (char *q = rects; q && *q && *q != '-' && r->nrects < 4; q = strchr(q, ';') ? strchr(q, ';') + 1 : NULL) {
                float *x = r->rects[r->nrects];
                if (sscanf(q, "%f,%f,%f,%f", &x[0], &x[1], &x[2], &x[3]) == 4) r->nrects++;
            }
            nparts++;
        }
        free(text);
    }
    hos_log("netplay: the launcher's parts for puppets' colours: %d (%s)", nparts, text ? path : "none: no colours shown");
    ReleaseSRWLockExclusive(&parts_lock);
}
static int alias_host(const char *rel, char *out, size_t cap) {   /* (an alias's host file, 0 none) */
    char key[200];
    key_of(rel, key, sizeof key);
    int got = 0;
    AcquireSRWLockShared(&alias_lock);
    for (int i = 0; i < naliases && !got; i++) if (!strcmp(aliases[i].key, key)) snprintf(out, cap, "%s", aliases[i].host), got = 1;
    ReleaseSRWLockShared(&alias_lock);
    return got;
}
static void say16(uint8_t *o, int *k, unsigned v) { o[(*k)++] = (uint8_t)v, o[(*k)++] = (uint8_t)(v >> 8); }
static uint8_t unit8(float v) { return (uint8_t)(v <= 0 ? 0 : v * 250 >= 255 ? 255 : (int)(v * 250 + 0.5f)); }

/* ---- ((Triforce) the renderer's dye: no copy of a character's model or textures a puppet; its part textures
   marked once, in place (each its own id, NP_PART_MIN up: gpu/vk/np_tint.h kPartMin), as its model names them, and each puppet's
   colours named to the renderer as dyes of those ids for its slot (hos_netplay_char_tints); the renderer gives that puppet's draws
   (by its skinning palette: host/netplay_puppet.c) dyed copies. A puppet costs the game no memory of its colours */
#define NP_PART_MIN 1000
typedef struct { char tex[96]; unsigned id; } PartTexture;
static PartTexture part_texs[NCHARS][32];
static PartTexture part_ids[NCHARS * 32];   /* (the game's texture names marked, each one id whatever character has it: a texture
                                               the characters share, their boots, is one in the game) */
static int nids;
static int nparts_of[NCHARS] = {0}, parts_marked[NCHARS];
static void mark_parts(int c) {   /* (the game's thread, once a character, its editions made) */
    if (parts_marked[c]) return;
    parts_marked[c] = 1;
    parts_load();
    Baked *b = &baked[c];
    char dir[MAX_PATH];
    if (!game_dir(dir, sizeof dir)) return;
    int marked = 0;
    Loaded m[2] = {{0}};   /* (its models: a part texture still of the game's name is renamed for it, as OOTRR does Link's cloth tile:
                              the game's own, shared (our own character's, Mido's), is loaded already, unmarked) */
    int m_changed[2] = {0, 0};
    for (int a = 0; a < 2; a++) if (b->age[a].model[0]) m[a].d = read_zs(b->age[a].model, &m[a].n);
    for (int i = 0; i < nparts && nparts_of[c] < 32; i++) {
        const PartRow *r = &part_rows[i];
        if (strcmp(r->hero, characters[c].id)) continue;
        int t = 0;
        while (t < nparts_of[c] && strcmp(part_texs[c][t].tex, r->tex)) t++;
        if (t < nparts_of[c]) continue;
        PartTexture *pt = &part_texs[c][nparts_of[c]];
        snprintf(pt->tex, sizeof pt->tex, "%s", r->tex);
        char ed[160], rel[260], src[MAX_PATH], dst[MAX_PATH];
        renamed(r->tex, characters[c].tag, ed, sizeof ed);   /* (the edition's own copy, when it made one) */
        snprintf(rel, sizeof rel, "Tex/%s.bntx.zs", ed);
        int own = alias_host(rel, src, sizeof src);
        if (!own) {   /* (the game's name: the models pointed at a copy named for the character) */
            char grel[260];
            snprintf(grel, sizeof grel, "Tex/%s.bntx.zs", r->tex);
            int used = 0;
            for (int a = 0; a < 2; a++)
                if (m[a].d) {
                    const int k = rename_in(m[a].d, m[a].n, r->tex, ed);
                    m_changed[a] |= k > 0, used += k + rename_in(m[a].d, m[a].n, ed, ed);
                }
            if (!used || !mod_or_game(b->mod, grel, src, sizeof src)) continue;
        }
        int k = 0;
        while (k < nids && strcmp(part_ids[k].tex, ed)) k++;
        if (k < nids) { pt->id = part_ids[k].id, nparts_of[c]++; continue; }   /* (marked already, for another character) */
        if (nids == (int)(sizeof part_ids / sizeof part_ids[0])) continue;
        pt->id = NP_PART_MIN + (unsigned)nids;
        snprintf(part_ids[nids].tex, sizeof part_ids[nids].tex, "%s", ed), part_ids[nids].id = pt->id, nids++;
        nparts_of[c]++;
        size_t tn = 0;
        uint8_t *tex = read_zs(src, &tn);
        if (tex && !own) rename_in(tex, tn, r->tex, ed);
        if (tex && tint_mark(tex, tn, ed, pt->id)) {
            snprintf(dst, sizeof dst, "%snetplay_chars/%s/marked/Tex/%s.bntx.zs", dir, characters[c].id, ed);
            make_dirs(dst);
            if (write_zs(dst, tex, tn)) alias(rel, dst), marked++;
        }
        free(tex);
    }
    for (int a = 0; a < 2; a++) {
        if (m[a].d && m_changed[a] && !write_zs(b->age[a].model, m[a].d, m[a].n))
            hos_log("netplay: %s: its %s model not written with its renamed part textures", characters[c].id, a ? "child" : "adult");
        free(m[a].d);
    }
    hos_log("netplay: %s's part textures marked for the renderer's dye: %d of %d", characters[c].id, marked, nparts_of[c]);
}
/* host/netplay_puppet.c, the game's thread: a puppet's colours as the renderer's dyes of its character's part textures for its slot;
   how many */
int hos_netplay_char_tints(int slot, const char *hero, int child, const NpColor *cols, int ncols) {
    if ((!hero || !*hero) && ncols) hero = "link";
    int c = 0;
    while (c < NCHARS && (!hero || strcmp(characters[c].id, hero))) c++;
    if (c == NCHARS || InterlockedCompareExchange(&baked[c].state, 2, 2) != 2) return 0;
    mark_parts(c);
    const char *age = child ? "child" : "adult";
    int sent = 0;
    for (int t = 0; t < nparts_of[c]; t++) {
        uint8_t say[NP_TINT_BYTES];
        int k = 1, np = 0;
        for (int j = 0; j < ncols; j++)
            for (int i = 0; i < nparts; i++) {
                const PartRow *r = &part_rows[i];
                if (strcmp(r->hero, characters[c].id) || strcmp(r->age, age) || strcmp(r->part, cols[j].part) ||
                    strcmp(r->tex, part_texs[c][t].tex) || k + 11 + 8 * r->nrects > (int)sizeof say) continue;
                say[k++] = cols[j].rgb[0], say[k++] = cols[j].rgb[1], say[k++] = cols[j].rgb[2];
                say16(say, &k, (unsigned)(r->hue_lo * 10 + 0.5f)), say16(say, &k, (unsigned)(r->hue_hi * 10 + 0.5f));
                say[k++] = unit8(r->min_sat), say[k++] = unit8(r->min_val), say[k++] = unit8(r->max_val), say[k++] = (uint8_t)r->nrects;
                for (int q = 0; q < r->nrects; q++)
                    for (int e = 0; e < 4; e++) say16(say, &k, (unsigned)(r->rects[q][e] * 10000 + 0.5f));
                np++;
            }
        if (!np) continue;
        say[0] = (uint8_t)np;
        tint_say((unsigned)slot << 16 | part_texs[c][t].id, say, k, np);
        sent++;
    }
    return sent;
}
/* host/netplay_puppet.c: a puppet's skinning palette's place to the renderer (0: its puppet gone) */
void hos_netplay_palette_say(int slot, uint64_t at) {
    for (int i = 0; i < 8; i++) rx_option_set(HOS_OPT_NP_TINT_BYTE, (int)(at >> (8 * i) & 0xff));
    rx_option_set(HOS_OPT_NP_TINT_SAID, (int)(0x40000000u | (unsigned)slot));
}

/* host/netplay_skel.c: a character's model of an age, unpacked, for its skeleton's bones (a player's pose on a puppet of another
   character: its bones by name): the edition made for it, else for Link the game's own; NULL none. Freed by the caller */
uint8_t *hos_netplay_char_model(const char *hero, int child, size_t *n) {
    const char *h = hero && *hero ? hero : "link";
    int c = 0;
    while (c < NCHARS && strcmp(characters[c].id, h)) c++;
    child = child ? 1 : 0;
    if (c < NCHARS && InterlockedCompareExchange(&baked[c].state, 2, 2) == 2 && baked[c].age[child].model[0]) {
        uint8_t *d = read_zs(baked[c].age[child].model, n);
        if (d) return d;
    }
    if (strcmp(h, "link") || !hos_romfs_dir) return NULL;
    load_dicts();
    const char *age = child ? "Child" : "Adult";
    char path[MAX_PATH];
    snprintf(path, sizeof path, "%s/Model/Player_%s.Player_%s.bfres.zs", hos_romfs_dir, age, age);
    return read_zs(path, n);
}

/* host/netplay.c: our colours of an age, from the launcher's colours folder that is on (mods/~Link colors or ~Linkle colors,
   link_colors.json: its "colors", by the age, "linkle:<age>" for her), or HOS_NETPLAY_COLORS=<part>=RRGGBB[,...] (a test: both
   ages). Read once */
static NpColor local_cols[2][NP_LOOK_COLORS_MAX];
static volatile LONG local_n[2] = {-1, -1};   /* (-1 until read whole: colors_load) */
static int loading_n[2];
static void colors_add(int a, const char *part, size_t pl, const char *hex) {
    unsigned rgb = 0;
    if (loading_n[a] >= NP_LOOK_COLORS_MAX || !pl || pl >= NP_LOOK_PART_MAX || sscanf(hex, "%6x", &rgb) != 1) return;
    NpColor *col = &local_cols[a][loading_n[a]++];
    memcpy(col->part, part, pl), col->part[pl] = 0;
    col->rgb[0] = (uint8_t)(rgb >> 16), col->rgb[1] = (uint8_t)(rgb >> 8), col->rgb[2] = (uint8_t)rgb;
}
static void colors_read(void);
static void colors_load(void) {
    colors_read();
    InterlockedExchange(&local_n[0], loading_n[0]), InterlockedExchange(&local_n[1], loading_n[1]);
}
static void colors_read(void) {
    const char *env = getenv("HOS_NETPLAY_COLORS");
    if (env) {
        for (const char *q = env; q && *q; q = strchr(q, ',') ? strchr(q, ',') + 1 : NULL) {
            const char *eq = strchr(q, '=');
            if (eq) colors_add(0, q, (size_t)(eq - q), eq + 1), colors_add(1, q, (size_t)(eq - q), eq + 1);
        }
        return;
    }
    const char *hero = hos_netplay_char_local();
    char dir[MAX_PATH], path[MAX_PATH];
    if (!game_dir(dir, sizeof dir)) return;
    snprintf(path, sizeof path, "%smods/%s/link_colors.json", dir, !strcmp(hero, "linkle") ? "~Linkle colors" : "~Link colors");
    size_t n = 0;
    uint8_t *j = read_file(path, &n);
    if (!j) return;
    char *text = (char *)realloc(j, n + 1);
    if (!text) { free(j); return; }
    text[n] = 0;
    for (int a = 0; a < 2; a++) {
        char key[32];
        snprintf(key, sizeof key, "\"%s%s\"", !strcmp(hero, "linkle") ? "linkle:" : "", a ? "child" : "adult");
        const char *at = strstr(text, key), *open = at ? strchr(at + strlen(key), '{') : NULL, *end = open ? strchr(open, '}') : NULL;
        for (const char *q = open; q && q < end;) {   /* ("part": "#rrggbb" pairs) */
            const char *k0 = strchr(q, '"');
            if (!k0 || k0 > end) break;
            const char *k1 = strchr(k0 + 1, '"'), *v0 = k1 ? strchr(k1 + 1, '"') : NULL, *v1 = v0 ? strchr(v0 + 1, '"') : NULL;
            if (!v1 || v1 > end) break;
            if (v0[1] == '#') colors_add(a, k0 + 1, (size_t)(k1 - k0 - 1), v0 + 2);
            q = v1 + 1;
        }
    }
    free(text);
    hos_log("netplay: our colours: %d as an adult, %d as a child (%s)", loading_n[0], loading_n[1], path);
}
int hos_netplay_colors_local(int child, NpColor *out, int cap) {
    static volatile LONG once;
    if (!InterlockedCompareExchange(&once, 1, 0)) colors_load();
    while (local_n[child ? 1 : 0] < 0) Sleep(0);
    const int n = local_n[child ? 1 : 0] < cap ? local_n[child ? 1 : 0] : cap;
    memcpy(out, local_cols[child ? 1 : 0], sizeof *out * (size_t)n);
    return n;
}

/* host/netplay_puppet.c, the game's thread: the actor to make for slot's puppet of that age playing hero ("link", "" or an
   unknown one: NULL, the plain NetPuppet_<Age>). NULL too while the character's puppet is being made (asked again later) */
const char *hos_netplay_char_actor(int slot, int child, const char *hero, int ncols) {
    static char names[2][SLOTS][GENS][40];
    if ((!hero || !*hero) && ncols) hero = "link";   /* (Link in colours of his own: his own puppet's model, from the game's files) */
    int c = 0;
    while (c < NCHARS && (!hero || strcmp(characters[c].id, hero))) c++;
    if (c == NCHARS || slot < 0 || slot >= SLOTS) return NULL;
    Baked *b = &baked[c];
    if (InterlockedCompareExchange(&b->state, 1, 0) == 0) {
        hos_log("netplay: %s's puppet: made from its mod", characters[c].id);
        HANDLE t = CreateThread(NULL, 0, bake_main, (void *)(intptr_t)c, 0, NULL);
        if (t) CloseHandle(t); else InterlockedExchange(&b->state, 3);
        return NULL;
    }
    if (b->state != 2) return NULL;
    mark_parts(c);   /* (before its model loads its textures) */
    child = child ? 1 : 0;
    int g = 0;
    while (g < GENS && bound[child][slot][g] != c + 1) g++;
    if (g == GENS) {
        if (!room_for(c, child)) return NULL;
        g = 0;
        while (g < GENS && bound[child][slot][g]) g++;
        if (g == GENS) {
            static int said;
            if (!said++) hos_log("netplay: puppet %d has shown %d characters this run: shown as Link", slot, GENS);
            return NULL;
        }
        char project[16], rel[200];
        snprintf(names[child][slot][g], sizeof names[0][0][0], "NetPuppet_%s_%02d%c", child ? "Child" : "Adult", slot, 'a' + g);
        snprintf(project, sizeof project, "NP%c%02d%c", child ? 'C' : 'A', slot, 'a' + g);
        if (!make_pack(child, names[child][slot][g], project, b->age[child].fmdb, c, b->mod)) {
            bound[child][slot][g] = -1;
            return NULL;
        }
        snprintf(rel, sizeof rel, "Model/%s.%s.bfres.zs", project, b->age[child].fmdb);
        alias(rel, b->age[child].model);
        char own[200], host[MAX_PATH];   /* (the model's own animations, <project>.anim, under the slot's name) */
        snprintf(own, sizeof own, "Model/%s.anim.bfres.zs", b->age[child].project);
        if (mod_or_game(b->mod, own, host, sizeof host)) snprintf(rel, sizeof rel, "Model/%s.anim.bfres.zs", project), alias(rel, host);
        bound[child][slot][g] = c + 1;
        hos_log("netplay: puppet %d shows %s as %s", slot, characters[c].id, names[child][slot][g]);
    }
    return names[child][slot][g];
}
