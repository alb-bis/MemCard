# MemCard

Version **1.0.2** (`APP_VERSION` in `app/app.h`): shown in the intro and on the GLO page.

Firmware for the M-VAVE FM-1: dreamy PS1-style pads and light breaks. Atmospheric and soft.

Status: 1.0.2. It runs in the fm1-base simulator, builds for the FM-1 and has been tried on a real FM-1.

## Idea

- **Pads and Keys:** one-finger chords, synthesised (wavetables from measured harmonics), sequenced; and six synthesised Key voices (Felt, Aurora, Halo, Mirage, Lullaby, Grand) that play single notes, with an arpeggiator.
- **Rhythm:** sliceable breaks, with the drums well in front of the pads.
- **Space:** long reverb and freeze.
- **Grain:** 22.05 kHz mono ADPCM breaks and one-shots; the pads carry a little noise of the same kind.

## Controls

| Control | Function |
| --- | --- |
| Key lights | BREAK, while playing: the white key of the slice sounding. BASS: the key of the note the bass plays. PAD & KEYS: the keys of the chord sounding (a sequence or a recorded loop), or of the Key's note |
| PRESETS | BREAK: the break (a menu; while playing it comes in with a fill at the next bar line, at the tempo you have). PAD & KEYS: a pad sound or a Key voice (Felt, Aurora, Halo, Mirage, Lullaby, Grand: single notes, the pads' chords keep their own list), the menu names each "... PAD" or "... KEY" (pads: Cloud, Moss, Lagoon, Breeze, Ocean, Mist, Dune, Cascade, Moon, Meadow, Snow, River, Rain, Lumi: a recorded loop of a whole D-minor cloud, played at its own pitch whatever the chord) |
| PLAY | Start and stop |
| REC | Counts one bar in on the gems, then records what you play into a 2-bar loop; again stops. SEL + REC sets its length (2, 4, 8 or 16 bars). SEL + ARP undoes the last take, once more empties the loop. A recorded chord keeps the pad it was played with: choosing another pad later does not change it, and recording with another pad over it adds a layer (two pads a row), both sounding together |
| ARP | On a pad: HOLD, a chord stays on after its key, also while you go to BREAK; its own key, or ARP again, lets it go. On a Key voice: an arpeggiator on the chord of the note, up and down: once for eighths (ARP 8), twice for sixteenths (ARP 16), three times thirty-seconds (ARP 32), again for off |
| OCT - / + | Pad octave, -1 to +1 |
| ALGORITHM | Break variations: 0 = as recorded; higher takes more pieces, from farther away and plays some backwards |
| BREAK: white keys | 16 slices; while holding one, for that key: K1 length, K2 pitch, K3 mode (loop, ping-pong, reverse, one shot), K4 decay |
| HOME | BREAK (at power-on), PAD & KEYS, BASS, round again. On BASS the keys light the notes the bass plays; on PAD & KEYS the notes of the chord sounding (a sequence, or a recorded loop) or the Key's note |
| BASS | A synthesised bass while playing: PRESETS picks one of five lines of the break (STRAIGHT hits with the kick; DEEP, SYNCO, ROLL, BOUNCE follow the chord), K2 its volume, white keys its chords |
| Fills | BREAK or BASS: SELECT asks for one of five one-bar fills, played from the next bar on the same break. PRESETS in BREAK while playing: a fill, then the new break at the same tempo |
| Header | The life bar is the battery (green, yellow, red; blue on USB). Each HOME page has its colour: PAD & KEYS mint, BASS gold |
| Screen | The slice sounding is lit in the wave; the card lights on the beat; each break has its own sky; a padlock shows ARP hold on a pad, ARP 8 / 16 / 32 on a Key |
| BREAK and PAD: black keys | Effects and voices (one-shots), one per key. A second press stops a sound |
| K1-K4 | Break level, pad level, space, BPM |
| PAD: white keys | Play the chord of the key's own note (Bb on the B key: D minor); with a Key voice, the single note (with ARP, the chord arpeggiated) |
| PAD: SELECT | Chord type: m7 (the start), M7, m9, M9, 7, 9, sus2, sus4, add9, m11, 6, m, maj |
| SEQ | Pad steps. SEQ again starts / stops the sequence (off by default, PLAY stops it); HOME leaves: black keys 1-4 pick a step, white keys put a chord in it, SELECT sets its type, REC clears it |
| SEL (alone) | Tracker: two bars in 32 rows, played again at every step, with a wave over each of its three channels. SELECT picks the row; K1 writes the break's slice (S0..SF), K2 the bass note (semitones from the chord's root), K3 the pad chord (degrees from the step's chord, from that row on); a turn below the lowest goes back to the engine, REC clears the row, K4 is the tempo. Empty rows play as before. SEL or HOME leaves. While the song plays, the list scrolls with it (a turn by hand holds the cursor for three seconds) |
| FX | Effects page (below) |
| ENV | The pad's shape: K1 attack, K2 release, K3 tone, K4 pump (how much it ducks under the break). 50 = as the preset |
| LFO | The pad's movement: K1 wobble, K2 tremolo, K3 rate (50 = the preset's, else in time), K4 sweep (0 = off). A new pad resets ENV and LFO; SAVE keeps them |
| GLO | A four-page guide and then the CPU figures: GLO turns the page (after the last, closes), HOME leaves |
| EDIT | EQ: SELECT picks BREAK, PAD, BASS, FX or ALL; K1 low, K2 mid, K3 high (50 = flat) |
| SEL + K1-K4 | DJ filter of the break, DJ filter of the pads (middle: off, left: low-pass, right: high-pass), colour, motion |
| SAVE | Keep the chord steps, tracker, bass line, key settings, loop (with each chord's pad or Key), pad or Key voice, ARP and mix over power-off. SEL + SAVE starts a new project: steps, tracker, loop, bass line, voices and mix go back to the defaults (what is saved stays until you press SAVE) |

## Home sky

A day in 24 minutes, one minute an hour, starting at 06:00 when the intro ends: the sun and then the moon cross the
sky. Now and then a small dragon flies by, far off (at least a minute apart).

## Breaks and what stays

The synth starts on scene 2 (MARS), unless a saved state says otherwise.

The break changes the sound of the break and nothing else: the chord steps, the tracker, the bass line number, the tempo and the space are yours and stay across breaks. While playing, a new break comes in with a fill at the next bar line. All of them are kept with SAVE.

Changing the tempo never changes the pitch of the break: it plays at its own speed, one sixteenth at a time.

## FX page

After Nightporter's. SELECT picks BREAK, PAD, BASS, FX (the black keys' sounds) or ALL. The 27 keys are 26 effects and, last, CLEAR; a tap latches, a hold
is momentary. K1-K4: chorus, reverb, delay, drive amounts. In key order: chorus, flanger, phaser, drive, crush, reverb,
delay, lowpass, hipass, gate 8, gate 16, pump, tremolo, autopan, vibrato, wah, sweep, freeze, cymbal, radio, roll 8,
roll 16, reverse, tape stop, gate 3, mute. FREEZE (the reverb tail held) and CYMBAL take the places of
Nightporter's ring modulator and fuzz. CYMBAL is a crash on every eighth, a roll of sixteenths on the last beat of each step's first bar, panned one notch a hit from side to side.

## User breaks

6 slots of up to 3.3 s each, loaded over USB with the page in `web/` (Chrome or Edge, with playback stopped).
The page has to be served over https or from localhost. Loading over USB not yet tried with an FM-1.
`web/companion.js` and `web/fm1ports.js` come from fm1-base (MPL-2.0).

## Building

GitHub Actions builds the firmware on every push (`.github/workflows/build.yml`). The `.fwsc` package is in the
`firmware` artifact of the run.

## Simulator

    git clone --recursive https://github.com/alb-bis/MemCard
    cd MemCard
    python3 base/tools/build.py app --host
    app/build/host/memcard_host app/tests/demo.txt OUTPUT_FOLDER

## Audio sketch

`python3 sketch/demo.py` writes `build/demo.wav` (needs ffmpeg, numpy, scipy).

## License

GPL-3.0-only, see [LICENSE](LICENSE).
