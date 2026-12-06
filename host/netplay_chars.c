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
#include "../third_party/zstd/lib/zstd.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

extern const char *hos_romfs_dir;   /* (host/nn_fs.c) */
#define SLOTS (NP_MAX_PLAYERS + 1)   /* (as host/netplay_puppet.c) */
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
typedef struct { char key[160]; char host[MAX_PATH]; } Alias;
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
    ReleaseSRWLockExclusive(&alias_lock);
}
/* host/mods.c, any thread: the host file for a RomFS key (lower case, '/'), 0 none */
int hos_netplay_romfs(const char *key, char *out, size_t cap) {
    if (strncmp(key, "pack/actor/netpuppet_", 21) && strncmp(key, "model/np", 8) && strncmp(key, "tex/", 4) &&
        strncmp(key, "animationevent/animation/np", 27)) return 0;
    int got = 0;
    AcquireSRWLockShared(&alias_lock);
    for (int i = 0; i < naliases && !got; i++)
        if (!strcmp(aliases[i].key, key)) snprintf(out, cap, "%s", aliases[i].host), got = 1;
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
static void load_dicts(void) {
    if (ndicts || !hos_romfs_dir) return;
    char path[MAX_PATH];
    snprintf(path, sizeof path, "%s/Pack/ZsDic.pack.zs", hos_romfs_dir);
    size_t n = 0;
    uint8_t *pack = read_zs(path, &n);
    static const char *const names[] = {"zs.zsdic", "pack.zsdic", "bcett.byml.zsdic"};
    for (int i = 0; pack && i < 3; i++) {
        size_t s = 0, len = sarc_find(pack, n, names[i], &s);
        if (len && (dicts[ndicts] = ZSTD_createDDict(pack + s, len))) ndicts++;
    }
    free(pack);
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
static uint8_t *sarc_build(SFile *f, int count, size_t *out_n) {
    qsort(f, (size_t)count, sizeof *f, by_hash);
    size_t names = 0, data = 0;
    for (int i = 0; i < count; i++) names += (strlen(f[i].name) + 4) & ~(size_t)3, data += ((f[i].n + 7) & ~(size_t)7);
    const size_t head = 0x14 + 0xc + 16 * (size_t)count + 8 + names, at = (head + 0x1f) & ~(size_t)0x1f;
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
        data_at = (data_at + 7) & ~(size_t)7;
        put32(nodes + 16 * i + 8, (uint32_t)data_at), memcpy(o + at + data_at, f[i].d, f[i].n), data_at += f[i].n;
        put32(nodes + 16 * i + 12, (uint32_t)data_at);
    }
    put32(o + 8, (uint32_t)(at + data_at));
    *out_n = at + data_at;
    return o;
}

/* ---- BYML v7, little-endian: dictionaries, arrays and strings (an ActorParam, a ModelInfo, an AnimationParam) */
typedef struct BNode { int dict, arr; const char *s; int n; const char *keys[64]; struct BNode *vals[64]; } BNode;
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
static uint8_t type_of(const BNode *v) { return v->dict ? 0xc1 : v->arr ? 0xc0 : 0xa0; }
/* (a container at `at`, its children first, as scripts/netplay/byml.py writes; where it starts in *start) */
static size_t node_bytes(uint8_t *o, size_t at, BNode *b, const char **keys, int nk, const char **strs, int ns, size_t *start) {
    uint32_t raw[64];
    for (int i = 0; i < b->n; i++) {
        size_t child = 0;
        if (b->vals[i]->dict || b->vals[i]->arr) at = node_bytes(o, at, b->vals[i], keys, nk, strs, ns, &child), raw[i] = (uint32_t)child;
        else raw[i] = (uint32_t)index_of(strs, ns, b->vals[i]->s);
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
typedef struct { volatile LONG state; Edition age[2]; char mod[MAX_PATH]; } Baked;   /* (state: 0 not asked, 1 making, 2 ready, 3 none) */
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

typedef struct { int c; const char *mod, *out_dir; uint8_t *model; size_t n; int textures, unique; } TexWalk;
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
    if (!rename_in(w->model, w->n, name, with)) return;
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
static void link_texture(void *arg, const char *key, const char *host) {   /* (a texture our mods have: the game's, under Link's name) */
    if (!hos_mods_from_mod(key)) return;   /* (Triforce's own folders' files are Link's) */
    const char *s = strrchr(host, 92), *f = strrchr(host, '/');
    if (f > s) s = f;
    const size_t len = strlen(s ? s + 1 : host);
    if (len > 8 && !strcmp((s ? s + 1 : host) + len - 8, ".bntx.zs")) take_texture((TexWalk *)arg, s ? s + 1 : host);
}

static int bake_age(int c, const char *mod, const char *out_dir, int child, Edition *ed) {
    const char *age = child ? "Child" : "Adult";
    char path[MAX_PATH], project[96], fmdb[96];
    snprintf(project, sizeof project, "Player_%s", age), snprintf(fmdb, sizeof fmdb, "Player_%s", age);
    snprintf(path, sizeof path, "%s/romfs/Pack/Actor/Player_%s.pack.zs", mod, age);
    size_t n = 0;
    uint8_t *pack = read_zs(path, &n);
    if (pack && !pack_model(pack, n, age, fmdb, project, sizeof fmdb)) hos_log("netplay: %s: its Player_%s pack names no model: Link's", characters[c].id, age);
    free(pack);
    snprintf(path, sizeof path, "%s/romfs/Model/%s.%s.bfres.zs", mod, project, fmdb);
    if (GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES) snprintf(path, sizeof path, "%s/Model/%s.%s.bfres.zs", hos_romfs_dir, project, fmdb);
    uint8_t *model = read_zs(path, &n);
    if (!model) { hos_log("netplay: %s: no %s model (%s)", characters[c].id, age, path); return 0; }
    /* (each texture the mod carries that the model names, or for Link each our mods have in place of his: renamed in the model,
       and written under the new name) */
    TexWalk w = {c, mod, out_dir, model, n, 0, 0};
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
    const int textures = w.textures, unique = w.unique;
    snprintf(ed->model, sizeof ed->model, "%s/Model_%s.bfres.zs", out_dir, age);
    snprintf(ed->fmdb, sizeof ed->fmdb, "%s", fmdb), snprintf(ed->project, sizeof ed->project, "%s", project);
    make_dirs(ed->model);
    const int ok = write_zs(ed->model, model, n);
    free(model);
    hos_log("netplay: %s's %s puppet: model %s.%s, %d of the game's textures renamed, %d of its own%s", characters[c].id, age, project, fmdb,
            textures, unique, ok ? "" : " (not written)");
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
        ok = bake_age(c, b->mod, out_dir, 0, &b->age[0]) && bake_age(c, b->mod, out_dir, 1, &b->age[1]);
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
    BNode mi = {1, 0, NULL, 2, {"FmdbName", "ModelProjectName"}, {0}}, fm = {0, 0, fmdb, 0, {0}, {0}}, pr = {0, 0, project, 0, {0}, {0}};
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

/* host/netplay_puppet.c, the game's thread: the actor to make for slot's puppet of that age playing hero ("link", "" or an
   unknown one: NULL, the plain NetPuppet_<Age>). NULL too while the character's puppet is being made (asked again later) */
const char *hos_netplay_char_actor(int slot, int child, const char *hero) {
    static char names[2][SLOTS][GENS][40];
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
    child = child ? 1 : 0;
    int g = 0;
    while (g < GENS && bound[child][slot][g] != c + 1) g++;
    if (g == GENS) {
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
