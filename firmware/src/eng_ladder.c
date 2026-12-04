/* SPDX-License-Identifier: MIT */
/* LADDER: a classic three-oscillator mono synth voice into a 4-pole transistor-ladder low-pass.
 *
 * The voice: OSC 1 at the note, OSC 2 detuned up by DTN cents, OSC 3 at the O3 interval (default an octave
 * down) detuned down by DTN, all three on one WAVE (or MIX: saw / square / triangle, one each), plus noise.
 * The mixer can be driven into a soft overload (DRV), the way players push a mixer into the filter.
 *
 * The filter: four one-pole stages with global negative feedback (k = RES, self-oscillating near the top),
 * solved without the unit delay in the loop (zero-delay feedback, Zavalishin's topology-preserving
 * transform) so the cutoff and resonance are where the knobs say at any cutoff. The feedback path goes
 * through a tanh, which keeps self-oscillation bounded and gives the resonance its round, squashed sound.
 * Resonance thins the bass of a real ladder; part of that loss is made up at the input (as most ladder
 * emulations do) so a resonant bass still has a bottom.
 *
 * Fixed point, no float, no allocation, no library calls: the same rules as the other engines. The filter's
 * coefficients are Q30 and its states carry 8 bits below the signal (a closed-down ladder's per-stage gain is
 * tiny: at the lowest cutoffs G is ~0.003, which Q15 would round away), multiplied in 64 bits as FM6 does.
 *   ph[0..2] the three oscillator phases; s[0..3] the four filter stages (signal << 8); s[4] the noise state.
 *   keep = 0x0F: a retrigger (legato) keeps the filter ringing; MONO presets glide through the host. */
static const char *const N_LADDER_WAVE[] = {"SAW", "SQR", "TRI", "PLS", "MIX"};

#define LADDER_LIM (60000 << 8)   /* a stage's state: signal << 8 (the 64-bit products have room to spare) */

static void ladder_note_on(track_t *t, voice_t *v)
{
    (void)t;
    v->ph[1] = v->ph[0] + 0x2A000000u;               /* free-running feel: the three start apart */
    v->ph[2] = v->ph[0] + 0x95000000u;
    v->s[0] = v->s[1] = v->s[2] = v->s[3] = 0;
    if (!v->s[4])
        v->s[4] = 0x2468ACE + (int32_t)v->age;
}

static inline int32_t ladder_wave(uint32_t w, uint32_t ph, uint32_t inc)
{
    switch (w) {
    case 1:  return osc_pulse(ph, inc, 0x80000000u);
    case 2:  return osc_tri(ph);
    case 3:  return osc_pulse(ph, inc, 0x40000000u);          /* narrow (25 %) pulse */
    default: return osc_saw(ph, inc);
    }
}

static inline int32_t ladder_lim(int32_t x) { return clamp(x, -LADDER_LIM, LADDER_LIM); }
/* rounded to nearest: plain shifts round down, and a closed-down ladder (its gain from a state to the output
 * ~1 / G) would build that bias up into an offset */
static inline int32_t mulq30(int32_t a, int32_t b) { return (int32_t)(((int64_t)a * b + (1 << 29)) >> 30); }

/* one stage of the ladder (a TPT one-pole): input u and state s both signal << 8, G Q30 */
static inline __attribute__((always_inline)) int32_t ladder_stage(int32_t u, int32_t *s, int32_t G)
{
    int32_t v = mulq30(u - *s, G), y = v + *s;
    *s = ladder_lim(y + v);
    return y;
}

/* The filter, shared with P5 (eng_p5.c): coefficients once a block from a cutoff (0..127 << 8) and RES (0..127), then
 * one sample at a time. x in: the mix at the filter's level, signal << 8 (with comp applied); out: signal units. */
typedef struct {
    int32_t G, B, G4, c1, c2, c3, k, inv, comp;
} ladder_coef_t;

