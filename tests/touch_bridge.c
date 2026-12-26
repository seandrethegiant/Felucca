/* SPDX-License-Identifier: GPL-3.0-only */
/* The firmware's editor handler behind stdin / stdout, for web/test_touch.mjs. One line in, one line of hex out:
 *   m HEX        a SysEx frame from the page        p            30 ms pass, with the pushes
 *   h T I L      toggle lane L of step I (as a key) l T V        a track's level turned on the device
 *   u T V        a track's mute                     s T          ALGORITHM: select track T
 *   e T E P      engine E, preset P on track T      n T I V      nudge V of step I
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
            ota_frame_done();
            while (sscanf(p, "%2x", &b) == 1) { sysex_byte((uint8_t)b); p += 2; }
            ed_service(); host_drain();
            break;
        }
        case 'p': sync_pass(); break;
        case 'h': grid_hit(&trk[x], y, z, 2); break;
        case 'l': trk[x].p[P_LEVEL] = (int16_t)y; break;
        case 'u': trk[x].p[P_MUTE] = (int16_t)y; break;
        case 's': track_select(x); break;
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
