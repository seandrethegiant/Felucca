/* SPDX-License-Identifier: MIT */
/* P5's own test (sh tests/p5.sh, from the repo root):
 *   1. every preset audible and under the voice's ceiling; every wave at the corners (RES, PMOD, XMOD all the way,
 *      the extremes of OSCB and PW) bounded
 *   2. SYNC: the note's pitch stays where B is (the period is B's) while OSCB changes the tone; PMOD brightens it
 *      as the envelope rises; XMOD changes the sound and stays bounded
 *   3. cost: five voices against five ANALOG voices on this machine (BUILDING.md: 8 ANALOG voices on one part = 17 %)
 *   4. demo renders as WAV files in build/p5/ (chords or a line per preset)
 * Built with -fsanitize=undefined by tests/p5.sh: a signed overflow anywhere fails it. */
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
#include "../firmware/src/eng_p5.c"

static int fails;
static void check(int ok, const char *what) { printf("%s %s\n", ok ? "PASS" : "FAIL", what); if (!ok) fails++; }

static void load_e(track_t *t, const int8_t e[8])
{
    memset(t, 0, sizeof *t);
    for (int k = 0; k < 8; k++) t->p[P_E0 + k] = e[k];
}

static void start(const engine_t *eng, track_t *t, voice_t *v, int note)
{
    static uint32_t age;
    memset(v, 0, sizeof *v);
    v->note = (uint8_t)note; v->vel = 100; v->gate = 1; v->active = 1; v->stage = 2;
    v->age = ++age;
    v->pitch16 = v->pitch_cur = note * 16;
    eng->note_on(t, v);
}

static void mod(vmod_t *m, const voice_t *v, int32_t amp, int32_t env, int32_t cutmod)
{
    memset(m, 0, sizeof *m);
    m->pitch16 = v->pitch16;
    m->inc = pitch_inc((uint32_t)clamp(v->pitch16, 0, 2047));
    m->amp0 = m->amp1 = amp;
    m->envq15 = env;
    m->cutoff = cutmod;
    m->shape = 64 << 8;
}

/* one voice for `blocks` blocks after `skip`: rms, peak, and the samples (for the period / brightness) */
static double run(const int8_t e[8], int note, int env, int skip, int blocks, int32_t *peak, int32_t *buf)
{
    track_t *t = &trk[0];
    load_e(t, e);
    voice_t *v = &t->v[0];
    start(&ENG_P5, t, v, note);
    double ss = 0; int32_t pk = 0; int k = 0;
    for (int b = 0; b < skip + blocks; b++) {
        vmod_t m; int32_t out[CTL] = {0};
        mod(&m, v, 32767, env, 0);
        ENG_P5.render(t, v, out, CTL, &m);
        if (b >= skip)
            for (int i = 0; i < CTL; i++) {
                ss += (double)out[i] * out[i];
                if (abs(out[i]) > pk) pk = abs(out[i]);
                if (buf) buf[k++] = out[i];
            }
    }
    if (peak) *peak = pk;
    return sqrt(ss / ((double)blocks * CTL));
}

/* the strongest period between lo and hi samples (normalised autocorrelation) */
static int period_of(const int32_t *x, int n, int lo, int hi)
{
    double best = -2; int at = lo;
    for (int L = lo; L <= hi; L++) {
        double s = 0, a = 0, b = 0;
        for (int i = 0; i + L < n; i++) { s += (double)x[i] * x[i + L]; a += (double)x[i] * x[i]; b += (double)x[i + L] * x[i + L]; }
        double r = s / (sqrt(a * b) + 1e-9);
        if (r > best) { best = r; at = L; }
    }
    return at;
}

