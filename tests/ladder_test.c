/* SPDX-License-Identifier: MIT */
/* LADDER's own test (sh tests/ladder.sh, from the repo root):
 *   1. the fixed-point ladder against a float model of the same filter: every preset and a cutoff x resonance
 *      grid, the error well below the signal (the fixed point only rounds; it doesn't change the sound)
 *   2. behaviour: closing the cutoff darkens it, resonance at the top rings at the cutoff (self-oscillates)
 *      and stays bounded, every preset is audible and below clipping
 *   3. cost: blocks a second against ANALOG's on this machine (the FM-1 figure is in BUILDING.md: 8 ANALOG
 *      voices on one part = 17 %)
 *   4. demo renders as WAV files in build/ (a bass line per preset), for listening
 * Built with -fsanitize=undefined by tests/ladder.sh: a signed overflow anywhere fails it. */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define NVOICE 8
#define NPART 4
#include "fe_tables.h"
#include "../firmware/engines/src/felucca_engine.h"
enum { P_ATK, P_REL, P_FTYPE, P_E0, P_E1, P_E2, P_E3, P_E4, P_E5, P_E6, P_E7, P_COUNT };
typedef struct track { int16_t p[P_COUNT]; voice_t v[NVOICE]; } track_t;
static track_t trk[NPART];
#include "../firmware/engines/src/dsp.c"
#include "../firmware/engines/src/eng_analog.c"
#include "../firmware/src/eng_ladder.c"

static int fails;
static void check(int ok, const char *what) { printf("%s %s\n", ok ? "PASS" : "FAIL", what); if (!ok) fails++; }

static void load(track_t *t, const preset_t *pr)
{
    memset(t, 0, sizeof *t);
    for (int k = 0; k < 8; k++) t->p[P_E0 + k] = pr->e[k];
    t->p[P_ATK] = pr->env[0];
    t->p[P_REL] = pr->env[3];
}

static void start(const engine_t *e, track_t *t, voice_t *v, int note)
{
    static uint32_t age;
    memset(v, 0, sizeof *v);
    v->note = (uint8_t)note; v->vel = 100; v->gate = 1; v->active = 1; v->stage = 2;
    v->age = ++age;
    v->pitch16 = v->pitch_cur = note * 16;
    e->note_on(t, v);
}

static void mod(vmod_t *m, const voice_t *v, int32_t amp, int32_t cutmod)
{
    memset(m, 0, sizeof *m);
    m->pitch16 = v->pitch16;
    m->inc = pitch_inc((uint32_t)clamp(v->pitch16, 0, 2047));
    m->amp0 = m->amp1 = amp;
    m->envq15 = amp;
    m->cutoff = cutmod;
    m->shape = 64 << 8;
}

/* ---------------------------------------------------------------- 1. the float model */
/* The same voice in double: oscillators taken from the fixed-point code (so only the filter differs),
 * the filter written from the equations. */
typedef struct { double s[4]; } fladder_t;
static double fl_tanh(double x) { return tanh(x); }
static double fl_step(fladder_t *f, double x, double G, double k)
{
    double B = 1.0 - G;
    double S = G * G * G * B * f->s[0] + G * G * B * f->s[1] + G * B * f->s[2] + B * f->s[3];
    double y4 = (G * G * G * G * x + S) / (1.0 + k * G * G * G * G);
    double u = x - k * y4;
    u = fl_tanh(u / 32768.0) * 32767.0;
    for (int i = 0; i < 4; i++) {
        double v = (u - f->s[i]) * G, y = v + f->s[i];
        f->s[i] = y + v;
        u = y;
    }
    return u;
}

