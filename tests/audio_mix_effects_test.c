/* Authored mixes, packets and samples around the splitter destinations' filters and their setter. No audio device or game is
   opened. Run with HOS_AUDIO_EFFECTS=0 it checks that the filters leave the samples as they were. ((Triforce, 12-08) the
   reverb's, delay's and biquad filter's checks are tests/audio_effects_test.c's now, on the console's processing) */
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { uint64_t x[32]; uint8_t vreg[32][16]; } Ctx;
static _Alignas(8) uint8_t guest[65536];
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL:%d %s\n", __LINE__, #x); exit(1); } } while (0)
static void *guest_ptr(uint64_t address) { CHECK(address < sizeof guest); return guest + address; }
#define GP(a) guest_ptr(a)
#define G64(a) (*(uint64_t *)GP(a))
#define G32(a) (*(uint32_t *)GP(a))
#define ARG(n) (c->x[n])
#define RET(v) (c->x[0] = (uint64_t)(v))
#define HLE(sym) void imp_##sym(Ctx *c)
#define AUT(...) ((void)0)
static void hos_log(const char *format, ...) { (void)format; }

/* Single-threaded test boundaries: the lock is checked for balance only. */
static int lock_depth;
static void au_lock(void) { CHECK(lock_depth++ == 0); }
static void au_unlock(void) { CHECK(--lock_depth == 0); }

#include "actual_audio_effects.inc"

/* the voice's source: one authored sample a frame (render_voice's resampler at 1.0 hands them through a frame late) */
static float tone[4096];
static int tone_pos;
static int silent_voice = -1;   /* (this voice plays silence) */
static int next_source_frame(Voice *v) {
    if (v - voices == silent_voice) { v->cur[0] = 0; return 1; }
    v->cur[0] = tone[tone_pos++ % 4096];
    return 1;
}

#define PI 3.14159265358979f
enum { CONFIG = 0x10, MIX0 = 0x40, MIX1 = 0x50, BQ = 0x100, DL = 0x110, RV = 0x120, SPLIT = 0x130, PACKET = 0x200,
       IN_CH = 0x300, OUT_CH = 0x310, BUFFER = 0x1000 };
static int effects;   /* (HOS_AUDIO_EFFECTS: what this run expects) */

static Ctx call(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6) {
    Ctx c;
    memset(&c, 0, sizeof c);
    c.x[0] = a0; c.x[1] = a1; c.x[2] = a2; c.x[3] = a3; c.x[4] = a4; c.x[5] = a5; c.x[6] = a6;
    return c;
}
static Ctx with_float(uint64_t obj, float f) {
    Ctx c = call(obj, 0, 0, 0, 0, 0, 0);
    memcpy(&c.vreg[0][0], &f, 4);
    return c;
}
static void reset(void) {
    memset(guest, 0, sizeof guest);
    memset(mixes, 0, sizeof mixes);
    memset(splitters, 0, sizeof splitters);
    memset(voices, 0, sizeof voices);
    memset(reverbs, 0, sizeof reverbs);
    ncmds = 0;
    for (int m = 0; m < 2; m++) mixes[m].used = 1, mixes[m].buffers = 2, mixes[m].volume = 1.0f;
    put_handle(MIX0, K_MIX, 0);
    put_handle(MIX1, K_MIX, 1);
}
static void channels(const int8_t *in, const int8_t *out, int n) {
    memcpy(GP(IN_CH), in, (size_t)n);
    memcpy(GP(OUT_CH), out, (size_t)n);
}
static void float_packet(int on, const float coefs[5]) {
    uint8_t packet[24];
    memset(packet, 0xa5, sizeof packet);
    packet[0] = (uint8_t)on;
    memcpy(packet + 4, coefs, 5 * sizeof *coefs);
    memcpy(GP(PACKET), packet, sizeof packet);
}
static float rms(const float *x, int n) {
    double e = 0;
    for (int i = 0; i < n; i++) e += (double)x[i] * x[i];
    return (float)sqrt(e / n);
}

