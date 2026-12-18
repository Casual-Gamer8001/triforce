/* SPDX-License-Identifier: GPL-3.0-or-later
   ((Triforce) NetPlay, the enemies' rules) The rules of a map's shared enemies (host/netplay_mobs_sync.c), with no game
   memory and no system call: host/netplay_mobs.c reads the game and does what they say, host/netplay.c carries the events
   (netplay_proto.h NP_EV_OBJ_*), tests/test_netplay_mobs.py drives them alone (time is given, in ns). Ported from
   Squadala's co-op mod (github.com/daurosk/oot-remake-multiplayer, lichii/hook/coop_objects_sync.{h,cpp}; GPL-3.0-or-later).
   The bosses (HOS_NETPLAY_BOSSES=1: NpmSync.bosses) by host/netplay_bosses.h, tests/test_netplay_bosses.py.

   Indexes into o[] hold until the next npm_walk_end or npm_event (an enemy forgotten takes the last one's place). */
#ifndef NETPLAY_MOBS_SYNC_H
#define NETPLAY_MOBS_SYNC_H

#include <stddef.h>
#include <stdint.h>
#include "netplay_proto.h"
#include "netplay_bosses.h"

#define NPM_MOST 512        /* (a map's enemies followed at most) */
#define NPM_HELD_MOST 64    /* (copies held at most: the hold table's room) */
#define NPM_KEEP 8          /* (samples kept a copy: the two around the moment shown are among them) */
#define NPM_OUT_MOST 64     /* (a step's entries of each kind, and its game work, at most: the rest waits for the next) */
#define NPM_RECORD 38       /* (a hit record's words: the Life's +0x240) */
#define NPM_TAKEN 34        /* (the copy the Life step keeps of the record it took last: +0x1b20, the record's +0x250 on) */
#define NPM_NAME 48
#define NPM_NOTES 32
#define NPM_NOTE 256
#define NPM_HERE_MOST ((NP_MAX_PAYLOAD - 3 - sizeof(NpObjs)) / sizeof(NpObj))   /* (one HERE: NP_OBJS_MOST(NP_EV_OBJ_HERE)) */
#define NPM_SAMPLE_SIZE (sizeof(NpObj) + sizeof(NpObjPose))
#define NPM_REMOVE_SIZE (sizeof(NpObj) + sizeof(NpObjWhere))
#define NPM_DAMAGE_SIZE (sizeof(NpObj) + sizeof(NpObjHit))

/* (Squadala's coop_objects_sync.h timings) */
#define NPM_SAMPLE_NS 50000000LL       /* (an owner's samples: 20 a second while it changes) */
#define NPM_STILL_NS 1000000000LL      /* (once a second while still) */
#define NPM_HERE_NS 2000000000LL       /* (HERE again every 2 s) */
#define NPM_HERE_GAP_NS 500000000LL    /* (and on a change of what it lists, twice a second at most: a status change at once) */
#define NPM_DAMAGE_NS 100000000LL      /* (our hits on a copy summed 100 ms) */
#define NPM_BEHIND_NS 100000000LL      /* (a copy shows its owner 100 ms late) */
#define NPM_AHEAD_NS 150000000LL       /* (past its last sample, carried on 150 ms at most) */
#define NPM_STALE_NS 2500000000LL      /* (no sample 2.5 s: let go) */
#define NPM_SPREAD_NS 20000000LL       /* (samples that came together taken 20 ms apart) */
#define NPM_HURT_NS 400000000LL        /* (a replayed hit waits 400 ms for its Life step; then asked again) */
#define NPM_HURT_KEEP_NS 1400000000LL  /* (a replayed hit's fall still told from ours that long) */
#define NPM_OURS_NS 1000000000LL       /* (a hit of ours in flight 1 s after its DAMAGE: no raise meanwhile) */
#define NPM_RAISE_NS 1000000000LL      /* (a copy's life written up once a second at most) */
#define NPM_DEAD_NS 3000000000LL       /* (a copy its owner saw die, still here 3 s on: deleted) */
#define NPM_AWAY_NS 2000000000LL       /* (off the walk alive, owned, no delete asked: listed 2 s more) */
#define NPM_GONE_NS 1000000000LL       /* (a delete asked within this: gone at its first miss) */
#define NPM_FIGHT_NS 12000000000LL     /* (a fight: 12 s from its last sign) */
#define NPM_HANDED_NS 2000000000LL     /* (a DAMAGE of ours that crossed a hand-over comes back within 2 s) */
#define NPM_KILLED_NS 5000000000LL     /* (a copy killed here: sent again while its owner shows life, 5 s) */
#define NPM_RESEND_MOST 2
#define NPM_REACT_NS 700000000LL       /* (a copy's own reaction to a replayed hit: the owner's animation of then waits) */
#define NPM_STUN_NS 2000000000LL       /* (a copy's own stun said to its owner (a DAMAGE of 0) once in this at most) */
#define NPM_STUN_SHOW_NS 500000000LL   /* (a boss's own stun shown over its owner's animation this long: Squadala's BossStunPasses) */
#define NPM_MISSED 2                   /* (walks in a row that miss it: off the walk) */
#define NPM_FRAME_SLACK 3.0f           /* (frames a copy's play may be off its owner's) */
#define NPM_START_WINDOW 20.0f         /* (a playing frame is a place in its animation only near its start) */
#define NPM_SET_COPIES 32              /* (the others' set enemies a map's copies are made of at most) */
#define NPM_SET_AWAY_NS 30000000000LL  /* (one of our set off our walk (asleep, its room unloaded): listed 30 s more, not 2) */