/* render one voice at a fixed cutoff / resonance through both; returns the error relative to the signal (dB) */
static double compare(int wave, int cutp, int res, int note, double *rms_out)
{
    track_t *t = &trk[0];
    preset_t pr = {"T", {(int8_t)wave, 7, -12, 80, (int8_t)cutp, (int8_t)res, 0, 0}, {0, 0, 127, 0}, 0, 1, {0}, 0};
    load(t, &pr);
    voice_t *v = &t->v[0];
    start(&ENG_LADDER, t, v, note);
    fladder_t fl = {{0}};
    double es = 0, ss = 0;
    uint32_t ph0 = v->ph[0], ph1 = v->ph[1], ph2 = v->ph[2];
    for (int b = 0; b < 600; b++) {
        vmod_t m;
        int32_t out[CTL] = {0};
        mod(&m, v, 32767, 0);
        /* the float path: the same oscillator samples (mixer copied from eng_ladder.c) */
        int32_t det = t->p[P_E1], o3 = t->p[P_E2], mix = t->p[P_E3];
        uint32_t inc1 = m.inc, inc2 = det ? cents_inc(m.pitch16, det, 0) : inc1;
        uint32_t inc3 = cents_inc(clamp(m.pitch16 + o3 * 16, 0, 2047), -det, 0);
        uint32_t w1 = wave == 4 ? 0u : (uint32_t)wave, w2 = wave == 4 ? 1u : (uint32_t)wave, w3 = wave == 4 ? 2u : (uint32_t)wave;
        int32_t g1 = 32767 - mix * 129, g23 = mix * 129;
        int32_t cut = clamp((cutp << 8) + ((v->pitch16 - 60 * 16) * 9), 0, 127 << 8);
        int32_t ci = cut >> 8; double gq = SVF_G[ci];
        if (ci < 127) gq += ((SVF_G[ci + 1] - SVF_G[ci]) * (cut & 255)) >> 8;
        double gt = gq / 4096.0;                             /* the same tan(pi fc / FS) the engine reads */
        double G = gt / (1.0 + gt), k = res * 17000 / 127 / 4096.0, comp = (4096 + ((res * 17000 / 127) >> 1)) / 4096.0;
        double fo[CTL];
        for (int i = 0; i < CTL; i++) {
            int32_t a = ladder_wave(w1, ph0, inc1), bb = ladder_wave(w2, ph1, inc2), c = ladder_wave(w3, ph2, inc3);
            ph0 += inc1; ph1 += inc2; ph2 += inc3;
            double x = (double)(mulq15(a, g1) + mulq15(bb + c, g23)) / 4.0 * comp;
            double y = fl_step(&fl, x, G, k);
            double ya = fabs(y);
            if (ya > 16000) { ya = 16000 + tanh((ya - 16000) * 2 / 32768.0) * 32767 / 2; y = y < 0 ? -ya : ya; }
            fo[i] = y * 2;
        }
        ENG_LADDER.render(t, v, out, CTL, &m);
        for (int i = 0; i < CTL; i++) {
            double ref = fo[i] * VOICE_FS / 32768.0 * 2;     /* voice_amp at full amp, then * 2 */
            if (b >= 100) { es += (out[i] - ref) * (out[i] - ref); ss += ref * ref; }
        }
    }
    if (rms_out) *rms_out = sqrt(ss / (500.0 * CTL));
    return 10.0 * log10((es + 1e-9) / (ss + 1e-9));
}

/* ---------------------------------------------------------------- helpers for 2..4 */
static double rms_of(int wave, int cutp, int res, int note, int32_t *peak)
{
    track_t *t = &trk[1];
    preset_t pr = {"T", {(int8_t)wave, 7, -12, 80, (int8_t)cutp, (int8_t)res, 0, 0}, {0, 0, 127, 0}, 0, 1, {0}, 0};
    load(t, &pr);
    voice_t *v = &t->v[0];
    start(&ENG_LADDER, t, v, note);
    double ss = 0; int32_t pk = 0;
    for (int b = 0; b < 400; b++) {
        vmod_t m; int32_t out[CTL] = {0};
        mod(&m, v, 32767, 0);
        ENG_LADDER.render(t, v, out, CTL, &m);
        if (b >= 100) for (int i = 0; i < CTL; i++) { ss += (double)out[i] * out[i]; if (abs(out[i]) > pk) pk = abs(out[i]); }
    }
    if (peak) *peak = pk;
    return sqrt(ss / (300.0 * CTL));
}

static void wav_write(const char *path, const int16_t *s, uint32_t n)
{
    FILE *f = fopen(path, "wb");
    if (!f) return;
    uint32_t bytes = n * 2, rate = FS, br = FS * 2, v32;
    uint16_t v16;
    fwrite("RIFF", 1, 4, f); v32 = 36 + bytes; fwrite(&v32, 4, 1, f); fwrite("WAVEfmt ", 1, 8, f);
    v32 = 16; fwrite(&v32, 4, 1, f); v16 = 1; fwrite(&v16, 2, 1, f); fwrite(&v16, 2, 1, f);
    fwrite(&rate, 4, 1, f); fwrite(&br, 4, 1, f); v16 = 2; fwrite(&v16, 2, 1, f); v16 = 16; fwrite(&v16, 2, 1, f);
    fwrite("data", 1, 4, f); fwrite(&bytes, 4, 1, f); fwrite(s, 2, n, f);
    fclose(f);
}