/* ---- a splitter destination's filter, through render_voice to the destination's mix ---------------------------- */
static float splitter_level(int filter_on) {
    reset();
    Splitter *s = &splitters[0];
    s->used = 1; s->channels = 1; s->dests = 1; s->dest_mix[0] = 1;
    s->vol[0][0][0] = s->ramp[0][0][0] = 1.0f;
    put_handle(SPLIT, K_SPLITTER, 0);
    /* a one-pole low pass, y = 0.1 x + 0.9 y': a tone at half the rate comes out at 0.1 / 1.9 */
    float_packet(filter_on, (const float[]){0.1f, 0, 0, 0.9f, 0});
    Ctx c = call(SPLIT, 0, MIX1, 1, PACKET, 0, 0);
    imp__ZN2nn5audio32SetSplitterBiquadFilterParameterEPNS0_12SplitterTypeEiPNS0_10SubMixTypeEiRKNS0_22TBiquadFilterParameterIfEE(&c);
    CHECK(ncmds == 1 && !s->bq_on[0][1]);   /* (queued, applied at the update) */
    commit();
    CHECK(s->bq_on[0][1] == filter_on && !s->bq_on[0][0]);
    Voice *v = &voices[0];
    v->used = 1; v->channels = 1; v->rate = RATE; v->pitch = 1; v->volume = v->ramp_volume = 1;
    v->state = PLAY_STARTED; v->dest_kind = DEST_SPLITTER; v->dest = 0;
    for (int i = 0; i < 4096; i++) tone[i] = i & 1 ? -1.0f : 1.0f;
    tone_pos = 0;
    float level = 0;
    for (int frame = 0; frame < 10; frame++) {
        memset(mixes[1].buf, 0, sizeof mixes[1].buf);
        render_voice(v);
        level = rms(mixes[1].buf[0] + 16, FRAME - 16);
    }
    return level;
}
/* Two voices through one splitter destination with its low pass on: the filter's history is each voice's own. The
   first plays a steady 1.0, the second silence: with one history in the splitter the second voice's samples came out of
   the first one's filter state, and the first one's level was taken down by the second's zeros */
static void splitter_voices(void) {
    reset();
    Splitter *s = &splitters[0];
    s->used = 1; s->channels = 1; s->dests = 1; s->dest_mix[0] = 1;
    s->vol[0][0][0] = s->ramp[0][0][0] = 1.0f;
    put_handle(SPLIT, K_SPLITTER, 0);
    float_packet(1, (const float[]){0.1f, 0, 0, 0.9f, 0});
    Ctx c = call(SPLIT, 0, MIX1, 0, PACKET, 0, 0);
    imp__ZN2nn5audio32SetSplitterBiquadFilterParameterEPNS0_12SplitterTypeEiPNS0_10SubMixTypeEiRKNS0_22TBiquadFilterParameterIfEE(&c);
    commit();
    for (int k = 0; k < 2; k++) {
        Voice *v = &voices[k];
        v->used = 1; v->channels = 1; v->rate = RATE; v->pitch = 1; v->volume = v->ramp_volume = 1;
        v->state = PLAY_STARTED; v->dest_kind = DEST_SPLITTER; v->dest = 0;
    }
    for (int i = 0; i < 4096; i++) tone[i] = 1.0f;
    tone_pos = 0;
    silent_voice = 1;
    float first = 0;
    for (int frame = 0; frame < 10; frame++) {
        memset(mixes[1].buf, 0, sizeof mixes[1].buf);
        render_voice(&voices[0]);
        first = mixes[1].buf[0][FRAME - 1];
        memset(mixes[1].buf, 0, sizeof mixes[1].buf);
        render_voice(&voices[1]);
        for (int i = 0; i < FRAME; i++) CHECK(mixes[1].buf[0][i] == 0.0f);   /* (silence in, silence out) */
    }
    silent_voice = -1;
    CHECK(fabsf(first - 1.0f) < 0.001f);   /* (a steady 1.0 through y = 0.1 x + 0.9 y' settles at 1.0, filtered or not) */
    /* the filter turned off and on again starts over in the voices: nothing of the level it had settled at */
    float_packet(0, (const float[]){0.1f, 0, 0, 0.9f, 0});
    c = call(SPLIT, 0, MIX1, 0, PACKET, 0, 0);
    imp__ZN2nn5audio32SetSplitterBiquadFilterParameterEPNS0_12SplitterTypeEiPNS0_10SubMixTypeEiRKNS0_22TBiquadFilterParameterIfEE(&c);
    float_packet(1, (const float[]){0.1f, 0, 0, 0.9f, 0});
    c = call(SPLIT, 0, MIX1, 0, PACKET, 0, 0);
    imp__ZN2nn5audio32SetSplitterBiquadFilterParameterEPNS0_12SplitterTypeEiPNS0_10SubMixTypeEiRKNS0_22TBiquadFilterParameterIfEE(&c);
    commit();
    memset(mixes[1].buf, 0, sizeof mixes[1].buf);
    render_voice(&voices[0]);
    if (effects) CHECK(fabsf(mixes[1].buf[0][0] - 0.1f) < 0.001f);
    else CHECK(fabsf(mixes[1].buf[0][0] - 1.0f) < 0.001f);
}
static void splitter(void) {
    const float plain = splitter_level(0), filtered = splitter_level(1);
    CHECK(fabsf(plain - 1.0f) < 0.0001f);
    if (!effects) CHECK(filtered == plain);
    else CHECK(fabsf(filtered - 0.1f / 1.9f) < 0.001f);
    splitter_voices();
}

int main(void) {
    const char *e = getenv("HOS_AUDIO_EFFECTS");
    effects = !(e && atoi(e) == 0);
    CHECK(effects_on() == effects);
    splitter();
    reset();
    free(cmds);
    printf("PASS (%s): splitter filter\n",
           effects ? "effects on" : "HOS_AUDIO_EFFECTS=0: samples unchanged");
    return 0;
}
