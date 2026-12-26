# Touch page for the FM-1 (approved 2026-12-25)

**Why.** Sean wants to edit and perform the FM-1 groovebox from a phone's touch screen, both ways: a touch changes the
FM-1, a change on the FM-1 shows on the phone. The groovebox itself stays what this fork is.

**Must keep.** The fork's engines and kits (LADDER 15, P5 16, DRUM KIT 70 and DMX), KEYS CHANNEL and GRID CHANNEL.
Stage 1 changes no firmware file.

**Approaches.** (a) A web page over Web MIDI SysEx, the editor's protocol: nothing to install, reuses tested code.
*Chosen.* (b) A native Android app: more to build and keep up, no gain for this. (c) Mirroring the LCD: there is no
full framebuffer to send, and a 240x240 picture is a poor touch surface.

**Stages**
1. Steps and mix, on the firmware as it is. (`web/touch.html`)
2. Firmware: play / stop, a playhead push, FX held from the phone. Then the page's transport and FX pads.
3. Recorded FX. Needs storage: FUN10 projects have 4 spare bytes, so this wants its own design.

**Stage 1**
- 4x4 grid, a page per 16 steps; four track buttons. The selected track is shared with the FM-1.
- Tap toggles. DRUM track: the chosen lane (as the firmware's `grid_hit`); others: the chosen note.
- Hold: accent (the lane's on DRUM), slide, chance, repeats, note up / down.
- Nudge and condition set on the FM-1 survive an edit; clearing a step resets them.
- Mix: level and mute of all four tracks.
- Sounds (2026-12-26): any engine and factory preset, or a sound saved on the FM-1, on any track. The steps, level and arp
  stay (the firmware's sound load); recorded knob moves go; SAVE held on the FM-1 undoes the last load.
- The FM-1's reply is the truth: the page shows a tap at once, then what the FM-1 holds.
- Chrome on Android or a computer, https or localhost. No Web MIDI: say so. A demo without the hardware.
- Built by `make_site.py` to `webapp/touch/`; the protocol comes from `editor.html`, not a copy.

**Tests.** `web/test_touch.mjs`: the edit rules, and the page in a browser against the real C handler
(`tests/touch_bridge.c`). Not covered: a real FM-1 on a real phone.
