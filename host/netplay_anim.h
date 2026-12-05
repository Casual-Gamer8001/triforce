/* ((Triforce) NetPlay) A player's animation as what drives Link's AS (host/netplay_puppet.c): each slot's command and the AS
   blackboard's values, by position (every game has the same ASB, so the same layout); its counts from the ASB's blackboard
   section. Made on the game's thread from our Link, sent by host/netplay.c as NP_ANIM (only what changed), kept for each
   other player and put on their puppet */
#ifndef NETPLAY_ANIM_H
#define NETPLAY_ANIM_H

#include <stdint.h>
#include <string.h>

#define NA_SLOTS 16
#define NA_CMD 48
#define NA_INTS 64
#define NA_FLOATS 128
#define NA_BOOLS 128
#define NA_STRS 8
#define NA_STR 48

typedef struct {
    int valid, age;
    int n_ints, n_floats, n_bools, n_strs, has_vec;
    char cmd[NA_SLOTS][NA_CMD];
    int32_t ints[NA_INTS];
    float floats[NA_FLOATS];
    uint8_t bools[NA_BOOLS];
    float vec[3];
    char strs[NA_STRS][NA_STR];
} NetAnim;

/* NP_ANIM's payload: u8 flags (1 whole), u8 age, u8 counts (ints, floats, bools, strings, vector), then u8 n and {u8 slot, u8
   len, name} for commands, u8 n and {u8 index, i32} for ints, the same with f32 for floats, u8 for bools, {u8 len, text} after
   the index for strings, and u8 has-vector then 3 f32. A part not sent is as it was; a whole one sets everything */
static inline size_t na_encode(const NetAnim *now, const NetAnim *was, int whole, uint8_t *out, size_t cap) {
    size_t n = 0;
#define NA_PUT(p, len) do { if (n + (len) > cap) return 0; memcpy(out + n, (p), (len)); n += (len); } while (0)
#define NA_U8(v) do { const uint8_t _b = (uint8_t)(v); NA_PUT(&_b, 1); } while (0)
    NA_U8(whole ? 1 : 0);
    NA_U8(now->age);
    NA_U8(now->n_ints);
    NA_U8(now->n_floats);
    NA_U8(now->n_bools);
    NA_U8(now->n_strs);
    NA_U8(now->has_vec);
    size_t at = n;
    int k = 0;
    NA_U8(0);
    for (int i = 0; i < NA_SLOTS; i++)
        if (whole || strcmp(now->cmd[i], was->cmd[i])) {
            const size_t l = strlen(now->cmd[i]);
            NA_U8(i);
            NA_U8(l);
            NA_PUT(now->cmd[i], l);
            k++;
        }
    out[at] = (uint8_t)k;
#define NA_ARRAY(arr, count, size)                                                                                             \
    at = n, k = 0;                                                                                                             \
    NA_U8(0);                                                                                                                  \
    for (int i = 0; i < now->count; i++)                                                                                       \
        if (whole || memcmp(&now->arr[i], &was->arr[i], size)) {                                                                \
            NA_U8(i);                                                                                                          \
            NA_PUT(&now->arr[i], size);                                                                                        \
            k++;                                                                                                               \
        }                                                                                                                      \
    out[at] = (uint8_t)k;
    NA_ARRAY(ints, n_ints, 4)
    NA_ARRAY(floats, n_floats, 4)
    NA_ARRAY(bools, n_bools, 1)
#undef NA_ARRAY
    at = n, k = 0;
    NA_U8(0);
    for (int i = 0; i < now->n_strs; i++)
        if (whole || strcmp(now->strs[i], was->strs[i])) {
            const size_t l = strlen(now->strs[i]);
            NA_U8(i);
            NA_U8(l);
            NA_PUT(now->strs[i], l);
            k++;
        }
    out[at] = (uint8_t)k;
    const int vec = now->has_vec && (whole || memcmp(now->vec, was->vec, sizeof now->vec));
    NA_U8(vec);
    if (vec) NA_PUT(now->vec, sizeof now->vec);
#undef NA_U8
#undef NA_PUT
    return n;
}

/* a received payload applied to a player's state: 0 malformed */
static inline int na_decode(NetAnim *st, const uint8_t *p, size_t n) {
    size_t at = 0;
#define NA_GET(dst, len) do { if (at + (len) > n) return 0; memcpy((dst), p + at, (len)); at += (len); } while (0)
    uint8_t h[7];
    NA_GET(h, 7);
    if (h[2] > NA_INTS || h[3] > NA_FLOATS || h[4] > NA_BOOLS || h[5] > NA_STRS) return 0;
    if (h[0] & 1) memset(st, 0, sizeof *st);
    st->age = h[1], st->n_ints = h[2], st->n_floats = h[3], st->n_bools = h[4], st->n_strs = h[5], st->has_vec = h[6] & 1;
    uint8_t k, i, l;
    NA_GET(&k, 1);
    while (k--) {
        NA_GET(&i, 1);
        NA_GET(&l, 1);
        if (i >= NA_SLOTS || l >= NA_CMD) return 0;
        NA_GET(st->cmd[i], l);
        st->cmd[i][l] = 0;
    }
#define NA_ARRAY(arr, count, size)                                                                                             \
    NA_GET(&k, 1);                                                                                                             \
    while (k--) {                                                                                                              \
        NA_GET(&i, 1);                                                                                                         \
        if (i >= st->count) return 0;                                                                                          \
        NA_GET(&st->arr[i], size);                                                                                             \
    }
    NA_ARRAY(ints, n_ints, 4)
    NA_ARRAY(floats, n_floats, 4)
    NA_ARRAY(bools, n_bools, 1)
#undef NA_ARRAY
    NA_GET(&k, 1);
    while (k--) {
        NA_GET(&i, 1);
        NA_GET(&l, 1);
        if (i >= st->n_strs || l >= NA_STR) return 0;
        NA_GET(st->strs[i], l);
        st->strs[i][l] = 0;
    }
    NA_GET(&k, 1);
    if (k) NA_GET(st->vec, sizeof st->vec);
#undef NA_GET
    st->valid = 1;
    return at == n;
}

#endif