enum { NPM_NONE, NPM_OWNER, NPM_COPY };   /* (our role: no owner known, ours, another's) */

/* (Amber, 12-11: in a dungeon each player has a set of its enemies of their own, synced to everyone: kind 1 on the network, its
   maker the player, its key the placement's. Kept here under a key of its own for each maker, so one placement's enemies of
   two sets are two enemies; 0 shared, as before) */
static inline uint64_t npm_set_key(uint64_t key, uint8_t maker) { return maker ? key ^ (0x9e3779b97f4a7c15ULL * (uint64_t)maker) : key; }

/* what the game side read of an enemy */
typedef struct {
    float pos[3], rows[9];        /* (+0x31c, the rotation's rows +0x328) */
    uint32_t state;               /* (+0x2c: 4 present, 6 asleep) */
    int has_life;
    int32_t life, most;
    char anim[NPM_NAME];          /* (AS slot 0's command, "" none) */
    float frame, rate;            /* (its playing frame +0x10c, its rate +0xd4) */
    int has_print;
    uint64_t print;               /* (the fingerprint of the copy its Life step keeps of the record it took last) */
    uint32_t record[NPM_RECORD];  /* (the hit record its Life holds, words 0, 1 and 3 zeroed: this game's own) */
    int has_taken;
    uint32_t taken[NPM_TAKEN];    /* (that copy itself: told from our replay's word by word, HOS_NETPLAY_MOB_PROBE) */
    int counted;                  /* (a locked room's Obj_EnemyCounter counts it: host/netplay_mob_counted.h) */
    uint8_t maker;                /* (a set's (a dungeon's): its maker, we for ours; 0 shared) */
    uint64_t placed;              /* (and its placement's key, its key on the network) */
} NpmRead;

typedef struct {   /* a copy's sample kept */
    int64_t t;     /* (when it is taken to be: its coming, spread NPM_SPREAD_NS from the one before) */
    float pos[3], rot[4], vel[3];
} NpmSample;

