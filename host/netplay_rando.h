/* ((Triforce) NetPlay: a randomizer lobby's seed, the rules alone (host/netplay_rando.c does the files, the network's part
   and the restart). The lobby's seed is its first seed's (NP_SEED, netplay_proto.h): a game whose seed is the lobby's plays
   on; one whose seed differs, or that has none, fetches the lobby's (a part at a time), and its player is offered to restart
   with it; a game whose lobby has none yet sends its own. Until its seed is the lobby's, a game sits out the lobby's save: a
   save of another seed (or of the plain game) would give the lobby items from other places.

   Pure: tests/test_netplay_rando.py compiles it. */
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "netplay_proto.h"

/* what this game does about the lobby's seed, once the lobby has said which it has (NP_SEED_HAVE) */
enum {
    NR_NONE = 0,   /* not a randomizer lobby, or neither it nor we have a seed: nothing (the save as in any lobby) */
    NR_SEND,       /* the lobby has none and we have one: ours is sent (and is the lobby's once the server says so) */
    NR_SAME,       /* the lobby's is ours: nothing */
    NR_FETCH,      /* the lobby's is another (or we have none): fetched, then offered */
};
static inline int nr_decide(int rando_lobby, uint32_t lobby_size, const uint8_t lobby_hash[32], int have_mine, const uint8_t my_hash[32]) {
    if (!rando_lobby) return NR_NONE;
    if (!lobby_size) return have_mine ? NR_SEND : NR_NONE;
    if (have_mine && !memcmp(lobby_hash, my_hash, 32)) return NR_SAME;
    return NR_FETCH;
}

/* whether our save may be asked for (NP_SAVE_ASK): any lobby once it has said its rules, a randomizer lobby once it has said
   its seed and that seed is ours, or it has none and neither have we. Sending ours: not until the server has taken it */
static inline int nr_save_ok(int rules_heard, int rando_lobby, int seed_heard, int decision) {
    if (!rules_heard) return 0;
    if (!rando_lobby) return 1;
    return seed_heard && (decision == NR_SAME || decision == NR_NONE);
}

/* the seed's name as its file says ("seed": "..."): printable ASCII, other bytes as '?', NUL-ended, cap - 1 at most ("" none).
   json: the file's bytes, n of them */
static inline void nr_seed_name(const char *json, size_t n, char *out, size_t cap) {
    if (!cap) return;
    out[0] = 0;
    static const char key[] = "\"seed\"";
    for (size_t i = 0; i + sizeof key - 1 <= n; i++) {
        if (memcmp(json + i, key, sizeof key - 1)) continue;
        size_t k = i + sizeof key - 1;
        while (k < n && (json[k] == ' ' || json[k] == '\t' || json[k] == '\r' || json[k] == '\n')) k++;
        if (k >= n || json[k] != ':') continue;
        k++;
        while (k < n && (json[k] == ' ' || json[k] == '\t' || json[k] == '\r' || json[k] == '\n')) k++;
        if (k >= n || json[k] != '"') continue;
        size_t w = 0;
        for (k++; k < n && json[k] != '"' && w + 1 < cap; k++) {
            unsigned char ch = (unsigned char)json[k];
            if (ch == '\\' && k + 1 < n) ch = (unsigned char)json[++k];   /* (an escaped character: itself, \u's digits as they are) */
            out[w++] = ch >= 0x20 && ch <= 0x7e ? (char)ch : '?';
        }
        out[w] = 0;
        return;
    }
}

/* whether a file's bytes look like a seed OOTRR made: JSON with "format": "ootrr-seed" (not checked further: OOTRR does) */
static inline int nr_looks_like_seed(const char *json, size_t n) {
    static const char key[] = "\"format\"", want[] = "\"ootrr-seed\"";
    for (size_t i = 0; i + sizeof key - 1 <= n; i++) {
        if (memcmp(json + i, key, sizeof key - 1)) continue;
        size_t k = i + sizeof key - 1;
        while (k < n && (json[k] == ' ' || json[k] == ':' || json[k] == '\t' || json[k] == '\r' || json[k] == '\n')) k++;
        return k + sizeof want - 1 <= n && !memcmp(json + k, want, sizeof want - 1);
    }
    return 0;
}

/* a part of the lobby's seed (NP_SEED_PART) taken in: 1 kept (in order, the seed that was asked for), 0 passed over.
   *got: the bytes taken so far; buf: size bytes of room */
static inline int nr_part_take(const NpSeedHead *h, const uint8_t *bytes, size_t n, uint32_t size, const uint8_t hash[32],
                               uint8_t *buf, uint32_t *got) {
    if (h->op != NP_SEED_PART || h->size != size || memcmp(h->hash, hash, 32) || h->at != *got || !n || n > NP_SEED_PART_MOST ||
        n > size - *got)
        return 0;
    memcpy(buf + *got, bytes, n), *got += (uint32_t)n;
    return 1;
}

/* the next part of ours to send from *sent (NP_SEED_PUT): its head and bytes into out (cap bytes of room), its size; 0 when
   all of it is sent */
static inline size_t nr_part_put(const uint8_t *file, uint32_t size, const uint8_t hash[32], const char *name, uint32_t *sent,
                                 uint8_t *out, size_t cap) {
    if (*sent >= size || cap < sizeof(NpSeedHead) + 1) return 0;
    uint32_t n = size - *sent;
    if (n > NP_SEED_PART_MOST) n = NP_SEED_PART_MOST;
    if (n > cap - sizeof(NpSeedHead)) n = (uint32_t)(cap - sizeof(NpSeedHead));
    NpSeedHead h;
    memset(&h, 0, sizeof h);
    h.op = NP_SEED_PUT, h.size = size, h.at = *sent;
    memcpy(h.hash, hash, 32);
    const size_t nl = strlen(name);
    memcpy(h.name, name, nl < NP_NAME ? nl : NP_NAME - 1);
    memcpy(out, &h, sizeof h), memcpy(out + sizeof h, file + *sent, n);
    *sent += n;
    return sizeof h + n;
}

/* the ask for the part of the lobby's seed from got (NP_SEED_GET) into out: its size */
static inline size_t nr_part_get(uint32_t size, const uint8_t hash[32], uint32_t got, uint8_t *out) {
    NpSeedHead h;
    memset(&h, 0, sizeof h);
    h.op = NP_SEED_GET, h.size = size, h.at = got;
    memcpy(h.hash, hash, 32);
    memcpy(out, &h, sizeof h);
    return sizeof h;
}

/* whether a folder name in the mods folder is a seed the launcher made, on: "~Randomizer <seed>" or "Randomizer <seed>" (a
   leading "-" or "_" is off: host/mods.c) */
static inline int nr_seed_folder(const char *name) {
    if (*name == '~') name++;
    return !strncmp(name, "Randomizer ", 11) && name[11];
}
