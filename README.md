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
| HOME / SEQ | BREAK page / PAD page |
| PLAY | Start and stop |
| BREAK: white keys | 16 slices (while holding one: K1 length, K2 pitch) |
| BREAK: black keys | R8, R16, R32, reverse, freeze, half, stop, gate, low-pass, high-pass, echo |
| BREAK: ALGORITHM, K1-K4 | Change break; break level, pad level, space, grain |
| PAD: ALGORITHM, white keys, REC | Select a step, put a chord in it, clear it |
| PAD: K1-K4 | Colour, motion, space, grain |
| SEL + K1 / K2 | Pad filter / space |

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
- Memory at the last build: app 263 KB, pool 298 of 336 KB.
- Origin and rights of the breaks in `samples/breaks/`: **to be settled before the repository goes public**.

## Audio sketch

`python3 sketch/demo.py` writes `build/demo.wav` (needs ffmpeg, numpy, scipy).