static void ladder_coefs(int32_t cut, int32_t res, ladder_coef_t *c)
{
    int32_t ci = cut >> 8, g = SVF_G[ci];
    if (ci < 127)
        g += ((SVF_G[ci + 1] - g) * (cut & 255)) >> 8;        /* g = tan(pi fc / FS), Q12 */
    /* the one-pole gain G = g / (1 + g) in Q30, in two 32-bit divisions (no 64-bit division) */
    uint32_t dg = 4096u + (uint32_t)g, q = ((uint32_t)g << 16) / dg, r = ((uint32_t)g << 16) - q * dg;
    int32_t G = (int32_t)((q << 14) + ((r << 14) / dg));
    int32_t B = (1 << 30) - G;                                /* 1 / (1 + g) */
    int32_t G2 = mulq30(G, G), G3 = mulq30(G2, G), G4 = mulq30(G3, G);
    int32_t k = res * 17000 / 127;                            /* feedback, Q12: 0 .. ~4.15 (oscillates past 4) */
    int32_t den = 32768 + (int32_t)(((int64_t)k * G4) >> 27); /* 1 + k G^4, Q15 */
    c->G = G;
    c->B = B;
    c->G4 = G4;
    c->c1 = mulq30(G3, B);
    c->c2 = mulq30(G2, B);
    c->c3 = mulq30(G, B);
    c->k = k;
    c->inv = (int32_t)((1u << 30) / (uint32_t)den) << 15;    /* 1 / (1 + k G^4), Q30 */
    c->comp = 4096 + (k >> 1);                                /* bass make-up: up to ~3x at full RES, Q12 */
}

static inline __attribute__((always_inline)) int32_t ladder_tick(int32_t x, int32_t *s, const ladder_coef_t *c)
{
    /* zero-delay feedback: the ladder's output this sample (signal << 8), then the input with its feedback */
    int32_t y4 = (int32_t)(((int64_t)c->G4 * x + (int64_t)c->c1 * s[0] + (int64_t)c->c2 * s[1] +
                            (int64_t)c->c3 * s[2] + (int64_t)c->B * s[3] + (1 << 29)) >> 30);
    int32_t u, y;
    y4 = mulq30(y4, c->inv);
    u = x - (int32_t)(((int64_t)c->k * y4) >> 12);            /* k Q12; both << 8 */
    u = softclip(clamp(u >> 8, -98304, 98304));               /* the feedback's tanh: about linear below half scale */
    y = ladder_stage(shl(u, 8), &s[0], c->G);
    y = ladder_stage(y, &s[1], c->G);
    y = ladder_stage(y, &s[2], c->G);
    return (ladder_stage(y, &s[3], c->G) + 128) >> 8;
}

static void ladder_render(track_t *t, voice_t *v, int32_t *out, uint32_t n, const vmod_t *m)
{
    const int16_t *p = t->p;
    uint32_t wave = (uint32_t)p[P_E0], i;
    uint32_t w1 = wave == 4u ? 0u : wave, w2 = wave == 4u ? 1u : wave, w3 = wave == 4u ? 2u : wave;
    int32_t det = p[P_E1], o3 = p[P_E2], mix = p[P_E3], res = p[P_E5], drv = p[P_E6], noise = p[P_E7];

    /* pitches: OSC 2 up by DTN cents, OSC 3 at its interval and down by DTN */
    uint32_t inc1 = m->inc;
    uint32_t inc2 = det ? cents_inc(m->pitch16, det, m->fine) : inc1;
    uint32_t inc3 = cents_inc(clamp(m->pitch16 + o3 * 16, 0, 2047), -det, m->fine);

    /* mixer: OSC 1 always, 2 and 3 brought in by MIX (0: OSC 1 alone, 127: all three at half) */
    int32_t g1 = 32767 - mix * 129, g23 = mix * 129;
    int32_t nz = noise * 180;
    int32_t dgain = 4096 + drv * 96;                          /* Q12: 1x .. ~4x into the overload */

    /* cutoff: the knob, the host's modulation (ENV -> FILTER, LFO), half keyboard tracking from C3 */
    int32_t cut = clamp((p[P_E4] << 8) + m->cutoff + ((v->pitch16 - 60 * 16) * 9), 0, 127 << 8);
    ladder_coef_t lc;
    ladder_coefs(cut, res, &lc);

    uint32_t ph0 = v->ph[0], ph1 = v->ph[1], ph2 = v->ph[2];
    int32_t st[4] = {v->s[0], v->s[1], v->s[2], v->s[3]}, nst = v->s[4];

    for (i = 0; i < n; i++) {
        int32_t a = ladder_wave(w1, ph0, inc1), b = ladder_wave(w2, ph1, inc2), c = ladder_wave(w3, ph2, inc3);
        int32_t x, y;
        ph0 += inc1;
        ph1 += inc2;
        ph2 += inc3;
        x = mulq15(a, g1) + mulq15(b + c, g23);               /* up to ~1.5 x full scale */
        if (nz)
            x += mulq15((int32_t)(noise32(&nst) >> 17) - 16384, nz);
        if (drv)
            x = softclip((x * (dgain >> 4)) >> 8);            /* the mixer overload (x stays well under 2^23) */
        x = (x * lc.comp) >> 6;                               /* to the filter's level (1/4) with the make-up gain, << 8 */
        y = ladder_tick(x, st, &lc);

        out[i] += voice_amp(soft_knee(y, 16000) * 2, m, i) * 2;
    }
    v->ph[0] = ph0;
    v->ph[1] = ph1;
    v->ph[2] = ph2;
    v->s[0] = st[0];
    v->s[1] = st[1];
    v->s[2] = st[2];
    v->s[3] = st[3];
    v->s[4] = nst;
}