typedef struct {
    uint64_t key, actor;
    char name[NPM_NAME];
    int seen, missed;                    /* (in this walk; walks in a row that missed it) */
    int64_t away_until, deleted_at;      /* (off the walk, still listed until; a delete the game asked for it) */
    NpmRead r;                           /* (as last read) */
    int has_read, ever_alive;            /* (ever_alive: its life read above 0 once: a fall to 0 is a death) */
    int64_t read_at, fight_until;
    float vel[3];
    uint64_t print_was;
    int print_known;
    /* ownership */
    int owner_known, role;
    uint8_t owner;
    uint16_t epoch;
    /* ours: samples, asks, hits given to us */
    int sent_once;
    int64_t sent_at;
    uint32_t seq;
    NpObjPose sent;
    int ask_due;
    uint16_t ask_epoch;
    int32_t dmg_in;                      /* (DAMAGE given to us, not replayed yet) */
    uint8_t dmg_from;
    int dmg_has_record;
    uint32_t dmg_record[NPM_RECORD];
    int handed_took;                     /* (took a lower life at a hand-over: a hit of ours that crossed it comes back) */
    int64_t handed_until;
    int has_state;                       /* (a STATE given us for an epoch: its OWNER makes it ours) */
    uint16_t state_epoch;
    NpObjPose state;
    /* a copy's: its owner's samples */
    NpmSample rx[NPM_KEEP];
    int rx_n, rx_real;                   /* (rx_real: one of its owner's taken, not only where it stood at a hand-over) */
    NpObjPose rx_last;
    int64_t rx_at;
    int has_owner_life;
    int32_t owner_life;
    int showing;
    int64_t react_until;
    char react_anim[NPM_NAME];
    /* a hit replayed by us, waiting for its fall */
    int32_t hurt_left, hurt_target;
    int64_t hurt_until, hurt_keep;
    uint64_t our_print;
    int has_our_copy;
    uint32_t our_copy[NPM_TAKEN];        /* (the copy its step keeps once it took our replay: npm_life_copy) */
    int64_t raised_at;
    /* our hits on a copy */
    int32_t hit_sum;
    int64_t hit_since, record_at, ours_until, killed_at;
    int hit_has_record, resent;
    uint32_t hit_record[NPM_RECORD];
    uint32_t seen_record[NPM_RECORD];
    int64_t stun_at;                     /* (our copy's own stun last said to its owner: a DAMAGE of 0) */
    int stun_due;
    char own_anim[NPM_NAME];             /* (our copy's own slot 0 as last seen each frame: a stun's start told from its going on) */
    int own_stun;                        /* (in a stun its game began on its own, since own_stun_at) */
    int64_t own_stun_at;
    /* deaths */
    int64_t dead_at;                     /* (its owner said it died: killed here, deleted NPM_DEAD_NS on) */
    int dead_said, dead_due, delete_asked;
    int before_came;                     /* (that word came before any owner or sample of it: killed before we came, taken away) */
    int counted;                         /* (a locked room counts it, as last read: killed before we came, it is still killed) */
    /* a set's (a dungeon's, kind 1): its maker (we for ours), its placement's key; another's: a copy of ours to make (want, until
       the game side walks one), and to take away once its maker's set left (gone_due) */
    uint8_t maker;
    uint64_t placed;
    int want, gone_due;
    /* a boss's (NpmSync.bosses: host/netplay_bosses.h) */
    int boss;                            /* (npb_kind: NPB_ROOT a boss, NPB_PART a part its game made as it loaded; NPB_NONE) */
    uint64_t root, root_sent;            /* (the root it follows, as the last walk grouped it, and as GROUP said it last: 0 none) */
    uint8_t group_flags;                 /* (NP_GROUP_* with that root) */
    int kill_given, held_said;           /* (its owner's death given through its game once; its delete held, noted once) */
} NpmObj;

typedef struct {
    uint32_t scene;
    unsigned variant;
    uint8_t self;
    int verbose;                         /* (every change of owner noted too: HOS_NETPLAY_MOB_PROBE) */
    int bosses;                          /* (HOS_NETPLAY_BOSSES=1: the bosses and their parts followed and grouped, GROUP sent) */
    int n;
    NpmObj o[NPM_MOST];
    int walked;                          /* (a walk ended since the last step: HERE looked at) */
    NpObj here_sent[NPM_HERE_MOST];
    int n_here_sent, here_once;
    uint8_t status_sent;
    int64_t here_at;
    char notes[NPM_NOTES][NPM_NOTE];
    int n_notes;
    struct {
        unsigned samples, states, removes, damages, damages_in, replays, raises, kills, deletes, takeovers, stale, heres, stuns, cuts;
    } counts;
} NpmSync;

