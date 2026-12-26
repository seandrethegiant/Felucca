/* SPDX-License-Identifier: GPL-3.0-only */
/* REMOTE: a touch page (web/touch.html) plays the FM-1 over USB while it WATCHes with bit 2 (editor.c). Its notes and
 * FX holds are Poly Pressure messages, which nothing else here reads: they take the MIDI queue to the audio ISR, so
 * they sound in the next block and never wait for the main loop or a SysEx reply.
 *   A0..A3 note vel   a note of track 1..4 (whatever MIDI IN says), vel 0 = let go
 *   A4 e on           effect e (perform.c PF_*, its order) held, 0 = let go; not touched by FX LATCH
 * What it holds is let go when the page stops watching, the cable goes, or 3 s pass without a request. */
static volatile uint8_t rem_on;             /* main: a page is watching */
static uint8_t rem_was;                     /* ISR: .. as of the last block */
static uint32_t rem_held[NTRK][4];          /* ISR: the notes it holds, a bit each */

static __attribute__((noinline)) void rem_note(uint32_t k, uint32_t note, uint32_t vel)
{
    uint32_t *w = &rem_held[k][note >> 5], b = 1u << (note & 31u);
    if (vel) {
        *w |= b;
        input_on(&trk[k], note, vel);
    } else if (*w & b) {
        *w &= ~b;
        if (!midi_local_held(&trk[k], note))
            input_off(&trk[k], note);
    }
}
static __attribute__((noinline)) void rem_event(uint32_t ch, uint32_t d1, uint32_t d2)
{
    if (ch < NTRK)
        rem_note(ch, d1, d2);
    else if (ch == NTRK && d1 < PF_N) {
        if (d2) {
            perf_remote |= PF_BIT(d1);
            perf_ord[d1] = ++perf_seq;
        } else
            perf_remote &= ~PF_BIT(d1);
    }
}
static __attribute__((noinline)) void rem_block(void)      /* each block: the page went away: let go of everything */
{
    uint32_t k, n;
    rem_was = rem_on;
    if (rem_was)
        return;
    for (k = 0; k < NTRK; k++)
        for (n = 0; n < 128u; n++)
            if ((rem_held[k][n >> 5] >> (n & 31u)) & 1u)
                rem_note(k, n, 0);
    perf_remote = 0;
}
