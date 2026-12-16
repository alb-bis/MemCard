# Sample origins

Breaks come from freesound.org; the licence is the one shown on each sound's page.

| File | Source | Licence on the page | Note |
| --- | --- | --- | --- |
| breaks/Frantic_180.wav | https://freesound.org/people/shart69/sounds/372258/ | CC0 | from an "Amen Pack", source not stated |
| breaks/Flower_Gated_161.wav (first 2 bars) | https://freesound.org/people/SamplingSamTheMarylandMan/sounds/468518/ | CC0 | mashup of unnamed breaks |
| breaks/Amen_Remake_120.wav (first bar) | https://freesound.org/people/JapanYoshiTheGamer/sounds/576561/ | CC0 | remake made from scratch |
| breaks/Amen_Bar_Dolfeus_137.wav | https://freesound.org/people/Dolfeus/sounds/43389/ | CC0 | **cut from The Winstons' recording: not safe** |
| breaks/Obsidian_168.wav (first 2 bars) | https://freesound.org/people/midge-f/sounds/810427/ | CC0 | made in Loopmix |
| breaks/Stunn18_189.wav | not recorded | not recorded | sent by the author of the firmware |
| fx/Ghost_Whispers.wav | https://freesound.org/people/IENBA/sounds/656439/ | not recorded | "ghost-whispers" by IENBA, sent by the author of the firmware; the fourth black key's sound |
| fx/D4CYMB38.wav | not recorded | not recorded | sent by the author of the firmware; the FX page's cymbal |

Not recorded yet: the origin of `fx/` and of `vox/`.

## Pads

The pads are synthesised: wavetables computed at start-up from the harmonic amplitudes, the loudness and the
grain of five pad samples (DREAM, CREAM, AIR, GLASS, CFVA), measured with `sketch/gen_syn.py`. No pad sample is in the firmware
or in this repository any more. The measured numbers are in `app/engine.h` and `sketch/syn_consts_*cycle.txt`.

The five analysed files were kept outside the repository. Their origin is **not recorded**, except for AIR:
`Air_Pad_Gs3_single_note.wav`, https://freesound.org/people/lerwickdj/sounds/246139/ (CC0, one note filtered out of a chord).
The others were `Dream_Pad_01_single_note.wav`, `Cream_Pad_01_single_note.wav`, `Dream_Pad_04_single_note.wav` and
`CFVA_Single_Note_B_03.wav`.

## Pad 22 (preset LUMI)

`loops/Pad22_loop.wav` is a 3.9 s seamless loop (11025 Hz, cut from 4.0-8.5 s) of a pad by Lumifluidity, from the module
https://modarchive.org/index.php?request=view_by_moduleid&query=198838 . It is a whole D-minor cloud, not one note, so it is played as a
sample (ADPCM, about 21 KB) at its own pitch, not synthesised like the five above.
