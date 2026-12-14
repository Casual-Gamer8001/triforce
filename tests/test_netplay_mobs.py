"""NetPlay's enemies: a map's placed enemies shared as Squadala's co-op mod shares them, one owner each (host/netplay_mobs_sync.c
the rules, host/netplay_mobs.c the game, host/netplay_mobs_hooks.c the hooks' host side, nx2/oot_enemies.py the hooks,
host/netplay.c the network; no game).

The rules touch no game memory, so a C harness builds host/netplay_mobs_sync.c alone and drives two games' rules by the
clock it gives:
- the owner samples its enemy 20 times a second while it moves, once a second while still, at once when its life changes;
- a copy follows its owner's samples 100 ms late (between the two around then), carried on by the velocity 150 ms at most,
  let go 2.5 s after the last (its warp bit cleared once); the owner's LOD stand-in and hides are not played on it;
- a fall of a copy's life that is not our replay is our hit: summed 100 ms, then DAMAGE with the record its Life took; the
  copy's life is lowered at once to its owner's (a hit replayed, one at a time, asked again when not taken in 400 ms) and
  raised only with no hit of ours in flight; a kill of ours its owner still shows alive is sent again, twice at most;
- REMOVE dead kills a copy (the lethal hit replayed), deletes it 3 s on, lists it no more; nothing in the pause menu;
- older epochs are dropped (OWNER, SAMPLE, REMOVE; u16 wrapping), SAMPLE only from the owner, OWNER/ASK/STATE only from
  the server; an ASK gets a STATE at once (with the hits given us in its life); a hand-over switches the roles (the new
  owner lowers to the STATE's life, the old owner's enemy is a copy where it stands; our hit back from the server taken);
- HERE on a change (twice a second at most, our status at once) and every 2 s; one off the walk twice is away (listed 2 s
  more) when owned and alive, gone at once when the game asked to delete it, gone when nobody's; with no OWNER (an old
  server) nothing is sent but HERE.
A second harness builds nx2/oot_enemies.py's two C texts against host/netplay_mobs_hooks.c: the hold changes the calc bits
of a held BSA component only, lets go when no frame head publishes it, and the delete ring keeps what it is asked, the
newest 4096 at most. nx2/oot_enemies.py's install is run on a stand-in image (the words checked, the build id). The rest is
read from the source: the walk, the game calls, the hit replay's template and write order, the network's queues, filters,
order (a death said before the HERE that drops it) and byte rate, the frame head's wiring, the lift's.

    python -I -B tests/test_netplay_mobs.py [--cc gcc]
"""
import argparse
import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

RUN_ALL_ARGS = ["--cc", "gcc"]

ROOT = Path(__file__).resolve().parents[1]
HOST = ROOT / "host"
sys.path.insert(0, str(ROOT / "nx2"))
import oot_enemies  # noqa: E402

# (Squadala's coop_hit_replay.h kHitTemplate: the Kokiri Sword hit a ReDead took, the Life's +0x240..+0x2d8)
HIT_TEMPLATE = [
    0x472d7288, 0x00000021, 0x000000b9, 0x00000001, 0x00060001, 0x40040000, 0x00000014, 0x00000000,
    0x00220000, 0x00001000, 0x0000000a, 0x00000000, 0x00000200, 0x00000000, 0x00000000, 0xc21085f6,
    0x42c63e88, 0x40501269, 0x3e76ed80, 0xb3c00000, 0xbf787210, 0x40588db0, 0xc1129418, 0xc0cb90a0,
    0xc210600c, 0x42c45791, 0x409352f5, 0xbdcc4eb0, 0x3ecc555c, 0xc0d481b8, 0x000343ff, 0x00040000,
    0x00000004, 0x000000be, 0x00000002, 0x03000000, 0x03010102, 0x00030000,
]

