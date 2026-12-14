# MemCard

Firmware per l'M-VAVE FM-1: pad onirici in stile PS1 e break leggeri. Atmosferico e morbido.

Stato: solo idea e bozza sonora. Non c'è ancora codice per l'FM-1.

## Idea

- **Pad:** accordi con un dito dai campioni, con HOLD.
- **Sub:** generato, segue la fondamentale.
- **Ritmo:** break affettabili, batteria ben davanti ai pad.
- **Spazio:** riverbero lungo e freeze.
- **Grana:** campioni a 22,05 kHz mono in ADPCM.

## Comandi (proposta, da confermare)

| Comando | Funzione |
| --- | --- |
| Tasti bianchi | Modo PAD: accordi in scala. Modo BREAK: slice |
| Tasti neri | Effetti momentanei (freeze, ecc.) |
| K1-K4 | Colore, Movimento, Spazio, Grana |

Base di partenza da valutare: [fm1-base](https://github.com/charlesvestal/fm1-base).
Le idee prendono spunto da LOAF BREAKER, senza copiarne il codice.

## Da verificare

- RAM per il riverbero, numero di voci, stereo sull'FM-1.
- Spazio per i campioni (stima attuale: circa 380 KB).
- Provenienza e diritti dei break in `samples/breaks/`: **da chiarire prima di rendere pubblico il repository**.

## Bozza sonora

`python3 sketch/demo.py` scrive `build/demo.wav` (servono ffmpeg, numpy, scipy).
