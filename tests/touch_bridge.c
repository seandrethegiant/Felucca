/* SPDX-License-Identifier: GPL-3.0-only */
/* The firmware's editor handler behind stdin / stdout, for web/test_touch.mjs. One line in, one line of hex out:
 *   m HEX        a SysEx frame from the page        p            30 ms pass, with the pushes
 *   h T I L      toggle lane L of step I (as a key) l T V        a track's level turned on the device
 *   u T V        a track's mute                     s T          ALGORITHM: select track T
 *   e T E P      engine E, preset P on track T      n T I V      nudge V of step I
 *   p MS         as p for MS ms                 x -> playing armed fx note60-held-on-track-2 step
 *   v T V          VCE of track T (0 POLY)
 *   U K          store the selected track's sound as user preset K, "MY BASS"
 *   P T          -> engine preset level, then the track's E1..E8
 *   g T I        -> n note0 time flags hit acc chance ratchet nudge */
#define EDITOR_TEST_NO_MAIN
#include "editor_test.c"

int main(void)
{
    char line[4096];
    reset();
    while (fgets(line, sizeof line, stdin)) {
        unsigned x = 0, y = 0, z = 0;
        uint32_t i;
        host_wire_n = 0;
        sscanf(line + 1, "%u %u %u", &x, &y, &z);
        switch (line[0]) {
        case 'm': {
            const char *p = line + 2;
            unsigned b;
            if (sscanf(p, "%2x%2x%2x", &x, &y, &z) == 3 && x < 0xF0u) {   /* a short message: the audio ISR's queue */
                midi_enqueue(x >> 4 | x << 8 | y << 16 | z << 24, 1);
                break;
            }
            ota_frame_done();
            while (sscanf(p, "%2x", &b) == 1) { sysex_byte((uint8_t)b); p += 2; }
            ed_service(); host_drain();
            break;
        }
        case 'p':
            for (i = 0; i < (x ? x : 30u); i++) { events_block(44); fm1_ms++; if (i % 10u == 9u) ed_sync(); }
            sync_pass();
            break;
        case 'x':
            printf("%u %u %u %u %u\n", (unsigned)song.playing, (unsigned)song.rec, (unsigned)perf_remote,
                   (unsigned)rem_held[1][60 >> 5] >> (60 & 31) & 1u, (unsigned)trk[0].seq_idx);
            fflush(stdout);
            continue;
        case 'h': grid_hit(&trk[x], y, z, 2); break;
        case 'l': trk[x].p[P_LEVEL] = (int16_t)y; break;
        case 'u': trk[x].p[P_MUTE] = (int16_t)y; break;
        case 's': track_select(x); break;
        case 'v': trk[x].p[P_VOICE] = (int16_t)y; break;
        case 'e': set_engine_of(&trk[x], y); apply_preset_to(&trk[x], z); trk[x].engine = trk[x].eng_req; break;
        case 'n': step_set_nudge(&trk[x].step[y], (int32_t)z); break;
        case 'U': up_store(x, "MY BASS"); break;
        case 'P':
            printf("%u %u %d", ed_eng(&trk[x]), trk[x].preset, trk[x].p[P_LEVEL]);
            for (i = 0; i < 8u; i++) printf(" %d", trk[x].p[P_E0 + i]);
            putchar('\n'); fflush(stdout);
            continue;
        case 'g': {
            step_t *s = &trk[x].step[y];
            printf("%u %u %u %u %u %u %u %u %d\n", s->n, s->note[0], s->time, s->flags & (SF_ACCENT | SF_SLIDE), s->hit, s->acc,
                   (unsigned)step_chance(s), (unsigned)step_ratchet(s), (int)step_nudge(s));
            fflush(stdout);
            continue;
        }
        }
        for (i = 0; i < host_wire_n; i++) printf("%02x", host_wire[i]);
        putchar('\n'); fflush(stdout);
    }
    return 0;
}