RULES = r"""
#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include "netplay_mobs_sync.h"

static int failures;
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL %d: %s\n", __LINE__, #x); failures++; } } while (0)
#define MS 1000000LL
#define SCENE 0x51ce0001u
#define VARIANT 1u
#define K1 0x1111111111111111ULL
#define K2 0x2222222222222222ULL
#define K3 0x3333333333333333ULL
#define A1 0x1000000100ULL
#define A2 0x1000000200ULL
#define A3 0x1000000300ULL

static NpmSync own, cop;   /* (the owner's game, player 1; a copy's game, player 2) */
static NpmOut out;
static NpmFrame fr;

static NpmRead rd(float x, int32_t life, uint64_t print, const char *anim) {
    NpmRead r;
    memset(&r, 0, sizeof r);
    r.pos[0] = x, r.rows[0] = r.rows[4] = r.rows[8] = 1.0f, r.state = 4, r.has_life = 1, r.life = life, r.most = 10;
    snprintf(r.anim, sizeof r.anim, "%s", anim);
    r.rate = 1.0f, r.has_print = 1, r.print = print;
    return r;
}
static void event(NpmSync *s, uint8_t sender, unsigned kind, uint64_t key, uint16_t epoch, uint8_t who, const void *tail, size_t n,
                  long long now) {
    uint8_t e[sizeof(NpObj) + sizeof(NpObjHit)];
    NpObj o;
    memset(&o, 0, sizeof o);
    o.key = key, o.epoch = epoch, o.who = who;
    memcpy(e, &o, sizeof o);
    if (n) memcpy(e + sizeof o, tail, n);
    npm_event(s, sender, kind, 1, e, now);
}
static NpObjPose posed(float x, float vx, int32_t life, uint32_t seq, const char *anim, float frame) {
    NpObjPose p;
    memset(&p, 0, sizeof p);
    p.pos[0] = x, p.vel[0] = vx, p.rot[3] = 1.0f, p.life = life, p.most = 10, p.seq = seq, p.frame = frame, p.rate = 1.0f;
    p.anim_n = (uint8_t)strlen(anim), memcpy(p.anim, anim, p.anim_n);
    return p;
}
static void sample(NpmSync *s, uint8_t sender, uint64_t key, uint16_t epoch, float x, float vx, int32_t life, uint32_t seq,
                   const char *anim, float frame, long long now) {
    const NpObjPose p = posed(x, vx, life, seq, anim, frame);
    event(s, sender, NP_EV_OBJ_SAMPLE, key, epoch, 0, &p, sizeof p, now);
}
static void walk(NpmSync *s, int n, const uint64_t *keys, const uint64_t *actors, const NpmRead *r, long long now) {
    npm_walk_begin(s);
    for (int i = 0; i < n; i++) npm_walk_seen(s, keys[i], actors[i], "Enemy_Test", &r[i], now);
    npm_walk_end(s, now);
}
static void walk1(NpmSync *s, uint64_t key, uint64_t actor, NpmRead r, long long now) { walk(s, 1, &key, &actor, &r, now); }
static NpmObj *obj(NpmSync *s, uint64_t key) {
    const int i = npm_find(s, key);
    return i < 0 ? NULL : &s->o[i];
}
static void read1(NpmSync *s, uint64_t key, NpmRead r, long long now) { npm_read(s, npm_find(s, key), &r, now); }
static int listed(const NpmOut *o, uint64_t key) {
    for (int i = 0; i < o->n_here; i++)
        if (o->here_e[i].key == key) return 1;
    return 0;
}
static NpObj entry_of(const uint8_t *e) {
    NpObj o;
    memcpy(&o, e, sizeof o);
    return o;
}
static NpObjPose pose_of(const uint8_t *e) {
    NpObjPose p;
    memcpy(&p, e + sizeof(NpObj), sizeof p);
    return p;
}
static NpObjHit hit_of(const uint8_t *e) {
    NpObjHit h;
    memcpy(&h, e + sizeof(NpObj), sizeof h);
    return h;
}
static int near(float a, float b) { return fabsf(a - b) < 1e-3f; }
static int noted(NpmSync *s, const char *text) {   /* (a note since the last look holds text) */
    static char notes[NPM_NOTES][NPM_NOTE];
    const int n = npm_take_notes(s, notes, NPM_NOTES);
    int found = 0;
    for (int i = 0; i < n; i++) found |= strstr(notes[i], text) != NULL;
    return found;
}
static const NpmShow *shown(const NpmFrame *f, uint64_t key) {
    for (int i = 0; i < f->n_show; i++)
        if (f->show[i].key == key) return &f->show[i];
    return NULL;
}
static int released(const NpmFrame *f, uint64_t actor) {
    for (int i = 0; i < f->n_release; i++)
        if (f->release[i].actor == actor) return 1;
    return 0;
}
static void a_copy(long long now, int32_t life) {   /* (cop: K1 at x 0, a copy of player 1's at epoch 0, its first sample taken) */
    npm_reset(&cop, SCENE, VARIANT, 2);
    walk1(&cop, K1, A1, rd(0.0f, life, 100, "Wait"), now);
    event(&cop, NP_SERVER_ID, NP_EV_OBJ_OWNER, K1, 0, 1, NULL, 0, now);
    sample(&cop, 1, K1, 0, 0.0f, 0.0f, life, 1, "Wait", 0.0f, now);
}

static void owner_rates(void) {
    npm_reset(&own, SCENE, VARIANT, 1);
    walk1(&own, K1, A1, rd(0.0f, 10, 1, "Walk"), 0);
    npm_tick(&own, 0, 0, 1, &out);
    CHECK(out.here && out.n_here == 1 && out.here_e[0].key == K1 && (out.here_e[0].who & NP_OBJ_AWAKE) && out.status == 0);
    CHECK(out.n_samples == 0);   /* (nobody's yet: nothing but HERE) */
    event(&own, NP_SERVER_ID, NP_EV_OBJ_OWNER, K1, 0, 1, NULL, 0, 0);
    CHECK(obj(&own, K1)->role == NPM_OWNER);
    int moving = 0;
    uint32_t seq = 0;
    for (long long t = 50 * MS; t <= 2000 * MS; t += 50 * MS) {
        read1(&own, K1, rd((float)t / 1e9f * 2.0f, 10, 1, "Walk"), t);   /* (2 m/s) */
        npm_tick(&own, t, 0, 1, &out);
        moving += out.n_samples;
        if (out.n_samples) {
            const NpObjPose p = pose_of(out.samples[0]);
            CHECK(p.seq == seq + 1 && entry_of(out.samples[0]).key == K1 && entry_of(out.samples[0]).epoch == 0 && p.life == 10 &&
                  p.anim_n == 4 && !memcmp(p.anim, "Walk", 4) && near(p.rot[3], 1.0f));
            CHECK(t < 100 * MS || near(p.vel[0], 2.0f));
            seq = p.seq;
        }
    }
    CHECK(moving == 40);   /* (20 a second while it moves) */
    int still = 0;
    for (long long t = 2050 * MS; t <= 4000 * MS; t += 50 * MS) {
        read1(&own, K1, rd(4.0f, 10, 1, "Walk"), t);
        npm_tick(&own, t, 0, 1, &out);
        still += out.n_samples;
    }
    CHECK(still == 2);   /* (once a second while still) */
    read1(&own, K1, rd(4.0f, 9, 2, "Walk"), 4050 * MS);
    npm_tick(&own, 4050 * MS, 0, 1, &out);
    CHECK(out.n_samples == 1 && pose_of(out.samples[0]).life == 9 && (pose_of(out.samples[0]).state & NP_OBJ_STATE_FIGHT));
    read1(&own, K1, rd(4.0f, 9, 2, "Attack"), 4075 * MS);
    npm_tick(&own, 4075 * MS, 0, 1, &out);
    CHECK(out.n_samples == 0);   /* (20 a second at most) */
    read1(&own, K1, rd(4.0f, 9, 2, "Attack"), 4100 * MS);
    npm_tick(&own, 4100 * MS, 0, 1, &out);
    CHECK(out.n_samples == 1 && !memcmp(pose_of(out.samples[0]).anim, "Attack", 6));   /* (another animation: a change) */
    read1(&own, K1, rd(4.0f, 0, 3, "Die"), 4150 * MS);   /* (its death here: said once, after its last sample) */
    npm_tick(&own, 4150 * MS, 0, 1, &out);
    CHECK(out.n_removes == 1 && entry_of(out.removes[0]).who == NP_REMOVE_DEAD && entry_of(out.removes[0]).key == K1);
    CHECK(out.n_samples == 1 && pose_of(out.samples[0]).life == 0);
    npm_tick(&own, 4200 * MS, 0, 1, &out);
    CHECK(out.n_removes == 0 && out.n_samples == 0 && !listed(&out, K1));
    /* (one first read at 0 never dies so: life 0 is not a death unless it fell there) */
    npm_reset(&own, SCENE, VARIANT, 1);
    walk1(&own, K2, A2, rd(0.0f, 0, 1, "Wait"), 0);
    event(&own, NP_SERVER_ID, NP_EV_OBJ_OWNER, K2, 0, 1, NULL, 0, 0);
    npm_tick(&own, 50 * MS, 0, 1, &out);
    CHECK(out.n_removes == 0 && out.n_samples == 1 && listed(&out, K2));
}

static void copy_follows(void) {
    npm_reset(&cop, SCENE, VARIANT, 2);
    walk1(&cop, K1, A1, rd(50.0f, 10, 1, "Wait"), 0);
    event(&cop, NP_SERVER_ID, NP_EV_OBJ_OWNER, K1, 0, 1, NULL, 0, 0);
    CHECK(obj(&cop, K1)->role == NPM_COPY);
    npm_frame(&cop, 10 * MS, &fr);
    CHECK(fr.n_show == 0);   /* (no sample yet: its own brain runs it) */
    for (int k = 0; k <= 10; k++) {
        const long long t = 1000 * MS + 50 * MS * k;
        sample(&cop, 1, K1, 0, 0.1f * (float)k, 2.0f, 10, (uint32_t)k + 1, "Run", 10.0f, t);
        npm_frame(&cop, t, &fr);
        const NpmShow *w = shown(&fr, K1);
        CHECK(w && w->actor == A1);
        if (w && k >= 2) CHECK(near(w->pos[0], 0.1f * (float)(k - 2)));   /* (100 ms late: two samples back) */
        npm_frame(&cop, t + 25 * MS, &fr);
        w = shown(&fr, K1);
        if (w && k >= 2) CHECK(near(w->pos[0], 0.1f * (float)(k - 2) + 0.05f));   /* (between the two around then) */
    }
    sample(&cop, 3, K1, 0, 99.0f, 0.0f, 10, 50, "Run", 10.0f, 1510 * MS);   /* (not its owner's: not taken) */
    sample(&cop, 1, K1, 0, 99.0f, 0.0f, 10, 5, "Run", 10.0f, 1510 * MS);    /* (an older seq: not taken) */
    npm_frame(&cop, 1500 * MS, &fr);
    const NpmShow *w = shown(&fr, K1);
    CHECK(w && near(w->pos[0], 0.8f) && !strcmp(w->anim, "Run") && near(w->frame, 7.0f) && near(w->rate, 1.0f));
    npm_frame(&cop, 1600 * MS, &fr);
    w = shown(&fr, K1);
    CHECK(w && near(w->pos[0], 1.0f) && near(w->frame, 10.0f));
    npm_frame(&cop, 1650 * MS, &fr);
    w = shown(&fr, K1);
    CHECK(w && near(w->pos[0], 1.1f) && near(w->frame, 11.5f));   /* (carried on by its velocity) */
    npm_frame(&cop, 1900 * MS, &fr);
    w = shown(&fr, K1);
    CHECK(w && near(w->pos[0], 1.3f) && near(w->frame, 14.5f));   /* (150 ms at most) */
    CHECK(w && near(w->rows[0], 1.0f) && near(w->rows[4], 1.0f) && near(w->rows[8], 1.0f));
    npm_frame(&cop, 1500 * MS + NPM_STALE_NS, &fr);
    CHECK(shown(&fr, K1) && !released(&fr, A1));
    npm_frame(&cop, 1500 * MS + NPM_STALE_NS + 1, &fr);
    CHECK(!shown(&fr, K1) && released(&fr, A1));   /* (let go 2.5 s after its last sample: its warp bit cleared once) */
    npm_frame(&cop, 1500 * MS + NPM_STALE_NS + 2, &fr);
    CHECK(!released(&fr, A1));
    /* (turned: its rows; the owner's LOD stand-in and a hide are never played on a copy) */
    NpObjPose p = posed(1.0f, 0.0f, 10, 60, "Wait_ModelOnlyLOD", 0.0f);
    p.rot[1] = p.rot[3] = 0.70710678f;
    event(&cop, 1, NP_EV_OBJ_SAMPLE, K1, 0, 0, &p, sizeof p, 5000 * MS);
    npm_frame(&cop, 5000 * MS, &fr);
    w = shown(&fr, K1);
    CHECK(w && !w->anim[0] && near(w->rows[2], 1.0f) && near(w->rows[0], 0.0f) && near(w->rows[6], -1.0f));
    sample(&cop, 1, K1, 0, 1.0f, 0.0f, 10, 61, "Upside_Visible_Off_Spine6", 0.0f, 5050 * MS);
    npm_frame(&cop, 5050 * MS, &fr);
    CHECK(shown(&fr, K1) && !shown(&fr, K1)->anim[0]);
    CHECK(npm_lod_or_hide("Run_LOD") && !npm_lod_or_hide("_LOD") && !npm_lod_or_hide("Run") && !npm_lod_or_hide("InVisible_Off") &&
          npm_lod_or_hide("Visible_Off"));
    /* (a copy dying here is let go: its own death runs) */
    read1(&cop, K1, rd(1.0f, 0, 1, "Die"), 5100 * MS);
    npm_frame(&cop, 5100 * MS, &fr);
    CHECK(!shown(&fr, K1) && released(&fr, A1));
}

static void hits_to_damage(void) {
    a_copy(0, 10);
    NpmRead r = rd(0.0f, 9, 101, "Wait");   /* (our sword: its Life took a record of this game's) */
    for (int w = 0; w < NPM_RECORD; w++) r.record[w] = 0x100u + (uint32_t)w;
    const float place[3] = {1.5f, 2.5f, 3.5f};
    memcpy(&r.record[15], place, sizeof place);
    read1(&cop, K1, r, 50 * MS);
    npm_tick(&cop, 50 * MS, 0, 1, &out);
    CHECK(out.n_damages == 0);
    r.life = 8, r.print = 102;
    read1(&cop, K1, r, 100 * MS);
    npm_tick(&cop, 100 * MS, 0, 1, &out);
    CHECK(out.n_damages == 0);   /* (summed 100 ms from the first) */
    read1(&cop, K1, r, 150 * MS);
    npm_tick(&cop, 150 * MS, 0, 1, &out);
    CHECK(out.n_damages == 1);
    if (out.n_damages) {
        const NpObj e = entry_of(out.damages[0]);
        const NpObjHit h = hit_of(out.damages[0]);
        CHECK(e.key == K1 && e.epoch == 0 && e.kind == 0 && h.amount == 2 && near(h.at[0], 1.5f) && near(h.at[2], 3.5f) &&
              h.record[4] == 0x104u && h.record[36] == 0x124u);
    }
    for (long long t = 200 * MS; t <= 1100 * MS; t += 50 * MS) {   /* (its owner's life 10 still: no raise while ours is in flight) */
        sample(&cop, 1, K1, 0, 0.0f, 0.0f, 10, (uint32_t)(t / MS), "Wait", 0.0f, t);
        read1(&cop, K1, r, t);
        npm_tick(&cop, t, 0, 1, &out);
        CHECK(out.n_life == 0 && out.n_damages == 0);
    }
    sample(&cop, 1, K1, 0, 0.0f, 0.0f, 10, 1150, "Wait", 0.0f, 1150 * MS);
    read1(&cop, K1, r, 1150 * MS);
    npm_tick(&cop, 1150 * MS, 0, 1, &out);
    CHECK(out.n_life == 1 && out.life[0].raise && out.life[0].amount == 10 && out.life[0].key == K1 && out.life[0].actor == A1);
    r.life = 10;   /* (the game side wrote it up) */
    read1(&cop, K1, r, 1200 * MS);
    npm_tick(&cop, 1200 * MS, 0, 1, &out);
    CHECK(out.n_life == 0 && out.n_damages == 0);
    /* (its owner's lower: a hit replayed at once, one at a time; its fall is no hit of ours) */
    sample(&cop, 1, K1, 0, 0.0f, 0.0f, 7, 1250, "Hit", 0.0f, 1250 * MS);
    npm_tick(&cop, 1250 * MS, 0, 1, &out);
    CHECK(out.n_life == 1 && !out.life[0].raise && out.life[0].amount == 3 && !out.life[0].lethal && out.life[0].hitter == 1 &&
          !out.life[0].has_record);
    npm_life_done(&cop, K1, 1, 4242, 1250 * MS);
    sample(&cop, 1, K1, 0, 0.0f, 0.0f, 5, 1260, "Hit", 0.0f, 1260 * MS);
    npm_tick(&cop, 1275 * MS, 0, 1, &out);
    CHECK(out.n_life == 0);   /* (one in flight: the next waits) */
    r.life = 7, r.print = 4242;   /* (our replay taken) */
    read1(&cop, K1, r, 1300 * MS);
    npm_tick(&cop, 1300 * MS, 0, 1, &out);
    CHECK(out.n_life == 1 && out.life[0].amount == 2);
    npm_life_done(&cop, K1, 1, 4343, 1300 * MS);
    npm_tick(&cop, 1450 * MS, 0, 1, &out);
    CHECK(out.n_damages == 0 && obj(&cop, K1)->hit_sum == 0);
    npm_tick(&cop, 1700 * MS, 0, 1, &out);
    CHECK(out.n_life == 1 && out.life[0].amount == 2);   /* (not taken in 400 ms: asked again) */
    sample(&cop, 1, K1, 0, 0.0f, 0.0f, 0, 1800, "Die", 0.0f, 1800 * MS);
    npm_tick(&cop, 2150 * MS, 0, 1, &out);
    CHECK(out.n_life == 1 && out.life[0].amount == 7 && out.life[0].lethal);   /* (its owner's dead: lethal) */
}

static void kill_resent(void) {
    a_copy(0, 2);
    read1(&cop, K1, rd(0.0f, 0, 101, "Die"), 50 * MS);   /* (killed here by our hit) */
    int damages = 0, amount = 0;
    for (long long t = 50 * MS; t <= 6000 * MS; t += 50 * MS) {
        sample(&cop, 1, K1, 0, 0.0f, 0.0f, 2, (uint32_t)(10 + t / MS), "Wait", 0.0f, t);
        npm_tick(&cop, t, 0, 1, &out);
        damages += out.n_damages;
        for (int i = 0; i < out.n_damages; i++) amount += hit_of(out.damages[i]).amount;
        CHECK(out.n_life == 0);   /* (never lowered or raised: it is dead here) */
    }
    CHECK(damages == 1 + NPM_RESEND_MOST && amount == 2 * (1 + NPM_RESEND_MOST));   /* (its owner's still lives: sent again, twice) */
}

static void remove_dead(void) {
    a_copy(0, 10);
    NpObjWhere where;
    memset(&where, 0, sizeof where);
    event(&cop, 1, NP_EV_OBJ_REMOVE, K1, 0, NP_REMOVE_DEAD, &where, sizeof where, 100 * MS);
    CHECK(obj(&cop, K1)->role == NPM_NONE && obj(&cop, K1)->dead_at);
    npm_tick(&cop, 100 * MS, NP_PLAYER_PAUSED, 0, &out);
    CHECK(out.n_life == 0 && out.n_deletes == 0);   /* (the pause menu: nothing done in the game) */
    npm_tick(&cop, 150 * MS, 0, 1, &out);
    CHECK(out.n_life == 1 && out.life[0].lethal && out.life[0].amount == 10 && !out.life[0].raise);
    CHECK(out.here && !listed(&out, K1));   /* (the dead are not listed) */
    npm_life_done(&cop, K1, 1, 900, 150 * MS);
    npm_frame(&cop, 150 * MS, &fr);
    CHECK(!shown(&fr, K1));   /* (nobody's: let go, its own death runs) */
    walk1(&cop, K1, A1, rd(0.0f, 0, 900, "Die"), 200 * MS);
    int deletes = 0;
    for (long long t = 250 * MS; t <= 4000 * MS; t += 250 * MS) {
        walk1(&cop, K1, A1, rd(0.0f, 0, 900, "Die"), t);
        npm_tick(&cop, t, 0, 1, &out);
        CHECK(out.n_life == 0);
        if (out.n_deletes) CHECK(t >= 3100 * MS && out.deletes[0].key == K1 && out.deletes[0].actor == A1);
        deletes += out.n_deletes;
    }
    CHECK(deletes == 1);   /* (still here 3 s on: deleted, once) */
    /* (one killed before we came: the server's REMOVE, no owner or sample of it ever: taken away at once, no death of its own) */
    for (int sender = 0; sender < 2; sender++) {   /* (the server names its killer as the sender; from the server itself too) */
        npm_reset(&cop, SCENE, VARIANT, 2);
        walk1(&cop, K2, A2, rd(0.0f, 4, 1, "Wait"), 0);
        event(&cop, sender ? NP_SERVER_ID : 3, NP_EV_OBJ_REMOVE, K2, 0, NP_REMOVE_DEAD, &where, sizeof where, 50 * MS);
        CHECK(obj(&cop, K2)->before_came && obj(&cop, K2)->dead_at && noted(&cop, "taken away (killed before we came)"));
        npm_tick(&cop, 50 * MS, 0, 0, &out);
        CHECK(out.n_life == 0 && out.n_deletes == 0);   /* (an event plays: nothing done in the game yet) */
        CHECK(out.here && !listed(&out, K2));   /* (the dead are not listed) */
        npm_tick(&cop, 100 * MS, 0, 1, &out);
        CHECK(out.n_life == 0 && out.n_deletes == 1 && out.deletes[0].key == K2 && out.deletes[0].actor == A2);
        CHECK(noted(&cop, "was killed before we came"));
        int again = 0;
        for (long long t = 150 * MS; t <= 4000 * MS; t += 250 * MS) {
            walk1(&cop, K2, A2, rd(0.0f, 4, 1, "Wait"), t);   /* (its delete refused: still here, never killed nor asked again) */
            npm_tick(&cop, t, 0, 1, &out);
            again += out.n_deletes + out.n_life;
        }
        CHECK(again == 0);
    }
    /* (one killed before we came that a locked room counts: killed here too, its death replayed, so the counter counts it) */
    npm_reset(&cop, SCENE, VARIANT, 2);
    NpmRead counted_read = rd(0.0f, 4, 1, "Wait");
    counted_read.counted = 1;
    walk1(&cop, K2, A2, counted_read, 0);
    event(&cop, NP_SERVER_ID, NP_EV_OBJ_REMOVE, K2, 0, NP_REMOVE_DEAD, &where, sizeof where, 50 * MS);
    CHECK(!obj(&cop, K2)->before_came && obj(&cop, K2)->dead_at && noted(&cop, "a locked room counts it"));
    npm_tick(&cop, 100 * MS, 0, 1, &out);
    CHECK(out.n_life == 1 && out.life[0].lethal && out.life[0].amount == 4 && out.life[0].key == K2 && out.n_deletes == 0);
    /* (one we followed with an owner before its death: killed as before, even with no sample of it yet) */
    npm_reset(&cop, SCENE, VARIANT, 2);
    walk1(&cop, K2, A2, rd(0.0f, 4, 1, "Wait"), 0);
    event(&cop, NP_SERVER_ID, NP_EV_OBJ_OWNER, K2, 0, 1, NULL, 0, 0);
    event(&cop, 1, NP_EV_OBJ_REMOVE, K2, 0, NP_REMOVE_DEAD, &where, sizeof where, 50 * MS);
    npm_tick(&cop, 50 * MS, 0, 1, &out);
    CHECK(!obj(&cop, K2)->before_came && out.n_life == 1 && out.life[0].lethal && out.life[0].amount == 4 && out.n_deletes == 0);
}

static void stale_epochs(void) {
    npm_reset(&cop, SCENE, VARIANT, 2);
    walk1(&cop, K1, A1, rd(0.0f, 10, 1, "Wait"), 0);
    event(&cop, NP_SERVER_ID, NP_EV_OBJ_OWNER, K1, 3, 1, NULL, 0, 0);
    CHECK(obj(&cop, K1)->role == NPM_COPY && obj(&cop, K1)->epoch == 3);
    event(&cop, NP_SERVER_ID, NP_EV_OBJ_OWNER, K1, 2, 4, NULL, 0, 0);   /* (an older change, late) */
    CHECK(obj(&cop, K1)->owner == 1 && obj(&cop, K1)->epoch == 3 && cop.counts.stale == 1);
    event(&cop, 4, NP_EV_OBJ_OWNER, K1, 9, 4, NULL, 0, 0);   /* (not the server's) */
    CHECK(obj(&cop, K1)->owner == 1);
    sample(&cop, 1, K1, 2, 5.0f, 0.0f, 10, 1, "Wait", 0.0f, 10 * MS);   /* (an epoch before) */
    sample(&cop, 4, K1, 3, 5.0f, 0.0f, 10, 1, "Wait", 0.0f, 10 * MS);   /* (not its owner) */
    CHECK(obj(&cop, K1)->rx_n == 0);
    sample(&cop, 1, K1, 3, 5.0f, 0.0f, 10, 1, "Wait", 0.0f, 20 * MS);
    CHECK(obj(&cop, K1)->rx_n == 1);
    NpObjWhere where;
    memset(&where, 0, sizeof where);
    event(&cop, 1, NP_EV_OBJ_REMOVE, K1, 2, NP_REMOVE_DEAD, &where, sizeof where, 30 * MS);
    CHECK(!obj(&cop, K1)->dead_at && obj(&cop, K1)->role == NPM_COPY);
    NpObjPose st = posed(0.0f, 0.0f, 1, 1, "Wait", 0.0f);
    event(&cop, NP_SERVER_ID, NP_EV_OBJ_STATE, K1, 1, 1, &st, sizeof st, 30 * MS);
    CHECK(!obj(&cop, K1)->has_state);
    /* (u16, wrapping: 1 comes after 0xfffe) */
    npm_reset(&cop, SCENE, VARIANT, 2);
    walk1(&cop, K1, A1, rd(0.0f, 10, 1, "Wait"), 0);
    event(&cop, NP_SERVER_ID, NP_EV_OBJ_OWNER, K1, 0xfffe, 1, NULL, 0, 0);
    event(&cop, NP_SERVER_ID, NP_EV_OBJ_OWNER, K1, 1, 3, NULL, 0, 0);
    CHECK(obj(&cop, K1)->owner == 3 && obj(&cop, K1)->epoch == 1);
    event(&cop, NP_SERVER_ID, NP_EV_OBJ_OWNER, K1, 0xffff, 1, NULL, 0, 0);
    CHECK(obj(&cop, K1)->owner == 3);
    /* (an enemy not on our walk: its owner not kept) */
    event(&cop, NP_SERVER_ID, NP_EV_OBJ_OWNER, K3, 0, 1, NULL, 0, 0);
    CHECK(!obj(&cop, K3));
}

static void ask_state(void) {
    npm_reset(&own, SCENE, VARIANT, 1);
    walk1(&own, K1, A1, rd(3.0f, 7, 1, "Wait"), 0);
    event(&own, NP_SERVER_ID, NP_EV_OBJ_OWNER, K1, 0, 1, NULL, 0, 0);
    npm_tick(&own, 0, 0, 1, &out);
    event(&own, NP_SERVER_ID, NP_EV_OBJ_ASK, K1, 0, 2, NULL, 0, 50 * MS);
    npm_tick(&own, 50 * MS, 0, 1, &out);
    CHECK(out.n_states == 1 && entry_of(out.states[0]).key == K1 && entry_of(out.states[0]).epoch == 0 &&
          pose_of(out.states[0]).life == 7 && near(pose_of(out.states[0]).pos[0], 3.0f));
    npm_tick(&own, 100 * MS, 0, 1, &out);
    CHECK(out.n_states == 0);   /* (once) */
    event(&own, NP_SERVER_ID, NP_EV_OBJ_ASK, K1, 5, 2, NULL, 0, 150 * MS);   /* (another epoch's) */
    event(&own, 2, NP_EV_OBJ_ASK, K1, 0, 2, NULL, 0, 150 * MS);              /* (not the server's) */
    npm_tick(&own, 150 * MS, 0, 1, &out);
    CHECK(out.n_states == 0);
    NpObjHit h;
    memset(&h, 0, sizeof h);
    h.amount = 3, h.record[4] = 0x00060001u, h.record[36] = 0x03020302u;
    event(&own, 2, NP_EV_OBJ_DAMAGE, K1, 0, 0, &h, sizeof h, 200 * MS);
    event(&own, NP_SERVER_ID, NP_EV_OBJ_ASK, K1, 0, 2, NULL, 0, 200 * MS);
    npm_tick(&own, 200 * MS, NP_PLAYER_PAUSED, 0, &out);
    CHECK(out.n_states == 1 && pose_of(out.states[0]).life == 4 && out.n_life == 0);   /* (the hits given us are in it) */
    npm_tick(&own, 250 * MS, 0, 1, &out);
    CHECK(out.n_life == 1 && out.life[0].amount == 3 && out.life[0].hitter == 2 && out.life[0].has_record &&
          out.life[0].record[36] == 0x03020302u && !out.life[0].lethal);   /* (another's hit: our game's own) */
    h.amount = 0;
    event(&own, 2, NP_EV_OBJ_DAMAGE, K1, 0, 0, &h, sizeof h, 300 * MS);   /* (a stun: to come) */
    CHECK(obj(&own, K1)->dmg_in == 0);
}

static void handover(void) {
    /* (the copy's game, player 2, is given the enemy) */
    npm_reset(&cop, SCENE, VARIANT, 2);
    walk1(&cop, K1, A1, rd(5.0f, 10, 1, "Wait"), 0);
    event(&cop, NP_SERVER_ID, NP_EV_OBJ_OWNER, K1, 0, 1, NULL, 0, 0);
    sample(&cop, 1, K1, 0, 5.0f, 0.0f, 10, 1, "Wait", 0.0f, 0);
    npm_frame(&cop, 50 * MS, &fr);
    CHECK(shown(&fr, K1));
    NpObjPose st = posed(5.0f, 0.0f, 6, 9, "Wait", 0.0f);
    event(&cop, NP_SERVER_ID, NP_EV_OBJ_STATE, K1, 1, 1, &st, sizeof st, 100 * MS);
    CHECK(obj(&cop, K1)->role == NPM_COPY && obj(&cop, K1)->has_state);   /* (its STATE waits for its OWNER) */
    event(&cop, NP_SERVER_ID, NP_EV_OBJ_OWNER, K1, 1, 2, NULL, 0, 100 * MS);
    CHECK(obj(&cop, K1)->role == NPM_OWNER && cop.counts.takeovers == 1);
    npm_tick(&cop, 100 * MS, 0, 1, &out);
    CHECK(out.n_life == 1 && out.life[0].amount == 4 && !out.life[0].raise && !out.life[0].hitter);   /* (the lower life of the two) */
    CHECK(out.n_samples == 1 && entry_of(out.samples[0]).epoch == 1);   /* (its samples at once, at the new epoch) */
    npm_frame(&cop, 100 * MS, &fr);
    CHECK(!shown(&fr, K1) && released(&fr, A1));   /* (its own brain from now: let go, its warp bit cleared) */
    NpObjHit h;
    memset(&h, 0, sizeof h);
    h.amount = 2;
    event(&cop, 2, NP_EV_OBJ_DAMAGE, K1, 0, 0, &h, sizeof h, 150 * MS);   /* (ours, as a copy, back from the server) */
    CHECK(obj(&cop, K1)->dmg_in == 2);
    event(&cop, 2, NP_EV_OBJ_DAMAGE, K1, 0, 0, &h, sizeof h, 100 * MS + NPM_HANDED_NS);
    CHECK(obj(&cop, K1)->dmg_in == 2);   /* (2 s on: not ours to take) */
    /* (the old owner's game, player 1: a copy where it stands, no samples) */
    npm_reset(&own, SCENE, VARIANT, 1);
    walk1(&own, K1, A1, rd(7.0f, 10, 1, "Wait"), 0);
    event(&own, NP_SERVER_ID, NP_EV_OBJ_OWNER, K1, 0, 1, NULL, 0, 0);
    npm_tick(&own, 0, 0, 1, &out);
    CHECK(out.n_samples == 1);
    event(&own, NP_SERVER_ID, NP_EV_OBJ_OWNER, K1, 1, 2, NULL, 0, 50 * MS);
    CHECK(obj(&own, K1)->role == NPM_COPY);
    npm_tick(&own, 100 * MS, 0, 1, &out);
    CHECK(out.n_samples == 0 && out.n_life == 0);
    npm_frame(&own, 60 * MS, &fr);
    CHECK(shown(&fr, K1) && near(shown(&fr, K1)->pos[0], 7.0f));
    sample(&own, 2, K1, 1, 8.0f, 0.0f, 6, 1, "Run", 0.0f, 100 * MS);   /* (the new owner's: from where it stood) */
    npm_frame(&own, 125 * MS, &fr);
    CHECK(shown(&fr, K1) && shown(&fr, K1)->pos[0] > 7.0f && shown(&fr, K1)->pos[0] < 8.0f);
}

static void here_away(void) {
    const uint64_t keys[3] = {K1, K2, K3}, actors[3] = {A1, A2, A3};
    NpmRead r[3] = {rd(0.0f, 10, 1, "Wait"), rd(1.0f, 10, 1, "Wait"), rd(2.0f, 10, 1, "Wait")};
    npm_reset(&own, SCENE, VARIANT, 1);
    walk(&own, 3, keys, actors, r, 0);
    npm_tick(&own, 0, 0, 1, &out);
    CHECK(out.here && out.n_here == 3 && out.here_e[0].key < out.here_e[1].key && out.here_e[1].key < out.here_e[2].key);
    event(&own, NP_SERVER_ID, NP_EV_OBJ_OWNER, K1, 0, 1, NULL, 0, 0);
    event(&own, NP_SERVER_ID, NP_EV_OBJ_OWNER, K2, 0, 1, NULL, 0, 0);
    npm_tick(&own, 50 * MS, 0, 1, &out);
    CHECK(!out.here);
    walk(&own, 3, keys, actors, r, 250 * MS);
    npm_tick(&own, 250 * MS, 0, 1, &out);
    CHECK(!out.here);   /* (nothing changed) */
    npm_tick(&own, 2000 * MS, 0, 1, &out);
    CHECK(out.here && out.n_here == 3);   /* (every 2 s) */
    npm_tick(&own, 2050 * MS, NP_PLAYER_PAUSED | NP_PLAYER_EVENT, 1, &out);
    CHECK(out.here && out.status == (NP_PLAYER_PAUSED | NP_PLAYER_EVENT));   /* (our status: at once) */
    npm_deleted(&own, A2, 2100 * MS);   /* (the game asked to delete K2's actor) */
    walk(&own, 0, keys, actors, r, 2250 * MS);
    npm_tick(&own, 2250 * MS, NP_PLAYER_PAUSED | NP_PLAYER_EVENT, 1, &out);
    CHECK(!out.here);   /* (a change: twice a second at most) */
    npm_tick(&own, 2550 * MS, NP_PLAYER_PAUSED | NP_PLAYER_EVENT, 1, &out);
    CHECK(out.here && listed(&out, K1) && !listed(&out, K2) && listed(&out, K3));   /* (K2 gone at its first miss) */
    walk(&own, 0, keys, actors, r, 2600 * MS);
    npm_tick(&own, 2600 * MS, NP_PLAYER_PAUSED | NP_PLAYER_EVENT, 1, &out);
    CHECK(!out.here);
    npm_tick(&own, 3050 * MS, NP_PLAYER_PAUSED | NP_PLAYER_EVENT, 1, &out);
    CHECK(out.here && listed(&out, K1) && !listed(&out, K3));   /* (K1 away: ours, alive; K3 nobody's: gone) */
    CHECK(obj(&own, K1) && obj(&own, K1)->away_until && obj(&own, K1)->role == NPM_OWNER);
    walk(&own, 0, keys, actors, r, 4250 * MS);
    npm_tick(&own, 4250 * MS, NP_PLAYER_PAUSED | NP_PLAYER_EVENT, 1, &out);
    CHECK(obj(&own, K1) && !out.here);
    walk(&own, 1, keys, actors, r, 4400 * MS);   /* (back within its 2 s: as it was, its owner kept) */
    CHECK(obj(&own, K1) && !obj(&own, K1)->away_until && obj(&own, K1)->role == NPM_OWNER);
    walk(&own, 0, keys, actors, r, 4500 * MS);
    walk(&own, 0, keys, actors, r, 4750 * MS);
    walk(&own, 0, keys, actors, r, 6800 * MS);
    npm_tick(&own, 6800 * MS, NP_PLAYER_PAUSED | NP_PLAYER_EVENT, 1, &out);
    CHECK(!obj(&own, K1) && out.here && out.n_here == 0);   /* (2 s off the walk: gone, its owner forgotten) */
}

static void old_server(void) {
    npm_reset(&own, SCENE, VARIANT, 1);
    walk1(&own, K1, A1, rd(0.0f, 10, 1, "Wait"), 0);
    int here = 0, sent = 0;
    for (long long t = 0; t <= 4000 * MS; t += 50 * MS) {
        read1(&own, K1, rd((float)t / 1e9f, t > 1000 * MS ? 5 : 10, 1, "Walk"), t);
        sample(&own, 3, K1, 0, 9.0f, 0.0f, 1, (uint32_t)(t / MS) + 1, "Run", 0.0f, t);   /* (another game's, relayed: no owner) */
        npm_tick(&own, t, 0, 1, &out);
        npm_frame(&own, t, &fr);
        here += out.here;
        sent += out.n_samples + out.n_states + out.n_removes + out.n_damages + out.n_life + out.n_deletes + fr.n_show + fr.n_release;
    }
    CHECK(here == 3 && sent == 0);   /* (no OWNER ever: HERE every 2 s and nothing else) */
}

/* (12-07, the lab: a copy's replay taken by its step with a copy not ours bit for bit was our own hit, sent back to the owner)
   the owner's hit replayed on a copy and taken with the words the game sets again: no DAMAGE; with another place: our own hit */
static NpmRead taken(float x, int32_t life, uint64_t print, const uint32_t *copy) {
    NpmRead r = rd(x, life, print, "Wait");
    r.has_taken = 1, memcpy(r.taken, copy, sizeof r.taken);
    return r;
}
static void replay_takes(void) {
    uint32_t ours[NPM_TAKEN], before[NPM_TAKEN];
    for (int w = 0; w < NPM_TAKEN; w++) ours[w] = 0x500u + (uint32_t)w, before[w] = 0x900u + (uint32_t)w;
    for (int pass = 0; pass < 3; pass++) {   /* (0 bit for bit, 1 the words the game sets again, 2 another place: another hit) */
        a_copy(0, 10);
        read1(&cop, K1, taken(0.0f, 10, 100, before), 0);
        sample(&cop, 1, K1, 0, 0.0f, 0.0f, 8, 2, "Hit", 0.0f, 50 * MS);
        npm_tick(&cop, 50 * MS, 0, 1, &out);
        CHECK(out.n_life == 1 && out.life[0].amount == 2 && !out.life[0].raise);
        npm_life_done(&cop, K1, 1, 777, 50 * MS);
        npm_life_copy(&cop, K1, ours);
        uint32_t now_copy[NPM_TAKEN];
        memcpy(now_copy, ours, sizeof now_copy);
        if (pass == 1)   /* (what the game sets again as it takes a hit: its kind +0x250, +0x254 and +0x2b8 to +0x2d0) */
            for (int w = 0; w < NPM_TAKEN; w++)
                if (w < 2 || (w >= 26 && w <= 32)) now_copy[w] ^= 0x10u;
        if (pass == 2) now_copy[0] ^= 0x10u, now_copy[11] ^= 0x10u;   /* (another hit: its own place, +0x27c) */
        read1(&cop, K1, taken(0.0f, 8, pass == 0 ? 777 : 778 + (uint64_t)pass, now_copy), 100 * MS);
        int damages = 0, amount = 0;
        for (long long t = 100 * MS; t <= 400 * MS; t += 50 * MS) {
            sample(&cop, 1, K1, 0, 0.0f, 0.0f, 8, (uint32_t)(3 + t / MS), "Hit", 0.0f, t);
            npm_tick(&cop, t, 0, 1, &out);
            damages += out.n_damages;
            for (int i = 0; i < out.n_damages; i++) amount += hit_of(out.damages[i]).amount;
        }
        if (pass < 2) CHECK(damages == 0 && obj(&cop, K1)->hit_sum == 0 && obj(&cop, K1)->hurt_left == 0);   /* (ours: no echo) */
        else CHECK(damages == 1 && amount == 2);   /* (another hit's copy: the fall is our game's own hit) */
    }
}

/* (a dungeon's sets, Amber 12-11: each player's own set of a map's enemies, kind 1 on the network, its maker's) */
static void made_event(NpmSync *s, uint8_t sender, unsigned kind, uint64_t key, uint8_t maker, uint16_t epoch, uint8_t who,
                       const void *tail, size_t n, long long now) {
    uint8_t e[sizeof(NpObj) + sizeof(NpObjHit)];
    NpObj o;
    memset(&o, 0, sizeof o);
    o.key = key, o.kind = 1, o.maker = maker, o.epoch = epoch, o.who = who;
    memcpy(e, &o, sizeof o);
    if (n) memcpy(e + sizeof o, tail, n);
    npm_event(s, sender, kind, 1, e, now);
}
static void dungeon_sets(void) {
    const uint64_t ours = npm_set_key(K1, 2), theirs = npm_set_key(K1, 1);
    CHECK(ours != theirs && ours != K1 && npm_set_key(K1, 0) == K1);   /* (one placement's enemy in two sets: two enemies) */
    npm_reset(&cop, SCENE, VARIANT, 2);
    NpmRead r = rd(0.0f, 4, 1, "Wait");
    r.maker = 2, r.placed = K1;   /* (ours in our set: listed as a made one of ours, under the placement's key) */
    walk1(&cop, ours, A1, r, 0);
    npm_tick(&cop, 0, 0, 1, &out);
    CHECK(out.here && out.n_here == 1 && out.here_e[0].key == K1 && out.here_e[0].kind == 1 && out.here_e[0].maker == 2);
    made_event(&cop, NP_SERVER_ID, NP_EV_OBJ_OWNER, K1, 2, 0, 2, NULL, 0, 10 * MS);
    CHECK(obj(&cop, ours)->role == NPM_OWNER);
    npm_tick(&cop, 60 * MS, 0, 1, &out);
    CHECK(out.n_samples == 1 && entry_of(out.samples[0]).key == K1 && entry_of(out.samples[0]).kind == 1 && entry_of(out.samples[0]).maker == 2);
    /* (another's: told by the server, a copy wanted until one is walked; its samples taken; never listed by us) */
    event(&cop, NP_SERVER_ID, NP_EV_OBJ_OWNER, K2, 0, 1, NULL, 0, 20 * MS);   /* (kind 0 not on our walk: nothing) */
    CHECK(!obj(&cop, K2));
    made_event(&cop, NP_SERVER_ID, NP_EV_OBJ_OWNER, K1, 0, 0, 1, NULL, 0, 20 * MS);   /* (kind 1 of no maker: dropped) */
    CHECK(!obj(&cop, npm_set_key(K1, 0)) || obj(&cop, K1) == NULL);
    made_event(&cop, NP_SERVER_ID, NP_EV_OBJ_OWNER, K1, 1, 0, 1, NULL, 0, 30 * MS);
    NpmObj *t = obj(&cop, theirs);
    CHECK(t && t->want && !t->actor && t->role == NPM_COPY && t->owner == 1 && t->maker == 1 && t->placed == K1);
    NpmWant w[4];
    CHECK(npm_wants(&cop, 30 * MS, w, 4) == 0);   /* (no sample of it yet: no place to make it at) */
    NpObjPose p = posed(7.0f, 0.0f, 6, 1, "Wait", 0.0f);
    made_event(&cop, 1, NP_EV_OBJ_SAMPLE, K1, 1, 0, 0, &p, sizeof p, 40 * MS);
    CHECK(npm_wants(&cop, 40 * MS, w, 4) == 1 && npm_wants(&cop, 40 * MS + NPM_STALE_NS + 1, w, 4) == 0 && npm_wants(&cop, 40 * MS, w, 4) == 1 && w[0].key == theirs && w[0].placed == K1 && w[0].maker == 1 && w[0].pos[0] == 7.0f);
    for (long long t2 = 50 * MS; t2 <= 1000 * MS; t2 += 250 * MS) {   /* (our walks, none of it on them: kept, not forgotten) */
        r = rd(0.0f, 4, 1, "Wait"), r.maker = 2, r.placed = K1;
        walk1(&cop, ours, A1, r, t2);
    }
    CHECK(obj(&cop, theirs) && obj(&cop, theirs)->want);
    npm_tick(&cop, 1000 * MS, 0, 1, &out);
    CHECK(!listed(&out, K1) || (out.n_here == 1 && out.here_e[0].maker == 2));   /* (another's set: never listed by us) */
    {   /* (our copy made: walked under its maker's key, shown as its samples say) */
        const uint64_t keys[2] = {ours, theirs}, actors[2] = {A1, A2};
        NpmRead rr[2] = {rd(0.0f, 4, 1, "Wait"), rd(7.0f, 6, 1, "Wait")};
        rr[0].maker = 2, rr[0].placed = K1, rr[1].maker = 1, rr[1].placed = K1;
        walk(&cop, 2, keys, actors, rr, 1100 * MS);
    }
    t = obj(&cop, theirs);
    CHECK(t && !t->want && t->actor == A2 && t->role == NPM_COPY && npm_wants(&cop, 1100 * MS, w, 4) == 0);
    made_event(&cop, 1, NP_EV_OBJ_SAMPLE, K1, 1, 0, 0, &p, sizeof p, 1150 * MS);
    p.seq = 2;
    made_event(&cop, 1, NP_EV_OBJ_SAMPLE, K1, 1, 0, 0, &p, sizeof p, 1200 * MS);
    npm_frame(&cop, 1300 * MS, &fr);
    int shown_theirs = 0;
    for (int i = 0; i < fr.n_show; i++) shown_theirs |= fr.show[i].key == theirs && fr.show[i].actor == A2;
    CHECK(shown_theirs);
    {   /* (a hit on our copy goes to its maker, kind 1) */
        NpmRead hit = rd(7.0f, 3, 1, "Wait");
        hit.maker = 1, hit.placed = K1;
        read1(&cop, theirs, hit, 1300 * MS);
        npm_tick(&cop, 1500 * MS, 0, 1, &out);
        CHECK(out.n_damages == 1 && entry_of(out.damages[0]).key == K1 && entry_of(out.damages[0]).kind == 1 && entry_of(out.damages[0]).maker == 1);
    }
    /* (our copy gone from our game, not by its death (its room left behind for us): wanted again, made again where its samples say) */
    npm_set_lost(&cop, theirs);
    t = obj(&cop, theirs);
    CHECK(t && t->want && !t->actor && npm_wants(&cop, 1500 * MS, w, 4) == 1 && w[0].key == theirs);
    {
        const uint64_t keys[2] = {ours, theirs}, actors[2] = {A1, A2};
        NpmRead rr[2] = {rd(0.0f, 4, 1, "Wait"), rd(7.0f, 6, 1, "Wait")};
        rr[0].maker = 2, rr[0].placed = K1, rr[1].maker = 1, rr[1].placed = K1;
        walk(&cop, 2, keys, actors, rr, 1550 * MS);
    }
    CHECK(obj(&cop, theirs) && obj(&cop, theirs)->actor == A2 && !obj(&cop, theirs)->want);
    npm_set_lost(&cop, ours);   /* (never ours) */
    CHECK(obj(&cop, ours)->actor == A1);
    /* (its maker's set left the map: the server's REMOVE gone takes our copy away, then it is forgotten) */
    NpObjWhere where;
    memset(&where, 0, sizeof where);
    made_event(&cop, NP_SERVER_ID, NP_EV_OBJ_REMOVE, K1, 1, 0, NP_REMOVE_GONE, &where, sizeof where, 1600 * MS);
    npm_tick(&cop, 1650 * MS, 0, 1, &out);
    CHECK(out.n_deletes == 1 && out.deletes[0].key == theirs && out.deletes[0].actor == A2 && !obj(&cop, theirs) && obj(&cop, ours));
    /* (one of our set off our walk (asleep, its room unloaded): listed 30 s, not 2, so the others' copies of it stay) */
    npm_reset(&cop, SCENE, VARIANT, 2);
    r = rd(0.0f, 4, 1, "Wait"), r.maker = 2, r.placed = K1;
    walk1(&cop, ours, A1, r, 0);
    made_event(&cop, NP_SERVER_ID, NP_EV_OBJ_OWNER, K1, 2, 0, 2, NULL, 0, 10 * MS);
    for (long long t3 = 250 * MS; t3 <= 1000 * MS; t3 += 250 * MS) walk(&cop, 0, NULL, NULL, NULL, t3);
    CHECK(obj(&cop, ours) && obj(&cop, ours)->away_until > 20000 * MS);
    npm_tick(&cop, 10000 * MS, 0, 1, &out);
    CHECK(out.here && listed(&out, K1));
    /* (NPM_SET_COPIES of the others' wanted at most) */
    npm_reset(&cop, SCENE, VARIANT, 2);
    for (uint64_t k = 1; k <= NPM_SET_COPIES + 5; k++) made_event(&cop, NP_SERVER_ID, NP_EV_OBJ_OWNER, k * 0x100ULL, 1, 0, 1, NULL, 0, 0);
    CHECK(cop.n == NPM_SET_COPIES);
}

int main(void) {
    CHECK(sizeof(NpObjs) == 12 && sizeof(NpObj) == 16 && sizeof(NpObjPose) == 104 && sizeof(NpObjHit) == 168 && sizeof(NpObjWhere) == 16);
    CHECK(NPM_HERE_MOST == NP_OBJS_MOST(NP_EV_OBJ_HERE) && NPM_HERE_MOST == 511 && NP_OBJS_MOST(NP_EV_OBJ_SAMPLE) == 68 &&
          NP_OBJS_MOST(NP_EV_OBJ_DAMAGE) == 44);
    owner_rates();
    copy_follows();
    hits_to_damage();
    kill_resent();
    remove_dead();
    stale_epochs();
    ask_state();
    handover();
    here_away();
    old_server();
    replay_takes();
    dungeon_sets();
    CHECK(npm_frame_after(10.0f, 2.0f, 500 * MS) == 40.0f && npm_frame_after(1.0f, 1.0f, -100 * MS) == 0.0f);
    printf("RULES %d\n", failures);
    return failures ? 1 : 0;
}
"""