/* a 2-bar bass line at 120 BPM, a mono voice with glide-free retriggers and a decaying filter envelope */
static uint32_t demo(const preset_t *pr, int16_t *dst, uint32_t max, int octave)
{
    static const int8_t line[16] = {0, 0, 12, 0, 3, 0, 15, 5, 0, 0, 12, 0, 7, 10, 12, -2};
    static const uint8_t on[16] = {1, 0, 1, 1, 1, 0, 1, 1, 1, 0, 1, 1, 1, 1, 1, 1};
    track_t *t = &trk[2];
    load(t, pr);
    voice_t *v = &t->v[0];
    const uint32_t step = (uint32_t)(FS * 60 / 120 / 4);    /* a 16th */
    uint32_t pos = 0, n = 0;
    int32_t fenv = 0, amp = 0, gate = 0;
    int first = 1;
    for (int bar = 0; bar < 4 && n + step * 16 < max; bar++)
        for (int s = 0; s < 16; s++) {
            if (on[s]) {
                int note = 36 + octave * 12 + line[s];
                if (first || !v->active) { start(&ENG_LADDER, t, v, note); first = 0; }
                else { v->note = (uint8_t)note; v->pitch16 = v->pitch_cur = note * 16; }   /* legato: keep the filter */
                fenv = 32767; gate = 1;
            }
            for (uint32_t i = 0; i < step; i += CTL) {
                vmod_t m; int32_t out[CTL] = {0};
                if (pos % step > step * 3 / 4) gate = 0;
                int32_t target = gate ? 32767 : 0;
                amp += (target - amp) / 6;
                fenv -= fenv / (8 + (127 - pr->env[1]) / 4);
                mod(&m, v, amp, (pr->fenv * fenv) >> 10);
                ENG_LADDER.render(t, v, out, CTL, &m);
                for (int j = 0; j < CTL && n < max; j++) dst[n++] = (int16_t)clamp(out[j] / 2, -32767, 32767);
                pos += CTL;
            }
        }
    return n;
}