/*                 WAVE DTN  O3  MIX  CUT  RES  DRV  NOIS     ATK DEC SUS REL  fenv mono */
static const preset_t LADDER_PRESETS[] = {
    {"FAT BASS",  {0,  7, -12,  90,  40,  35,  30,   0}, { 0, 55,  70, 20}, 40, 1, FX(5, 0, 0, 10), PAT(2)},
    {"LEAD",      {0, 10,   0,  80,  70,  45,  45,   0}, { 2, 70, 100, 40}, 25, 1, FX(0, 10, 40, 30), PAT(4)},
    {"FUNK BASS", {1,  5, -12,  60,  30,  70,  20,   0}, { 0, 45,  10, 15}, 60, 1, FX(0, 0, 0, 5), PAT(2)},
    {"SUB THUMP", {2,  0, -12, 100,  35,  10,  10,   0}, { 0, 50,  80, 15}, 20, 1, FX(0, 0, 0, 5), PAT(8)},
    {"SQUELCH",   {0,  0,   0,   0,  25, 115,  40,   0}, { 0, 50,  20, 25}, 63, 1, FX(10, 0, 45, 15), PAT(1)},
    {"BRASSY",    {4,  9,  12,  70,  50,  25,  15,   0}, {30, 70,  90, 40}, 35, 1, FX(0, 20, 20, 35), PAT(6)},
    {"WHISTLE",   {2,  0,   0,   0,  45, 127,   0,  10}, {15, 80, 110, 50}, 10, 1, FX(0, 20, 40, 50), PAT(4)},
    {"PLUCKER",   {3,  6,  12,  50,  42,  50,  25,   0}, { 0, 60,   0, 35}, 55, 1, FX(0, 10, 50, 30), PAT(3)},
};

static const engine_t ENG_LADDER = {
    .name = "LADDER",
    .page_title = {"OSC", "FLT"},
    .edit = {
        {"WAVE", F_ENUM, 0, 4, 0, N_LADDER_WAVE, 0},
        {"DTN", F_INT, 0, 60, 7, 0, "ct"},
        {"OSC3", F_SEMI, -24, 24, -12, 0, 0},
        {"MIX", F_PCT, 0, 127, 80, 0, 0},
        {"CUT", F_CUTOFF, 0, 127, 50, 0, 0},
        {"RES", F_PCT, 0, 127, 40, 0, 0},
        {"DRV", F_PCT, 0, 127, 20, 0, 0},
        {"NOIS", F_PCT, 0, 127, 0, 0, 0},
    },
    .presets = LADDER_PRESETS,
    .npresets = NELEM(LADDER_PRESETS),
    .note_on = ladder_note_on,
    .render = ladder_render,
    .knob = {P_E4, P_E5, P_E6, P_REL},
    .poly = 4,                   /* three oscillators and a 4-pole filter a voice: four at most */
    .keep = 0x0F,                /* the filter */
};
