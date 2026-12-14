# MemCard

Firmware for the M-VAVE FM-1: dreamy PS1-style pads and light breaks. Atmospheric and soft.

Status: prototype. It runs in the fm1-base simulator and builds for the FM-1, but has **not been tried on a real device yet**.

## Idea

- **Pads:** one-finger chords played from samples, sequenced.
- **Rhythm:** sliceable breaks, with the drums well in front of the pads.
- **Space:** long reverb and freeze.
- **Grain:** 22.05 kHz mono ADPCM samples.

## Controls

| Control | Function |
| --- | --- |
| PRESETS | Scene (break, tempo, chord type, pad steps, space) |
| ALGORITHM | BREAK page / PAD page (HOME also goes to BREAK) |
| PLAY | Start and stop |
| BREAK: white keys | 16 slices (while holding one: K1 length, K2 pitch) |
| BREAK: black keys | R8, R16, R32, reverse, freeze, half, stop, gate, low-pass, high-pass, echo |
| BREAK: K1-K4 | Break level, pad level, space, BPM |
| PAD: white keys | Play chords |
| PAD: SELECT | Chord type: SCALE (in D minor), m7, M7, m9, M9, 7, 9, sus2, sus4, add9, m11, 6, m, maj |
| PAD: K1-K4 | Colour, motion, space, BPM |
| SEQ | Pad steps: black keys 1-4 pick a step, white keys put a chord in it, SELECT sets its type, REC clears it |
| FX | Effects page (below) |
| GLO | CPU now and peak, audio dropouts, version |
| SEL + K1 / K2 | Pad filter / space |

## Scenes

One per built-in break (4), then one for each loaded user slot. While playing, a new scene comes in at the next
two-bar line. Edits to a scene (tempo, space, steps, chord type) last until power-off.

Changing the tempo never changes the pitch of the break: it plays at its own speed, one sixteenth at a time.

## FX page

After Nightporter's. SELECT picks BREAK, PAD or ALL. The 27 keys are 26 effects and, last, CLEAR; a tap latches, a hold
is momentary. K1-K4: chorus, reverb, delay, drive amounts. In key order: chorus, flanger, phaser, drive, crush, reverb,
delay, lowpass, hipass, gate 8, gate 16, pump, tremolo, autopan, vibrato, wah, sweep, freeze, half, radio, roll 8,
roll 16, reverse, tape stop, gate 3, mute. FREEZE (the reverb tail held) and HALF (half speed) take the places of
Nightporter's ring modulator and fuzz.

## User breaks

6 slots of up to 3.3 s each, loaded over USB with the page in `web/` (Chrome or Edge, with playback stopped).
The page has to be served over https or from localhost. Not yet tried with an FM-1.
`web/companion.js` and `web/fm1ports.js` come from fm1-base (MPL-2.0).

## Building

GitHub Actions builds the firmware on every push (`.github/workflows/build.yml`). The `.fwsc` package is in the
`firmware` artifact of the run.

## Simulator

    git clone --recursive https://github.com/alb-bis/MemCard
    cd MemCard
    python3 base/tools/build.py app --host
    app/build/host/memcard_host app/tests/demo.txt OUTPUT_FOLDER

## To verify

- CPU load, reverb, number of voices and stereo on the FM-1.
- Memory: see the last build log.
- Origin and rights of the breaks in `samples/breaks/`: **to be settled before the repository goes public**.

## Audio sketch

`python3 sketch/demo.py` writes `build/demo.wav` (needs ffmpeg, numpy, scipy).