HOOKS = r"""
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static int failures;
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL %d: %s\n", __LINE__, #x); failures++; } } while (0)
typedef struct { uint64_t x[32]; } Ctx;   /* (the lifted code's context: the registers the hooks' C reads) */
static uint8_t mem[0x8000];   /* (the guest's memory, as the hooks' C reads it: two Life components and their values) */
static uint64_t load64(uint64_t a) { uint64_t v; memcpy(&v, mem + a, 8); return v; }
static uint32_t load32(uint64_t a) { uint32_t v; memcpy(&v, mem + a, 4); return v; }
#define recomp_load64(c, a) ((void)(c), load64(a))
#define recomp_load32(c, a) ((void)(c), load32(a))
void hos_netplay_mobs_hold_set(const uint64_t *components, size_t n, uint32_t and_mask, uint32_t or_mask);
void hos_netplay_mobs_beat(void);
uint32_t hos_netplay_mobs_held_calls(void);
void hos_netplay_mobs_watch(int on);
size_t hos_netplay_mobs_deletes(uint64_t *out, size_t cap);
void hos_netplay_mobs_life_set(const uint64_t *lives, const uint8_t *die, size_t n);
int32_t hos_netplay_mobs_life_cut(uint64_t life);
void hos_netplay_mobs_life_forget(void);
void hos_netplay_mobs_life_counts(uint32_t out[7]);
uint32_t hos_netplay_attacker_pct(uint64_t life, uint32_t pct) { (void)life; return pct; }   /* (host/netplay_mobs.c's: no named attacker here) */

static void hold_site(Ctx *c) { HOLD_TEXT }
static void delete_site(Ctx *c) { DELETE_TEXT }
static void step_site(Ctx *c) { LIFE_STEP_TEXT }
static void stops_site(Ctx *c) { LIFE_STOPS_TEXT }
static int revive_site(Ctx *c) { LIFE_REVIVE_TEXT return 0; L_804bdd18:; return 1; }   /* (1: it went on where no revive goes) */

#define LA 0x1000u   /* (a Life component; its value [+0x1c10] at 0x3000, its life at 0x3008) */
#define LB 0x4000u
static void life_is(uint64_t comp, uint64_t value, int32_t life) {
    memcpy(mem + comp + 0x1c10, &value, 8), memcpy(mem + value + 8, &life, 4);
}
static int32_t step(uint64_t comp, int32_t sum) {   /* (S on that component with that sum: the sum the step goes on with) */
    Ctx c;
    memset(&c, 0, sizeof c);
    c.x[19] = comp, c.x[9] = 0xffffffff00000000ULL | (uint32_t)sum;
    step_site(&c);
    CHECK((c.x[9] >> 32) == 0);   /* (w9: the top half cleared as a w write does) */
    return (int32_t)(uint32_t)c.x[9];
}
static int stops(uint64_t comp, int32_t sum) {   /* (P: 1 when w10 was cleared) */
    Ctx c;
    memset(&c, 0, sizeof c);
    c.x[19] = comp, c.x[9] = (uint32_t)sum, c.x[10] = 3;
    stops_site(&c);
    return c.x[10] == 0;
}
static int revive_skipped(uint64_t comp) {
    Ctx c;
    memset(&c, 0, sizeof c);
    c.x[19] = comp, c.x[0] = 0x55;
    const int skipped = revive_site(&c);
    CHECK(skipped ? c.x[0] == 0 : c.x[0] == 0x55);   /* (w0 0 where no revive goes on; untouched otherwise) */
    return skipped;
}

static void life_hooks(void) {
    life_is(LA, 0x3000, 5), life_is(LB, 0x6000, 8);
    CHECK(step(LA, 3) == 3 && step(LA, 9) == 9 && !stops(LA, 9) && !revive_skipped(LA));   /* (nothing published: the game's own) */
    const uint64_t lives[2] = {LA, LB};
    const uint8_t held[2] = {0, 0}, a_dies[2] = {1, 0};
    hos_netplay_mobs_beat();
    hos_netplay_mobs_life_set(lives, held, 2);
    CHECK(step(LA, 3) == 3 && hos_netplay_mobs_life_cut(LA) == 0);   /* (a hit that leaves it alive: whole) */
    CHECK(step(LA, 5) == 4 && step(LA, 9) == 4);   /* (held: never dies of its own, left at 1) */
    CHECK(hos_netplay_mobs_life_cut(LA) == 1 + 5 && hos_netplay_mobs_life_cut(LA) == 0);   /* (what was cut: ours, taken once) */
    CHECK(step(LA, 0) == 0 && step(LA, -2) == -2 && !stops(LA, 4) && !revive_skipped(LA));
    life_is(LA, 0x3000, 1);
    CHECK(step(LA, 2) == 0 && hos_netplay_mobs_life_cut(LA) == 2);   /* (at 1: the whole hit cut) */
    CHECK(step(LB, 7) == 7 && step(LB, 8) == 7 && hos_netplay_mobs_life_cut(LB) == 1);
    hos_netplay_mobs_life_set(lives, a_dies, 2);   /* (A's owner's died: let die) */
    life_is(LA, 0x3000, 5);
    CHECK(step(LA, 0) == 5 && step(LA, 2) == 5 && step(LA, 7) == 7);   /* (its next step ends it, whatever the game took) */
    CHECK(stops(LA, 5) && !stops(LA, 4) && !stops(LB, 9));   /* (past its own stops: its owner's death alone) */
    life_is(LA, 0x3000, 0);
    CHECK(step(LA, 0) == 0 && revive_skipped(LA) && !revive_skipped(LB));   /* (at 0: no revive for it) */
    hos_netplay_mobs_life_set(lives + 1, held, 1);   /* (A no longer listed: its death kept past the revive while it reads 0) */
    CHECK(revive_skipped(LA) && step(LA, 3) == 3);
    life_is(LA, 0x3000, 2);
    CHECK(step(LA, 0) == 0 && !revive_skipped(LA));   /* (read alive: the kept death is over) */
    hos_netplay_mobs_life_set(lives, a_dies, 2);
    life_is(LA, 0x3000, 0);
    CHECK(revive_skipped(LA));
    hos_netplay_mobs_life_forget();   /* (a new map: nothing held, let die nor kept) */
    CHECK(!revive_skipped(LA) && step(LB, 9) == 9);
    hos_netplay_mobs_life_set(lives, held, 2);
    for (int i = 0; i < 5; i++) hos_netplay_mobs_beat();   /* (not published for 5 frame heads: let go) */
    CHECK(step(LB, 9) == 9 && hos_netplay_mobs_life_cut(LB) == 0);
    const uint64_t odd = LB + 4;   /* (not a component's place: never held) */
    hos_netplay_mobs_life_set(&odd, held, 1);
    life_is(odd, 0x7000, 3);
    CHECK(step(odd, 9) == 9);
    uint32_t n[7];
    hos_netplay_mobs_life_counts(n);
    CHECK(n[0] == 19 && n[1] == 4 && n[2] == 1 && n[3] == 2 && n[4] == 1 && n[5] == 2 && n[6] == 1);
}

int main(void) {
    Ctx c;
    memset(&c, 0, sizeof c);
    c.x[21] = 0xabc0, c.x[0] = 6;
    hold_site(&c);
    CHECK(c.x[0] == 6);   /* (nothing held) */
    const uint64_t held = 0xabc0;
    hos_netplay_mobs_beat();
    hos_netplay_mobs_hold_set(&held, 1, ~0u, 1);
    hold_site(&c);
    CHECK(c.x[0] == 7);   /* (held: the brain skip bit) */
    c.x[21] = 0xdef0, c.x[0] = 6;
    hold_site(&c);
    CHECK(c.x[0] == 6);   /* (another component) */
    hos_netplay_mobs_hold_set(&held, 1, ~1u, 0);   /* (HOS_NETPLAY_MOB_HOLD=2: the bit cleared) */
    c.x[21] = 0xabc0, c.x[0] = 0xffffffff00000007ULL;
    hold_site(&c);
    CHECK(c.x[0] == 6);   /* (w0: the top half cleared as a w write does) */
    for (int i = 0; i < 5; i++) hos_netplay_mobs_beat();   /* (not published for 5 frame heads: let go) */
    c.x[0] = 7;
    hold_site(&c);
    CHECK(c.x[0] == 7);
    hos_netplay_mobs_hold_set(&held, 1, ~0u, 1);
    hos_netplay_mobs_beat(), hos_netplay_mobs_beat();
    c.x[0] = 6;
    hold_site(&c);
    CHECK(c.x[0] == 7);   /* (the head fired twice: still held) */
    hos_netplay_mobs_hold_set(NULL, 0, ~0u, 0);
    c.x[0] = 6;
    hold_site(&c);
    CHECK(c.x[0] == 6);   /* (emptied) */
    CHECK(hos_netplay_mobs_held_calls() == 3);
    uint64_t got[8];
    c.x[19] = 0x5000, c.x[20] = 1;
    delete_site(&c);
    CHECK(hos_netplay_mobs_deletes(got, 8) == 0);   /* (not watched: nothing kept) */
    hos_netplay_mobs_watch(1);
    for (int i = 0; i < 3; i++) c.x[19] = 0x5000u + (uint64_t)i, delete_site(&c);
    CHECK(hos_netplay_mobs_deletes(got, 8) == 3 && got[0] == 0x5000 && got[1] == 0x5001 && got[2] == 0x5002);
    CHECK(hos_netplay_mobs_deletes(got, 8) == 0);
    for (int i = 0; i < 5000; i++) c.x[19] = 0x10000u + (uint64_t)i, delete_site(&c);   /* (more than the ring between two takes) */
    size_t total = 0;
    uint64_t first = 0, last = 0;
    for (size_t n; (n = hos_netplay_mobs_deletes(got, 8));) {
        if (!total) first = got[0];
        total += n, last = got[n - 1];
    }
    CHECK(total == 4096 && first == 0x10000u + 5000 - 4096 && last == 0x10000u + 4999);   /* (the oldest lost) */
    c.x[19] = 0;
    delete_site(&c);
    CHECK(hos_netplay_mobs_deletes(got, 8) == 0);   /* (no actor) */
    life_hooks();
    printf("HOOKS %d\n", failures);
    return failures ? 1 : 0;
}
"""


