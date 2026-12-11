/* ((Triforce, 12-03) issue #10, "Quick button taps are sometimes not registered") A quick press given to every read of one
   game frame. The pads are polled every 2 to 4 ms (host/pad_sdl.c, the XInput thread in host/nn_hid.c), but the game reads
   them only at its frames, twice in most of them, from jobs of its own (host/input_movie.c), and each read was given what
   was down at that moment. A press and its release that both fell between two frames never reached the game (a tap under
   50 ms at 20 fps, under 66 ms at 15: a Steam Deck in Kokiri Forest; or a press Steam Remote Play brings late), and one
   that only a frame's later read saw reached Link or not as that frame's race went.
   Each poll notes the buttons that went down (TapEdges). The game's first read of a frame takes those that no frame's
   first read has seen down since they went down, and every read of that frame is given them (TapFrame): a press let go
   before the frame is down through it, once; one a later read of the frame before saw is down on through this one, so the
   game sees one press from that read to this frame's end; only presses are noted, so a release is never held back.
   The frame is the game clock's (host/nn_vi.c hos_step_probe + 0xd58, as host/input_movie.c counts frames; it runs on in
   the pause menu, one read a frame there): a new value at a read begins one. With no clock each read takes. A clock that
   stands while the reads go on (TAP_STANDING_READS of them, TAP_FRAME_MAX_NS after the take) takes again, and then a
   press any read saw is the game's already. A press older than TAP_STALE_NS at its take is not given (the pads went
   unread for that long: the window behind another, a load), so nothing pressed elsewhere lands later. No OS dependencies. */
#pragma once
#include <stdint.h>
#include <string.h>

#define TAP_STALE_NS 1000000000LL      /* (a press not taken within this is not given: past a frame of 1 fps) */
#define TAP_FRAME_MAX_NS 150000000LL   /* (a standing clock's hold ends after this) */
#define TAP_STANDING_READS 3           /* (more reads than a frame of the game has: its clock stands) */

/* HOS_TAP_HOLD's value turns it off: 0, off, no, false. Not set (NULL), or anything else: on. (count: the presses no
   read sees are counted in the log and not given, the game's input as before: an A/B of what a PC loses) */
static inline int tap_hold_off(const char *v) {
    return v && (!strcmp(v, "0") || !strcmp(v, "off") || !strcmp(v, "no") || !strcmp(v, "false"));
}
static inline int tap_hold_count_only(const char *v) { return v && !strcmp(v, "count"); }

typedef struct {
    uint64_t previous;     /* the buttons down at the last poll (1 << HOS_PAD_*) */
    uint64_t pressed;      /* the buttons that went down since the last take */
    int64_t down_ns[64];   /* when each last went down */
} TapEdges;

/* a poll: down, the buttons down now */
static inline void tap_edges_poll(TapEdges *e, uint64_t down, int64_t now_ns) {
    uint64_t went = down & ~e->previous;
    e->pressed |= went;
    for (int k = 0; went; k++, went >>= 1)
        if (went & 1) e->down_ns[k] = now_ns;
    e->previous = down;
}

/* a take: the buttons that went down since the last take and that seen_ns (TapFrame's, tap_frame_seen) has not seen down
   since, the stale ones left out; none are kept */
static inline uint64_t tap_edges_take(TapEdges *e, int64_t now_ns, const int64_t seen_ns[64]) {
    uint64_t taken = 0;
    for (int k = 0; k < 64; k++)
        if ((e->pressed >> k & 1) && now_ns - e->down_ns[k] <= TAP_STALE_NS && seen_ns[k] < e->down_ns[k])
            taken |= 1ULL << k;
    e->pressed = 0;
    return taken;
}

typedef struct {
    double clock;              /* the frame the hold is for, by the game clock (-1: none yet) */
    int64_t taken_ns;          /* when it was taken */
    uint64_t hold;             /* what every read of that frame is given */
    unsigned reads;            /* the reads since the take */
    int64_t seen_first_ns[64]; /* the last frame's first read that found each button down on the pads */
    int64_t seen_any_ns[64];   /* the last read that did */
} TapFrame;

/* whether a read begins a frame: clock, the game clock at the read (negative: not known) */
static inline int tap_frame_begins(const TapFrame *f, double clock, int64_t now_ns) {
    if (clock < 0 || clock != f->clock) return 1;
    return f->reads >= TAP_STANDING_READS && now_ns - f->taken_ns >= TAP_FRAME_MAX_NS;
}

/* the sightings a take goes by: a new frame of the clock, its first reads' (a game job may read the first alone); a
   clock that stands, every read's */
static inline const int64_t *tap_frame_seen(const TapFrame *f, double clock) {
    return clock >= 0 && clock == f->clock ? f->seen_any_ns : f->seen_first_ns;
}

/* a frame begins: taken, what the pads' takes gave (tap_edges_take with tap_frame_seen); down, what the pads have down at
   this, its first read */
static inline void tap_frame_take(TapFrame *f, double clock, int64_t now_ns, uint64_t taken, uint64_t down) {
    f->clock = clock;
    f->taken_ns = now_ns;
    f->hold = taken;
    f->reads = 0;
    for (int k = 0; down; k++, down >>= 1)
        if (down & 1) f->seen_first_ns[k] = now_ns;
}

/* every read, after the take when it began a frame: down, what the pads have down now. Returns what the read is given
   beside it */
static inline uint64_t tap_frame_read(TapFrame *f, int64_t now_ns, uint64_t down) {
    f->reads++;
    for (int k = 0; down; k++, down >>= 1)
        if (down & 1) f->seen_any_ns[k] = now_ns;
    return f->hold;
}

/* The log's count of them: the presses a frame's take found let go already. The first is told at once, then what came
   since at most every TAP_SAY_NS; asked at every take, so a count waiting is told without a new press. Returns how many
   to tell now (0: nothing), its total in all. */
#define TAP_SAY_NS 10000000000LL
typedef struct { unsigned total, since; int64_t said_ns; } TapCount;
static inline unsigned tap_count(TapCount *c, uint64_t gone, int64_t now_ns) {
    for (; gone; gone &= gone - 1) c->total++, c->since++;
    if (!c->since || (c->said_ns && now_ns - c->said_ns < TAP_SAY_NS)) return 0;
    const unsigned n = c->since;
    c->since = 0;
    c->said_ns = now_ns;
    return n;
}
