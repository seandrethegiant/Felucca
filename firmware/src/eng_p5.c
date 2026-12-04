/* SPDX-License-Identifier: MIT */
/* P5: a classic five-voice polysynth voice: two oscillators into LADDER's 4-pole low-pass (eng_ladder.c), with
 * poly-mod, the routing that made that sound: the envelope and OSC B both bend OSC A.
 *
 *   WAVE  SAW (A and B saws) · PULS (both pulses at PW) · S+P (A saw and pulse together, B saw) · SYNC (A hard-synced
 *         to B: B sounds the note, A sits OSCB semitones above it and sweeps with PMOD, the classic sync lead)
 *   OSCB  B's interval in semitones (A's, in SYNC) · DTN  B detuned up in cents (the two-oscillator chorus)
 *   PW    the pulse width, 5 .. 95 %
 *   CUT RES  the ladder, as LADDER's (half keyboard tracking from C3; ENV -> FILTER through the host)
 *   PMOD  poly-mod from the envelope to A's pitch: up to 2 octaves above at the envelope's peak (brass blips,
 *         sync sweeps)
 *   XMOD  poly-mod from OSC B to A's pitch at audio rate, exponential as a voltage-controlled oscillator's (up to
 *         +-2 octaves at B's peaks, in 1/16 semitone steps through the pitch table): bells, clang, growl
 *
 * Fixed point, no float, no library calls in the loop (the filter's 64-bit multiplies as LADDER's).
 *   ph[0] A's phase, ph[1] B's; s[0..3] the filter's stages. keep = 0x0F: a retrigger keeps the filter ringing. */
static const char *const N_P5_WAVE[] = {"SAW", "PULS", "S+P", "SYNC"};

static void p5_note_on(track_t *t, voice_t *v)
{
    (void)t;
    v->ph[1] = v->ph[0] + 0x40000000u;               /* the two start apart: no phase-locked thud */
    v->s[0] = v->s[1] = v->s[2] = v->s[3] = 0;
}

static void p5_render(track_t *t, voice_t *v, int32_t *out, uint32_t n, const vmod_t *m)
{
    const int16_t *p = t->p;
    uint32_t wave = (uint32_t)p[P_E0], i;
    int32_t oscb = p[P_E1], det = p[P_E2], res = p[P_E5], pmod = p[P_E6], xmod = p[P_E7];
    uint32_t pw = 0x0CCCCCCDu + (uint32_t)p[P_E3] * 30436950u;     /* 5 % .. 95 % */
    int sync = wave == 3u;

    /* pitches: PMOD's sweep (the envelope, up to 381/16 st) on A; OSCB on B, or on A in SYNC */
    int32_t sweep = ((m->envq15 * pmod) >> 15) * 3;
    int32_t pa = m->pitch16 + sweep + (sync ? oscb * 16 : 0), pb = m->pitch16 + (sync ? 0 : oscb * 16);
    uint32_t inca = cents_inc(clamp(pa, 0, 2047), 0, m->fine);
    uint32_t incb = cents_inc(clamp(pb, 0, 2047), sync ? 0 : det, m->fine);
    int32_t xd = xmod * 384 / 127;                            /* 1/16 semitone at B's full scale: 0 .. 384 (2 octaves) */
    int32_t pa0 = clamp(pa, 0, 2047);
    int32_t ga = sync ? 26000 : 22000, gb = sync ? 8000 : 22000;

    int32_t cut = clamp((p[P_E4] << 8) + m->cutoff + ((v->pitch16 - 60 * 16) * 9), 0, 127 << 8);
    ladder_coef_t lc;
    ladder_coefs(cut, res, &lc);

    uint32_t pha = v->ph[0], phb = v->ph[1];
    int32_t st[4] = {v->s[0], v->s[1], v->s[2], v->s[3]};

    for (i = 0; i < n; i++) {
        int32_t a, b, x, y;
        uint32_t ia = inca;
        b = wave == 1u ? osc_pulse(phb, incb, pw) : osc_saw(phb, incb);
        phb += incb;
        if (xd)                                               /* B bends A's pitch by up to +-xd sixteenths */
            ia = pitch_inc((uint32_t)clamp(pa0 + ((b * xd) >> 15), 0, 2047));
        if (sync && phb < incb)                               /* B wrapped: A starts over with it */
            pha = 0;
        switch (wave) {
        case 1:  a = osc_pulse(pha, ia, pw); break;
        case 2:  a = (osc_saw(pha, ia) + osc_pulse(pha, ia, pw)) >> 1; break;
        default: a = osc_saw(pha, ia); break;
        }
        pha += ia;
        x = mulq15(a, ga) + mulq15(b, gb);                    /* up to ~1.34 x full scale */
        x = (x * lc.comp) >> 6;                               /* to the filter's level (1/4) with the make-up gain, << 8 */
        y = ladder_tick(x, st, &lc);
        out[i] += voice_amp(soft_knee(y, 16000) * 2, m, i) * 2;
    }
    v->ph[0] = pha;
    v->ph[1] = phb;
    v->s[0] = st[0];
    v->s[1] = st[1];
    v->s[2] = st[2];
    v->s[3] = st[3];
}