def check(ok, why):
    if not ok:
        raise SystemExit("FAIL: " + why)


def block(text, head):
    check(head in text, "no " + head.rstrip(" {"))
    start = text.index(head)
    end = text.index("{", start) + 1
    depth = 1
    while depth:
        depth += (text[end] == "{") - (text[end] == "}")
        end += 1
    return text[start:end]


def check_source():
    proto = (HOST / "netplay_proto.h").read_text(encoding="utf-8")
    net = (HOST / "netplay.c").read_text(encoding="utf-8")
    mobs = (HOST / "netplay_mobs.c").read_text(encoding="utf-8")
    sync = (HOST / "netplay_mobs_sync.c").read_text(encoding="utf-8")
    hooks = (HOST / "netplay_mobs_hooks.c").read_text(encoding="utf-8")
    pup = (HOST / "netplay_puppet.c").read_text(encoding="utf-8")
    lift = (ROOT / "nx2" / "lift.py").read_text(encoding="utf-8")
    fastfp = (ROOT / "nx2" / "fastfp.py").read_text(encoding="utf-8")

    for kind, n in (("HERE", 2), ("OWNER", 3), ("ASK", 4), ("STATE", 5), ("SAMPLE", 6), ("REMOVE", 7), ("DAMAGE", 8)):
        check(re.search(r"NP_EV_OBJ_%s = %d," % (kind, n), proto), "netplay_proto.h: NP_EV_OBJ_%s is not %d" % (kind, n))
    check("NP_EV_MOBS" not in proto + net + mobs and "NpMob" not in proto + net + mobs, "the first attempt's NP_EV_MOBS is still used")
    for f, text in (("netplay_mobs.c", mobs), ("netplay_mobs_sync.c", sync), ("netplay_mobs_hooks.c", hooks),
                    ("netplay_mobs_sync.h", (HOST / "netplay_mobs_sync.h").read_text(encoding="utf-8"))):
        check(text.startswith("/* SPDX-License-Identifier: GPL-3.0-or-later") and "github.com/daurosk/oot-remake-multiplayer" in text,
              f"{f}: Squadala's port is not credited with its licence")
    check("#include \"hos.h\"" not in sync and "windows.h" not in sync.lower() and "GP(" not in sync and "hos_" not in sync,
          "netplay_mobs_sync.c reaches the game or the host: its rules are to build alone")

    # the network: queues, filters, rate
    tick = net[net.index("(the network tick: our scene when it changed"):net.index("alive = send_frame(conn.fd, NP_SCENE, m, sizeof m);")]
    check("objs_in_scene = sc, objs_in_variant = (uint8_t)variant, objs_in_r = objs_in_w" in tick,
          "netplay.c: the enemies' map is not set before our scene goes")
    joined = block(net, "    case NP_JOINED: {")
    check("objs_session = joined, objs_here.due = 0, objs_samples_n = 0, objs_out_r = objs_out_w, objs_in_r = objs_in_w" in joined,
          "netplay.c: a new join keeps the last one's enemies' events")
    rx = net[net.index("(the enemies': kept when of our map)"):net.index("case NP_SAVE:")]
    check("n != 3 + sizeof h + (size_t)h.count * np_obj_entry(kind) || kind == NP_EV_OBJ_HERE" in rx and "h.version != 1" in rx,
          "netplay.c: an enemies' event is not checked whole, or another's HERE is kept")
    check("h.scene && h.scene == objs_in_scene && h.variant == objs_in_variant" in rx, "netplay.c: another map's enemies' events are kept")
    m = re.search(r"#define OBJ_RATE ([\d.]+)", net)
    b = re.search(r"#define OBJ_BURST ([\d.]+)", net)
    check(m and b and float(m.group(1)) <= 32000 and float(b.group(1)) <= 64000,
          "netplay.c: the enemies' byte rate leaves too little of the server's 64000 a second")
    send = net[net.index("(the enemies' events of our map: a network tick's)"):net.index("if (alive && now >= next_ping)")]
    check("objs_here.scene == scene_sent && objs_here.variant == variant_sent" in send and
          "q->scene != scene_sent || q->variant != variant_sent" in send, "netplay.c: an enemies' event goes with another map")
    reliable = send[send.index("(STATE, REMOVE, DAMAGE"):send.index("const size_t es =")]
    check("objs_tokens" not in reliable.split("alive = send_frame")[0], "netplay.c: STATE, REMOVE or DAMAGE wait for the byte rate")
    check(send.index("(STATE, REMOVE, DAMAGE first") < send.index("(HERE: the newest list") < send.index("(the samples: the oldest"),
          "netplay.c: a death is not said before the HERE that no longer lists it, or a sample goes before its map's HERE")
    check("k == NP_OBJS_MOST(kind)" in reliable and "fit > NP_OBJS_MOST(NP_EV_OBJ_SAMPLE)" in send,
          "netplay.c: an enemies' event may hold more entries than NP_OBJS_MOST")
    check("objs_tokens > OBJ_BURST" in send and "(objs_tokens - (double)head) / (double)es" in send,
          "netplay.c: the samples are not held to the byte rate")
    out = block(net, "int hos_netplay_objs_out(int session, unsigned kind, uint32_t scene, unsigned variant, const void *entries, size_t n) {")
    check("!memcmp(objs_samples[i].e, e, 10)" in out and "memmove(objs_samples, objs_samples + 1" in out,
          "netplay.c: a sample does not take its enemy's older one's place, or the oldest is not dropped first")
    check("int hos_netplay_objs_here(int session, uint32_t scene, unsigned variant, uint8_t status, const NpObj *e, size_t n)" in net and
          "size_t hos_netplay_objs_in(int session, uint32_t scene, unsigned variant, uint8_t *sender, unsigned *kind, void *entries, size_t cap)" in net,
          "netplay.c: the game's thread's enemies' functions are not there")

    # the game side
    walk = block(mobs, "static int walk(uint64_t *out_actors, int cap, int *n) {")
    check("owner + ACTOR_NODE == node" in walk and "return node == head && walked == count;" in walk,
          "netplay_mobs.c: the list is walked other than whole, or takes what is not an actor")
    check(re.search(r"#define ACTOR_NODE 0x538\b", mobs) and re.search(r"#define LIST_HEAD 0x670\b", mobs) and
          "#define MANAGER_AT 0x84eb1888ULL" in mobs, "netplay_mobs.c: the list is not where the build has it")
    en = block(mobs, "static int enemy(uint64_t actor, char *out_name, size_t cap) {")
    check('strncmp(out_name, "Enemy_", 6)' in en and '"_Dictionary"' in en and '"_Attention"' in en,
          "netplay_mobs.c: not Enemy_ actors alone, or a part's _Attention shared")
    for name in ("Enemy_DungeonBoss_", "Enemy_MiddleBoss_", "Enemy_DeadHand", "Enemy_Stalchild", "Enemy_Poe",
                 # (12-07: each game's own, as Squadala keeps them: IsOwnPuzzle, IsHatchingEgg, SplitsAtZero, PartRules)
                 "Enemy_Scrub_Deku_Brothers", "Enemy_Scrub_ForestStage", "Enemy_Scrub_Business", "Enemy_Gohma_", "Enemy_Floormaster",
                 "Enemy_KotakeKoumeBattleManager", "Enemy_Leever_Big", "Enemy_Peahat_Larva"):
        check('"%s"' % name in en, "netplay_mobs.c: %s is shared (with HOS_NETPLAY_BOSSES off)" % name)
    # (the bosses and their parts only with HOS_NETPLAY_BOSSES=1, taken after the Enemy_ and _Dictionary test and before the
    # _Attention and boss names' refusals; their minions and Dead Hand's hands stay refused: tests/test_netplay_bosses.py)
    boss_in = "if (bosses && npb_kind(out_name) != NPB_NONE) return 1;"
    check(boss_in in en and en.index('strncmp(out_name, "Enemy_", 6)') < en.index(boss_in) < en.index('"_Attention"') and
          en.index(boss_in) < en.index("for (size_t k = 0; k < sizeof starts"), "netplay_mobs.c: a boss is shared without HOS_NETPLAY_BOSSES=1")
    alive = block(mobs, "static int alive(uint64_t a, int asleep) {")
    check("st == 4 || (asleep && st == 6)" in alive and "ACTOR_NODE + NODE_OWNER) == a" in alive and "ACTOR_VTABLE" in alive and
          "#define ACTOR_VTABLE 0x84b45e18ULL" in mobs, "netplay_mobs.c: an actor is written without Squadala's Alive")
    for define, addr in (("SET_MATRIX_FN", "0x804e6580ULL"), ("PLAY_FN", "0x802222a0ULL"), ("SET_FRAME_FN", "0x837d5d70ULL"),
                         ("DELETE_FN", "0x800c6490ULL"), ("FRAME_RARE_RETURN", "0x80706ddcULL")):
        check("#define %s %s" % (define, addr) in mobs, "netplay_mobs.c: %s is not %s" % (define, addr))
    pose = block(mobs, "static void put_pose(Ctx *c, const NpmShow *w) {")
    check(pose.index("memcpy(GP(w->actor + 0x31c), m, sizeof m);") < pose.index("call(c, SET_MATRIX_FN, w->actor, 0);") and
          "float m[12];" in pose, "netplay_mobs.c: a copy's place is not its 48 bytes then the game's setter")
    play = block(mobs, "static int put_play(Ctx *c, const NpmShow *w, int64_t now) {")
    check("if (!strcmp(now_name, w->anim)) return 0;" in play and "NPM_FRAME_SLACK" in play and "call(c, PLAY_FN, req, 0);" in play and
          "call_at(c, SET_FRAME_FN, ctl, 0, 1, w->frame)" in play, "netplay_mobs.c: a play is not the game's request then its frame")
    check(play.index("if (npm_own_anim(&sync, w->key, now_name, now) || !w->anim[0]) return 0;") < play.index("if (!strcmp(now_name, w->anim)) return 0;") <
          play.index("call(c, PLAY_FN, req, 0);"), "netplay_mobs.c: a copy's own slot is not told to the rules each frame before a play")
    check("__atomic_fetch_and((uint32_t *)GP(a[i].actor + FLAGS), ~WARP_BIT" in mobs and "#define WARP_BIT (1u << 23)" in mobs and
          "#define FLAGS 0x4a8" in mobs, "netplay_mobs.c: a copy let go keeps the setter's mark")
    words = re.search(r"static const uint32_t hit_template\[NPM_RECORD\] = \{([^}]*)\};", mobs)
    check(words and [int(w, 16) for w in re.findall(r"0x[0-9a-f]+", words.group(1))] == HIT_TEMPLATE,
          "netplay_mobs.c: the hit template is not Squadala's kHitTemplate as it is")
    rep = block(mobs, "static int replay(const NpmLife *l, uint64_t link, uint64_t *print, uint32_t copy[NPM_TAKEN]) {")
    order = [rep.index(s) for s in ("memcpy(GP(life + LIFE_HEADER), header", "memcpy(GP(life + LIFE_AMOUNT), amount",
                                    "memcpy(GP(life + LIFE_RECORD), rec", "LIFE_RECORD + 4 * REC_PRESENT), 1u")]
    check(order == sorted(order) and "rec[REC_PRESENT] = 0;" in rep, "netplay_mobs.c: the hit is not written header, amount, record, present last")
    check("const uint32_t header[4] = {rec[REC_KIND], rec[REC_KIND + 1], rec[REC_ID_AGAIN], 2};" in rep and
          "const int32_t amount[2] = {4, l->amount};" in rep, "netplay_mobs.c: the hit's header or amount is not Squadala's")
    # (12-07, the lab's first copy run: our Link named as a replay's attacker made the copy's fall our own hit, sent back to the
    # owner, whose next sample then had the copy replay again: Squadala's replay-handle-0122 names the puppet or none; a killing
    # hit naming none was refused eight times running, so a kill names our Link, as Squadala's row 177)
    check("uint64_t attacker = l->lethal ? link : l->hitter ? hos_netplay_puppet_actor(l->hitter) : 0;" in rep and
          "if (attacker && !alive(attacker, 1)) attacker = 0;" in rep and "attacker_handle(attacker, &handle, &id);" in rep,
          "netplay_mobs.c: a replayed hit's attacker is not our Link for a kill, else the hitter's puppet or none")
    check("memcpy(copy, rec + REC_KIND, 4 * TAKEN_WORDS);" in rep and "npm_life_copy(&sync, l->key, copy);" in mobs,
          "netplay_mobs.c: the copy a replay leaves in its step is not given to the rules")
    check("rec[REC_FROM + 2] ^= 1u" in rep, "netplay_mobs.c: a replay may equal the copy the step keeps (its take not told)")
    rd = block(mobs, "static void read_enemy(uint64_t a, NpmRead *r) {")
    check("r->record[0] = r->record[1] = r->record[REC_PRESENT] = 0;" in rd and "LIFE_TAKEN" in rd and "0x10c" in rd and "0xd4" in rd and
          "r->has_taken = 1, memcpy(r->taken, again, sizeof r->taken);" in rd,
          "netplay_mobs.c: an enemy's read misses its hit record (words 0, 1, 3 zeroed), the step's copy or its animation")
    check("hos_region_alloc(B_SIZE" in mobs and "0x814e6c90" not in mobs and "malloc" not in mobs.lower().replace("never the game's malloc", ""),
          "netplay_mobs.c: guest memory not from hos_region_alloc")
    frame = block(mobs, "void hos_netplay_mobs_frame(Ctx *c, int event, int64_t map, uint32_t scene, unsigned variant) {")
    check('share = !getenv("HOS_NETPLAY_MOBS") || atoi(getenv("HOS_NETPLAY_MOBS")) != 0;' in frame and "if (!share && !probe) return;" in frame and
          'getenv("HOS_NETPLAY_MOB_PROBE")' in frame, "netplay_mobs.c: not on unless HOS_NETPLAY_MOBS=0 (or the probe)")
    # (12-07, the lab: the hold's hook ran for other BSA components, never a copy's: off unless asked, as Squadala has it)
    check("static int checked, share, probe, hold_mode = 0;" in frame, "netplay_mobs.c: the brain hold is on without HOS_NETPLAY_MOB_HOLD")
    check("c->x[30] == FRAME_RARE_RETURN" in frame, "netplay_mobs.c: twice in a frame when the frame's head fires twice")
    check("#define SCAN_NS 250000000LL" in mobs and "#define STEP_NS 50000000LL" in mobs and "now >= next_scan" in frame,
          "netplay_mobs.c: the walk is not 4 times a second, or the reads 20")
    pause = frame[frame.index("if (paused) {"):frame.index("if (session) {   /* (the deletes")]
    check("hos_netplay_mobs_hold_set(held, n_held, hold_and, hold_or);" in pause and "return;" in pause,
          "netplay_mobs.c: the pause menu does more than keep the copies held")
    check("is_enemy(w->actor, w->key, 0)" in frame and "if (!event) {" in frame, "netplay_mobs.c: a copy is written unchecked, or during an event")
    check("if (is_enemy(out.deletes[i].actor, out.deletes[i].key, 1)) call(c, DELETE_FN, out.deletes[i].actor, 0)" in frame,
          "netplay_mobs.c: a delete is asked unchecked, or not of an asleep one (one killed before we came, far off)")
    check('#include "netplay_mob_counted.h"' in mobs and "r->counted = counted(a);" in mobs and "o->counted = r->counted;" in sync and
          "o->before_came = before && !o->counted;" in sync,
          "netplay_mobs.c: an enemy a locked room counts, killed before we came, is taken away quietly (its room would stay locked)")
    counted_h = (HOST / "netplay_mob_counted.h").read_text(encoding="utf-8")
    hashes = [int(h, 16) for h in re.findall(r"0x([0-9a-f]{16})ULL", counted_h)]
    check(len(hashes) > 50 and hashes == sorted(set(hashes)) and 0x16bf797c856ddcc9 in hashes and 0x01fa0074fddbc182 in hashes,
          "netplay_mob_counted.h: not the counted enemies, ascending (the Forest Temple's Stalfos, Dodongo's Cavern's Lizalfos)")
    sets = mobs[mobs.index("/* ---- a dungeon's sets (Amber, 12-11) ----"):mobs.index("/* (still that enemy: alive and its placement's")]
    check('"InsideTheDekuTree"' in sets and '"GanonCastle"' in sets and '"Enemy_Beamos"' in sets and '"Enemy_Skulltula"' in sets and
          '"Enemy_Dekubaba"' in sets and "return in_dungeon && !boss && !counted(actor) && !never_set(name);" in sets,
          "netplay_mobs.c: a set has a boss, an enemy a locked room counts, a Beamos, a Gold Skulltula or a Deku Baba (Amber: never)")
    check("if (session && in_set(name, a, boss)) r.maker = (uint8_t)self, r.placed = key, key = npm_set_key(key, (uint8_t)self);" in frame and
          "npm_walk_seen(&sync, k->key, k->actor, k->name, &r, now);" in frame and "if (act && in_dungeon) set_copies_step(c, now, probe), hatch_step(c, session, scene, now, probe);" in frame,
          "netplay_mobs.c: our set not keyed as ours, our copies of the others' not walked, or made in the pause menu or an event")
    check("in_dungeon = dungeon_map();" in frame and "if (set_copies[i].phase == SC_LIVE && alive(set_copies[i].actor, 1)) call(c, DELETE_FN, set_copies[i].actor, 0);" in frame,
          "netplay_mobs.c: a dungeon not read at a new map, or our copies of the others' sets kept past another join in the same map")
    check("npm_set_key(h, sync.self) == key) || set_copy_is(a, key)" in mobs,
          "netplay_mobs.c: ours in our set or our copy of another's not told an enemy (not placed, played, held or deleted)")
    own = block(mobs, "static void own_read(const NpmShow *w, int64_t now) {")
    check("} else\n                own_read(w, now);" in frame and "sync.o[i].boss == NPB_NONE) return;" in own and
          "if (!npm_event_anim(now_name)) return;" in own and "npm_own_anim(&sync, w->key, now_name, now);" in own and "put_pose" not in own and
          "PLAY_FN" not in own, "netplay_mobs.c: in our own event a boss copy's own intro is not told to the rules, or is written")
    check("npm_walk_seen(&sync, key, a, name, &r, now)" in frame and "if (!key || key == ~0ULL) continue;" in frame and
          "if (!r.has_life && !boss) continue;" in frame and "const int boss = bosses ? npb_kind(name) : NPB_NONE;" in frame,
          "netplay_mobs.c: an enemy the game made, or one with no life, is followed (a boss's alone with HOS_NETPLAY_BOSSES=1)")
    check("NPM_MISSED" in frame and "#define NPM_MISSED 2" in (HOST / "netplay_mobs_sync.h").read_text(encoding="utf-8"),
          "an enemy is gone after one walk missed it")
    check("hos_netplay_mobs_watch(share);" in frame and "hos_netplay_mobs_deletes(gone, 64)" in frame,
          "netplay_mobs.c: the game's delete requests are not told from away")

    # the hooks' host side and the frame's head
    hold = block(hooks, "uint32_t hos_netplay_mobs_hold(uint64_t component, uint32_t bits) {")
    check("if (s & 1) return bits;" in hold and "__atomic_thread_fence(__ATOMIC_ACQUIRE);" in hold and
          "__atomic_load_n(&hold_seq, __ATOMIC_RELAXED) != s" in hold and "hos_log" not in hooks,
          "netplay_mobs_hooks.c: the hold is not read under the sequence lock, or logs")
    hf = block(pup, "void hos_netplay_frame(Ctx *c) {")
    check(hf.index("hos_netplay_mobs_beat();") < hf.index("if (!in_map || strcmp(map, map_now)) {"),
          "netplay_puppet.c: the frame's head does not beat before anything else")
    change = hf[hf.index("if (!in_map || strcmp(map, map_now)) {"):hf.index("map_since = now;")]
    check("hos_netplay_mobs_hold_set(NULL, 0, ~0u, 0);" in change, "netplay_puppet.c: a new map keeps the old one's held enemies")
    check("hos_netplay_save_frame(c, event, map_since, scene_now, variant_now);\n    hos_netplay_mobs_frame(c, event, map_since, scene_now, variant_now);"
          in hf, "netplay_puppet.c: the enemies are not run each frame after the save, with the place's scene and the map's variant")
    check("uint64_t hos_netplay_puppet_actor(int id) {" in pup and "__atomic_load_n(&live_actor[id], __ATOMIC_RELAXED)" in pup,
          "netplay_puppet.c: a player's puppet is not given to the enemies")

    # the lift
    check(re.search(r"import oot_enemies[^\n]*\n\s+oot_enemies\.install\(L, img, next\(\(m\[\"build_id\"\] for m in meta\[\"modules\"\] "
                    r"if m\[\"name\"\] == \"main\"\), \"\"\)\)", lift) and lift.index("oot_enemies.install") > lift.index("if a.standalone:"),
          "nx2/lift.py does not install nx2/oot_enemies.py in the standalone lift with main's build id")
    check('"oot_enemies.py"' in fastfp, "nx2/fastfp.py: nx2/oot_enemies.py is not in PATCH_SOURCES")