/* a change of an enemy's life the game side makes */
typedef struct {
    uint64_t key, actor;
    int raise;                     /* (0: a hit replayed through its game, of amount; 1: its life written up to amount) */
    int32_t amount;
    int lethal;
    uint8_t hitter;                /* (whose hit: their puppet named as its attacker when known and not lethal; 0 none) */
    int has_record;
    uint32_t record[NPM_RECORD];   /* (the hitter's game's record: its hit kind and strength replayed) */
} NpmLife;
typedef struct {
    uint64_t key, actor;
} NpmActor;

/* a step's work: the events to send, and the game side's */
typedef struct {
    int here;                      /* (1: send the list now) */
    uint8_t status;
    int n_here;
    NpObj here_e[NPM_HERE_MOST];
    int n_group;                   /* (GROUP, right after that HERE: each listed boss part's root; 0 none) */
    NpObjGroup group_e[NPB_MOST];
    int n_samples, n_states, n_removes, n_damages, n_life, n_deletes;
    uint8_t samples[NPM_MOST][NPM_SAMPLE_SIZE];
    uint8_t states[NPM_OUT_MOST][NPM_SAMPLE_SIZE];
    uint8_t removes[NPM_OUT_MOST][NPM_REMOVE_SIZE];
    uint8_t damages[NPM_OUT_MOST][NPM_DAMAGE_SIZE];
    NpmLife life[NPM_OUT_MOST];
    NpmActor deletes[NPM_OUT_MOST];
    char boss_died[48];            /* ((Triforce) a boss of ours (NPB_ROOT) died this step: its actor's name; "" none */
} NpmOut;

/* a copy shown this frame: placed, played and held */
typedef struct {
    uint64_t key, actor;
    float pos[3], rows[9];
    char anim[NPM_NAME];           /* ("" none to play) */
    float frame, rate;
} NpmShow;
typedef struct {
    int n_show, n_release;
    NpmShow show[NPM_MOST];
    NpmActor release[NPM_MOST];    /* (no longer shown: its warp bit cleared once) */
} NpmFrame;

void npm_reset(NpmSync *s, uint32_t scene, unsigned variant, uint8_t self);
int npm_find(const NpmSync *s, uint64_t key);
/* the walk (4 times a second): begun, each enemy seen with its read (its index; -1 not followed), ended */
void npm_walk_begin(NpmSync *s);
int npm_walk_seen(NpmSync *s, uint64_t key, uint64_t actor, const char *name, const NpmRead *r, int64_t now);
void npm_walk_end(NpmSync *s, int64_t now);
/* the game asked to delete that actor (hook D) */
void npm_deleted(NpmSync *s, uint64_t actor, int64_t now);
/* one we own or copy read between walks */
void npm_read(NpmSync *s, int i, const NpmRead *r, int64_t now);
/* an enemies' event from the network (sender: its player, NP_SERVER_ID the server's), its count entries */
void npm_event(NpmSync *s, uint8_t sender, unsigned kind, unsigned count, const void *entries, int64_t now);
/* the step (20 times a second): what to send and what the game side does (act 0: nothing in the game now, the pause menu
   or an event: no life changed, nothing deleted; status: ours, NP_PLAYER_*) */
void npm_tick(NpmSync *s, int64_t now, uint8_t status, int act, NpmOut *out);
/* a life change written (ok) or not: a replay's copy fingerprint, which tells its take from our own game's hits */
void npm_life_done(NpmSync *s, uint64_t key, int ok, uint64_t print, int64_t now);
/* (after npm_life_done ok) the copy its step keeps once it took that replay, word by word: a take the game changed a place
   of is still told ours, and the probe says which words differed */