/*                   WAVE OSCB DTN  PW  CUT RES PMOD XMOD     ATK DEC SUS REL  fenv mono */
static const preset_t P5_PRESETS[] = {
    {"BRASS",     {0,   0,  8, 64,  40, 20,   6,   0}, {25, 60,  90, 40}, 45, 0, FX(0, 20, 20, 40), PAT(6)},
    {"SYNC LEAD", {3,  12,  0, 64,  80, 25,  80,   0}, { 0, 70, 100, 35}, 15, 1, FX(0, 10, 40, 30), PAT(4)},
    {"POLY PAD",  {2,   0, 12, 40,  55, 15,   0,   0}, {70, 90, 110, 80}, 20, 0, FX(0, 60, 20, 70), PAT(5)},
    {"CLAV",      {1,  12,  4, 25,  50, 30,   0,   0}, { 0, 40,   0, 20}, 50, 0, FX(0, 10, 30, 20), PAT(3)},
    {"BELLS",     {0,  19,  0, 64,  90, 10,   0,  70}, { 0, 80,   0, 70},  0, 0, FX(0, 30, 40, 60), PAT(6)},
    {"STRINGS",   {0,   0, 15, 64,  60, 10,   0,   0}, {60, 90, 115, 70}, 10, 0, FX(0, 50, 20, 60), PAT(5)},
    {"POLY BASS", {1, -12,  6, 50,  35, 40,   0,   0}, { 0, 50,  60, 15}, 50, 0, FX(5, 0, 0, 10), PAT(2)},
    {"GROWL",     {0,  -5,  0, 64,  45, 55,  30,  45}, { 5, 70,  80, 30}, 35, 0, FX(10, 0, 20, 20), PAT(4)},
};

static const engine_t ENG_P5 = {
    .name = "P5",
    .page_title = {"OSC", "MOD"},
    .edit = {
        {"WAVE", F_ENUM, 0, 3, 0, N_P5_WAVE, 0},
        {"OSCB", F_SEMI, -24, 24, 0, 0, 0},
        {"DTN", F_INT, 0, 60, 8, 0, "ct"},
        {"PW", F_PCT, 0, 127, 64, 0, 0},
        {"CUT", F_CUTOFF, 0, 127, 55, 0, 0},
        {"RES", F_PCT, 0, 127, 20, 0, 0},
        {"PMOD", F_PCT, 0, 127, 0, 0, 0},
        {"XMOD", F_PCT, 0, 127, 0, 0, 0},
    },
    .presets = P5_PRESETS,
    .npresets = NELEM(P5_PRESETS),
    .note_on = p5_note_on,
    .render = p5_render,
    .knob = {P_E4, P_E5, P_E6, P_E7},
    .poly = 5,                   /* five, as its namesake: two oscillators and a 4-pole filter a voice */
    .keep = 0x0F,                /* the filter */
};