class Image:
    def __init__(self, words):
        self.words = words

    def word(self, pc):
        return self.words[pc]


class Lifter:
    def __init__(self, entries=()):
        self.after = {}
        self.entries = set(entries)


SITES = [0x800c65d0, 0x80389dfc, 0x804bdcb0, 0x804bdcbc, 0x804bed0c]


def check_install():
    words = {oot_enemies.MAIN + off: w for _, _, checks, _ in oot_enemies.HOOKS for off, w in checks}
    check(words[0x80389dfc] == 0x79418aa8 and words[0x80389df8] == 0xd63f0100 and words[0x800c65d0] == 0xf94002c0,
          "nx2/oot_enemies.py: the hold or the delete is not at Squadala's words")
    check(words[0x804bdcb0] == 0x0b090149 and words[0x804bdcbc] == 0x0aa97d29 and words[0x804bdcc0] == 0x35006eaa and
          words[0x804bed0c] == 0x8b080260 and words[0x804bed10] == 0x97fffa68 and words[0x804bed18] == 0x54ff800b and
          words[0x804bdd18] == 0xb95d1e68, "nx2/oot_enemies.py: the Life step's S, P or R is not at Squadala's words (patch 0007)")
    L = Lifter()
    check(oot_enemies.install(L, Image(words), oot_enemies.BUILD_ID) == 5, "nx2/oot_enemies.py: not all five hooks in the supported build")
    check(sorted(L.after) == SITES, "nx2/oot_enemies.py: the hooks are not after main+0xa65d0, 0x369dfc, 0x49dcb0, 0x49dcbc and 0x49ed0c")
    check("hos_netplay_mobs_hold(c->x[21], np_was)" in L.after[0x80389dfc] and "c->x[0] = np_now" in L.after[0x80389dfc],
          "nx2/oot_enemies.py: the hold does not give w0 back")
    check("hos_netplay_mobs_delete(c->x[19], c->x[20])" in L.after[0x800c65d0], "nx2/oot_enemies.py: the delete does not give x19, x20")
    check("c->x[9] = (uint32_t)hos_netplay_mobs_life_step(c->x[19], np_life, (int32_t)(uint32_t)c->x[9]);" in L.after[0x804bdcb0] and
          "recomp_load64(c, c->x[19] + 7184)" in L.after[0x804bdcb0], "nx2/oot_enemies.py: S does not give the step its sum back (w9)")
    check("c->x[10] = 0;" in L.after[0x804bdcbc], "nx2/oot_enemies.py: P does not clear w10 (the stops)")
    check("{ c->x[0] = 0; goto L_804bdd18; }" in L.after[0x804bed0c], "nx2/oot_enemies.py: R does not go on where no revive goes (w0 0)")
    L = Lifter()
    check(oot_enemies.install(L, Image(words), "0" * 40) == 0 and not L.after, "nx2/oot_enemies.py: hooks in another build")
    bad = dict(words)
    bad[oot_enemies.MAIN + 0xa65cc] ^= 1
    L = Lifter()
    L.after[0x80389dfc] = "/* before */"
    check(oot_enemies.install(L, Image(bad), oot_enemies.BUILD_ID) == 4 and 0x800c65d0 not in L.after and
          L.after[0x80389dfc].startswith("/* before */\n"), "nx2/oot_enemies.py: a hook whose words differ is put in, or what was there lost")
    L = Lifter()
    check(oot_enemies.install(L, Image({}), oot_enemies.BUILD_ID) == 0, "nx2/oot_enemies.py: a hook with no words read is put in")
    for cut in (0x49dd18, 0x49ed04):   # (R's goto would leave the lifted function at an entry of its own: R alone left out)
        L = Lifter(entries={oot_enemies.MAIN + cut})
        check(oot_enemies.install(L, Image(words), oot_enemies.BUILD_ID) == 4 and 0x804bed0c not in L.after and 0x804bdcb0 in L.after,
              "nx2/oot_enemies.py: R is put in though main+%#x is an entry (its goto leaves the function)" % cut)