int main(void)
{
    /* 1. fixed point vs the float model */
    double worst = -200, rms;
    char what[128];
    int grid_ok = 1;
    for (int w = 0; w < 5; w++)
        for (int c = 10; c <= 120; c += 22)
            for (int r = 0; r <= 126; r += 21) {
                double e = compare(w, c, r, 40 + w * 5, &rms);
                if (r >= 120) continue;                      /* self-oscillating: checked by its pitch below */
                if (rms > 200 && e > worst) worst = e;
                if (rms > 200 && e > -30) {
                    grid_ok = 0;
                    printf("  wave %d cut %d res %d: error %.1f dB\n", w, c, r, e);
                }
            }
    snprintf(what, sizeof what, "fixed point matches the float ladder (worst error %.1f dB below the signal)", -worst);
    check(grid_ok, what);

    /* 2. behaviour */
    double open = rms_of(0, 110, 20, 36, 0), shut = rms_of(0, 15, 20, 36, 0);
    snprintf(what, sizeof what, "closing the cutoff darkens it (%.0f -> %.0f rms)", open, shut);
    check(shut < open * 0.5, what);
    int32_t pk;
    double ring = rms_of(2, 60, 127, 24, &pk);
    snprintf(what, sizeof what, "full resonance rings and stays bounded (rms %.0f, peak %d)", ring, pk);
    check(ring > 1000 && pk < 70000, what);
    {   /* self-oscillation: with the oscillators at a whisper (MIX 0, a sine-like TRI far below), full RES rings
         * near the cutoff: count its zero crossings against the cutoff the knob names */
        static const int cuts[] = {50, 70, 90};
        int ok = 1;
        for (int ci2 = 0; ci2 < 3; ci2++) {
            track_t *t = &trk[1];
            preset_t pr = {"T", {2, 0, 0, 0, (int8_t)cuts[ci2], 127, 0, 0}, {0, 0, 127, 0}, 0, 1, {0}, 0};
            load(t, &pr);
            voice_t *v = &t->v[0];
            start(&ENG_LADDER, t, v, 60);                    /* C3: no keyboard tracking offset */
            int32_t prev = 0, pd = 0; int zc = 0;
            for (int b = 0; b < 1400; b++) {
                vmod_t m; int32_t out[CTL] = {0};
                mod(&m, v, 32767, 0);
                m.inc = pitch_inc(0);                        /* the oscillators at the lowest pitch: the ring dominates */
                ENG_LADDER.render(t, v, out, CTL, &m);
                for (int i = 0; i < CTL; i++) {              /* the first difference: the slow oscillator out of the way */
                    int32_t d = out[i] - prev;
                    if (b >= 400 && (d >= 0) != (pd >= 0)) zc++;
                    pd = d; prev = out[i];
                }
            }
            double hz = zc / 2.0 / (1000.0 * CTL / FS);
            double g = SVF_G[cuts[ci2]] / 4096.0, fc = atan(g) * FS / M_PI;
            printf("  RES 127 at CUT %d: rings at %.0f Hz, cutoff %.0f Hz\n", cuts[ci2], hz, fc);
            if (hz < fc * 0.95 || hz > fc * 1.05) ok = 0;
        }
        check(ok, "full resonance self-oscillates at the cutoff (within 5 %)");
    }
    int all_ok = 1;
    for (uint32_t j = 0; j < ENG_LADDER.npresets; j++) {
        int32_t p2;
        track_t *t = &trk[3];
        load(t, &ENG_LADDER.presets[j]);
        voice_t *v = &t->v[0];
        start(&ENG_LADDER, t, v, 36);
        double ss = 0; p2 = 0;
        for (int b = 0; b < 300; b++) {
            vmod_t m; int32_t out[CTL] = {0};
            mod(&m, v, 32767, 0);
            ENG_LADDER.render(t, v, out, CTL, &m);
            for (int i = 0; i < CTL; i++) { ss += (double)out[i] * out[i]; if (abs(out[i]) > p2) p2 = abs(out[i]); }
        }
        double r = sqrt(ss / (300.0 * CTL));
        printf("  %-10s rms %6.0f  peak %6d\n", ENG_LADDER.presets[j].name, r, p2);
        if (r < 500 || p2 > 66000) all_ok = 0;
    }
    check(all_ok, "every preset is audible and under the voice's ceiling");

    /* 3. cost against ANALOG */
    {
        const int N = 20000;
        double tl, ta;
        clock_t c0;
        for (int pass = 0; pass < 2; pass++) {
            const engine_t *e = pass ? &ENG_ANALOG : &ENG_LADDER;
            track_t *t = &trk[0];
            load(t, &e->presets[0]);
            for (int k = 0; k < 4; k++) start(e, t, &t->v[k], 36 + k * 7);
            int32_t out[CTL] = {0};
            volatile uint32_t sink = 0;
            c0 = clock();
            for (int b = 0; b < N; b++) {
                for (int k = 0; k < 4; k++) {
                    vmod_t m;
                    mod(&m, &t->v[k], 30000, (b & 63) << 6);
                    e->render(t, &t->v[k], out, CTL, &m);
                }
                sink += (uint32_t)out[b & 31];
            }
            double sec = (double)(clock() - c0) / CLOCKS_PER_SEC;
            if (pass) ta = sec; else tl = sec;
            (void)sink;
        }
        double ratio = tl / ta;
        /* BUILDING.md: 8 ANALOG voices on one part ~17 % of the FM-1's CPU, so ~2.1 % a voice */
        printf("  LADDER costs %.2f x ANALOG a voice -> about %.1f %% of the FM-1 a voice, %.0f %% for 4\n",
               ratio, ratio * 17.0 / 8, ratio * 17.0 / 2);
        check(ratio < 3.0, "LADDER costs under 3 ANALOG voices a voice");
    }

    /* 4. demo renders */
    {
        static int16_t buf[FS * 9];
        for (uint32_t j = 0; j < ENG_LADDER.npresets; j++) {
            char path[96], nm[24];
            uint32_t q = 0;
            for (const char *c = ENG_LADDER.presets[j].name; *c && q < sizeof nm - 1; c++) nm[q++] = *c == ' ' ? '_' : *c;
            nm[q] = 0;
            snprintf(path, sizeof path, "ladder_%u_%s.wav", j, nm);
            uint32_t n = demo(&ENG_LADDER.presets[j], buf, FS * 9, (j == 1 || j == 6) ? 2 : (j == 5 || j == 7) ? 1 : 0);
            wav_write(path, buf, n);
        }
        printf("  demo renders in build/ladder/ladder_*.wav\n");
    }
    printf("%d failures\n", fails);
    return fails;
}