void npm_life_copy(NpmSync *s, uint64_t key, const uint32_t copy[NPM_TAKEN]);
/* the frame: the copies shown, and those let go */
void npm_frame(NpmSync *s, int64_t now, NpmFrame *f);
/* the others' set enemies a copy of ours is to be made of (a dungeon's: told us by the server, a sample of it within
   NPM_STALE_NS, none walked now): each one's key, its placement's, its maker and where its maker's is; at most cap, how many */
typedef struct {
    uint64_t key, placed;
    uint8_t maker;
    float pos[3];
} NpmWant;
int npm_wants(const NpmSync *s, int64_t now, NpmWant *out, int cap);
/* our copy of another's set enemy gone from our game but not by its death (its room unloaded for us, or taken away by us): one
   to make again when it is near us once more */
void npm_set_lost(NpmSync *s, uint64_t key);
/* every copy shown let go (their keys and actors into out, at most cap; how many) */
int npm_release_all(NpmSync *s, NpmActor *out, int cap);
/* the bosses' and their parts' copies whose Life the Life step's hooks hold (host/netplay_mobs_hooks.c S, P and R): each with
   its actor, die[i] 1 once its owner's died (its death given through its own step, past its stops and its revive); at most cap,
   how many */
int npm_lives(const NpmSync *s, NpmActor *out, uint8_t *die, int cap);
/* what the Life step's hook S cut off a held copy's sums (a hit of ours that would have killed it here): ours, for its owner */
void npm_life_cut(NpmSync *s, uint64_t key, int32_t amount, int64_t now);
/* a copy's own animation as read before the owner's is put back on it (each frame it is shown): 1 while the owner's is not to be
   put over it (a boss's own stun, NPM_STUN_SHOW_NS from its start; a boss's own intro, as long as it plays). A stun is the copy's
   own only when it begins while the owner's enemy is in none (one it began as the owner's is not, nor while it still plays after
   the owner's ended: Squadala's TakeOwnStuns); at its start it is said to its owner as a DAMAGE of 0 (once in NPM_STUN_NS at
   most). A boss's own intro (an event's animation, npm_event_anim) begun while its owner's boss still waits for its fight
   (npm_wait_anim) is said the same way: our game woke it, so the server hands it to us, as to a stunner */
int npm_own_anim(NpmSync *s, uint64_t key, const char *anim, int64_t now);
/* an animation a stun of a boss or its part (boss 1), or of a plain enemy (boss 0): Squadala's IsStunAnimation and
   IsPlainStunAnimation */
int npm_stun_anim(const char *name, int boss);
/* an animation an event plays on an actor (a cut's "C01-...", "C03_00-...", an AS file's "AS-...", any "Dm_..."), never one of
   its own moves ("CeilingMove", "Climb_All"); one a boss waits for its fight in (Gohma's "Sleep", "Pre_Battle_...") */
int npm_event_anim(const char *name);
int npm_wait_anim(const char *name);
/* (12-17) a copy's owner's slot 0 as its samples last said it ("" none taken yet) */
void npm_owner_anim(const NpmObj *o, char out[NPM_NAME]);
/* (12-17, Amber's #3) whether a boss copy whose owner's verbs come takes them now: once its owner's boss is in its fight (its
   animation neither a wait for it nor an event's), its own intro played here or not; with none of its owner's known, once its
   own intro played here (intro). So no intro of its own comes later in the fight, as one did the first time she climbed */
int npm_boss_follows(const char *owner, int intro);
/* whether a copy not following yet is shown its boss's intro movie now: its owner's boss plays its intro (an event's
   animation), the copy played none of its own here, and our Link is in the boss's room (in_room: past its door) */
int npm_boss_movie_due(const char *owner, int intro, int ready, int in_room);
/* the notes since the last take, for the log (how many; cleared) */
int npm_take_notes(NpmSync *s, char (*out)[NPM_NOTE], int cap);

/* the frame of an animation age ns past a sample's frame at rate (30 a second), never below 0 */
float npm_frame_after(float frame, float rate, int64_t age);
/* an animation name the owner's LOD stand-in or a hide (Squadala: never put on a copy) */
int npm_lod_or_hide(const char *name);

#endif