/* brightness: the mean absolute first difference over the mean absolute value (a cheap spectral tilt) */
static double bright(const int32_t *x, int n)
{
    double d = 0, a = 0;
    for (int i = 1; i < n; i++) { d += fabs((double)x[i] - x[i - 1]); a += fabs((double)x[i]); }
    return d / (a + 1e-9);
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

/* a demo: 4 chords (or, for a mono-ish preset, a line), each a bar at 100 BPM, with an ADSR from the preset */
static uint32_t demo(const preset_t *pr, int16_t *dst, uint32_t max)
{
    static const int8_t chords[4][3] = {{0, 4, 7}, {-3, 0, 4}, {-7, -3, 0}, {-5, -1, 2}};
    static const int8_t line[16] = {0, 7, 12, 7, 3, 10, 15, 10, 5, 12, 17, 12, 7, 14, 19, 14};
    track_t *t = &trk[1];
    load_e(t, pr->e);
    const int poly = !pr->mono;
    const uint32_t bar = (uint32_t)(FS * 60 / 100 * 4), step = bar / (poly ? 1 : 4);
    int root = pr->e[1] < 0 ? 48 : 60;
    uint32_t n = 0;
    for (int c = 0; c < (poly ? 4 : 16) && n + step < max; c++) {
        int nv = poly ? 3 : 1;
        int32_t env[3] = {0, 0, 0}, peaked[3] = {0, 0, 0};
        for (int k = 0; k < nv; k++) start(&ENG_P5, t, &t->v[k], root + (poly ? chords[c][k] : line[c] - 12));
        int32_t atk = 32767 / (1 + pr->env[0] * 4), dec = 1 + (127 - pr->env[1]) / 6, sus = pr->env[2] * 258;
        for (uint32_t i = 0; i < step && n < max; i += CTL) {
            int32_t out[CTL] = {0};
            int gate = i < step * 4 / 5;
            for (int k = 0; k < nv; k++) {
                vmod_t m;
                if (gate && !peaked[k]) {                    /* attack to the top, then decay to the sustain */
                    env[k] += atk;
                    if (env[k] >= 32767) { env[k] = 32767; peaked[k] = 1; }
                } else if (gate) env[k] -= (env[k] - sus) / dec;
                else env[k] -= env[k] / (2 + pr->env[3] / 8);
                if (env[k] < 0) env[k] = 0;
                mod(&m, &t->v[k], env[k], env[k], (pr->fenv * env[k]) >> 10);
                ENG_P5.render(t, &t->v[k], out, CTL, &m);
            }
            for (int j = 0; j < CTL && n < max; j++) dst[n++] = (int16_t)clamp(out[j] / (poly ? 3 : 2), -32767, 32767);
        }
    }
    return n;
}

int main(void)
{
    char what[160];
    int32_t pk;
    static int32_t buf[200 * CTL];

    /* 1. presets, corners */
    int all_ok = 1;
    for (uint32_t j = 0; j < ENG_P5.npresets; j++) {
        double r = run(ENG_P5.presets[j].e, 48, 32767, 50, 250, &pk, 0);
        printf("  %-10s rms %6.0f  peak %6d\n", ENG_P5.presets[j].name, r, pk);
        if (r < 500 || pk > 66000) all_ok = 0;
    }
    check(all_ok, "every preset is audible and under the voice's ceiling");
    int corners_ok = 1, worst = 0;
    for (int w = 0; w < 4; w++)
        for (int c = 0; c < 2; c++)
            for (int o = 0; o < 2; o++) {
                int8_t e[8] = {(int8_t)w, (int8_t)(o ? 24 : -24), 60, (int8_t)(c ? 127 : 0), (int8_t)(c ? 127 : 0), 127, 127, 127};
                run(e, c ? 96 : 24, 32767, 10, 200, &pk, 0);
                if (pk > worst) worst = pk;
                if (pk > 66000) corners_ok = 0;
            }
    snprintf(what, sizeof what, "every wave at the corners (RES, PMOD, XMOD all the way) stays bounded (largest peak %d)", worst);
    check(corners_ok, what);

    /* 2. SYNC keeps the pitch while OSCB changes the tone; PMOD brightens; XMOD changes it */
    {
        const int note = 45;                                  /* A1, 55 Hz: period FS / 55 */
        double expect = FS / (440.0 * pow(2.0, (note - 69) / 12.0));
        int8_t e1[8] = {3, 5, 0, 64, 127, 0, 0, 0}, e2[8] = {3, 19, 0, 64, 127, 0, 0, 0};
        run(e1, note, 0, 40, 160, 0, buf);
        int p1 = period_of(buf, 160 * CTL, (int)(expect * 0.7), (int)(expect * 1.4));
        double b1 = bright(buf, 160 * CTL);
        run(e2, note, 0, 40, 160, 0, buf);
        int p2 = period_of(buf, 160 * CTL, (int)(expect * 0.7), (int)(expect * 1.4));
        double b2 = bright(buf, 160 * CTL);
        snprintf(what, sizeof what, "SYNC: the period stays B's (%d, %d samples; the note's %.1f) while OSCB brightens it (%.3f -> %.3f)",
                 p1, p2, expect, b1, b2);
        check(fabs(p1 - expect) < 2.0 && fabs(p2 - expect) < 2.0 && b2 > b1 * 1.2, what);

        int8_t es[8] = {3, 0, 0, 64, 127, 0, 127, 0};
        run(es, note, 0, 40, 160, 0, buf);
        double lo = bright(buf, 160 * CTL);
        run(es, note, 32767, 40, 160, 0, buf);
        double hi = bright(buf, 160 * CTL);
        snprintf(what, sizeof what, "PMOD: the envelope sweeps A up (brightness %.3f at rest, %.3f at the peak)", lo, hi);
        check(hi > lo * 1.5, what);

        /* XMOD: the same voice from the same start with and without it: the waveform moves well away (FM adds
         * sidebands, it doesn't simply brighten), the level stays about the same */
        static int32_t b2buf[160 * CTL];
        int8_t x0[8] = {0, 7, 0, 64, 127, 0, 0, 0}, x1[8] = {0, 7, 0, 64, 127, 0, 0, 127};
        double r0 = run(x0, 57, 0, 40, 160, 0, b2buf);
        double r1 = run(x1, 57, 0, 40, 160, &pk, buf), dd = 0, d0 = 0;
        for (int i = 0; i < 160 * CTL; i++) { dd += ((double)buf[i] - b2buf[i]) * ((double)buf[i] - b2buf[i]); d0 += (double)b2buf[i] * b2buf[i]; }
        double moved = sqrt(dd / d0);
        snprintf(what, sizeof what, "XMOD: B bends A (the waveform moves %.0f %% away), the level about the same (%.0f, %.0f rms)",
                 moved * 100, r0, r1);
        check(moved > 0.5 && r1 > r0 * 0.5 && r1 < r0 * 2.0 && pk < 66000, what);
    }

    /* 3. cost: five voices against five ANALOG voices */
    {
        const int N = 20000;
        double tp = 0, ta = 0;
        for (int pass = 0; pass < 2; pass++) {
            const engine_t *e = pass ? &ENG_ANALOG : &ENG_P5;
            track_t *t = &trk[0];
            load_e(t, e->presets[0].e);
            for (int k = 0; k < 5; k++) start(e, t, &t->v[k], 48 + k * 4);
            int32_t out[CTL] = {0};
            volatile uint32_t sink = 0;
            clock_t c0 = clock();
            for (int b = 0; b < N; b++) {
                for (int k = 0; k < 5; k++) {
                    vmod_t m;
                    mod(&m, &t->v[k], 30000, 20000, (b & 63) << 6);
                    e->render(t, &t->v[k], out, CTL, &m);
                }
                sink += (uint32_t)out[b & 31];
            }
            double sec = (double)(clock() - c0) / CLOCKS_PER_SEC;
            if (pass) ta = sec; else tp = sec;
        }
        double ratio = tp / ta;
        printf("  P5 costs %.2f x ANALOG a voice -> about %.1f %% of the FM-1 a voice, %.0f %% for 5\n",
               ratio, ratio * 17.0 / 8, ratio * 17.0 * 5 / 8);
        check(ratio < 3.0, "P5 costs under 3 ANALOG voices a voice");
    }

    /* 4. demos */
    {
        static int16_t dbuf[FS * 11];
        for (uint32_t j = 0; j < ENG_P5.npresets; j++) {
            char path[96], nm[24];
            uint32_t q = 0;
            for (const char *c = ENG_P5.presets[j].name; *c && q < sizeof nm - 1; c++) nm[q++] = *c == ' ' ? '_' : *c;
            nm[q] = 0;
            snprintf(path, sizeof path, "p5_%u_%s.wav", j, nm);
            wav_write(path, dbuf, demo(&ENG_P5.presets[j], dbuf, FS * 11));
        }
        printf("  demo renders in build/p5/p5_*.wav\n");
    }
    printf("%d failures\n", fails);
    return fails;
}