def build_and_run(cc, tmp, name, source, files):
    src, exe = tmp / (name + ".c"), tmp / name
    src.write_text(source, encoding="utf-8", newline="\n")
    windows = os.name == "nt"
    extra = {"creationflags": subprocess.CREATE_NO_WINDOW | subprocess.BELOW_NORMAL_PRIORITY_CLASS} if windows else {}
    build = subprocess.run([cc, "-std=c11", "-Wall", "-Wextra", "-Werror", "-I", str(HOST), str(src), *[str(f) for f in files],
                            "-o", str(exe), "-lm"], **extra)
    check(build.returncode == 0, f"{name} did not compile: see the compiler's output above")
    run = subprocess.run([str(exe)], capture_output=True, text=True, encoding="utf-8", **extra)
    print(run.stderr, end="")
    check(run.returncode == 0, f"{name}'s checks failed")
    return run.stdout


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--cc", default=os.environ.get("CC", "gcc"))
    a = p.parse_args()
    check_source()
    check_install()
    hooks = HOOKS.replace("HOLD_TEXT", oot_enemies.HOLD_TEXT).replace("DELETE_TEXT", oot_enemies.DELETE_TEXT)
    hooks = hooks.replace("LIFE_STEP_TEXT", oot_enemies.LIFE_STEP_TEXT).replace("LIFE_STOPS_TEXT", oot_enemies.LIFE_STOPS_TEXT)
    hooks = hooks.replace("LIFE_REVIVE_TEXT", oot_enemies.LIFE_REVIVE_TEXT)
    with tempfile.TemporaryDirectory(prefix="netplay-mobs-") as t:
        tmp = Path(t).resolve()
        rules = build_and_run(a.cc, tmp, "mobs_rules", RULES, [HOST / "netplay_mobs_sync.c"])
        hooked = build_and_run(a.cc, tmp, "mobs_hooks", hooks, [HOST / "netplay_mobs_hooks.c"])
    check("RULES 0" in rules and "HOOKS 0" in hooked, "a harness did not finish")
    print("PASS: netplay mobs: the owner's samples, a copy's place, life, hits and death, epochs, asks and hand-overs, HERE and away, "
          "an old server; the hold and the delete hooks; the game side, the network and the lift read")


if __name__ == "__main__":
    main()
