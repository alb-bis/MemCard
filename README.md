# MemCard

Firmware per l'M-VAVE FM-1: pad onirici in stile PS1 e break leggeri. Atmosferico e morbido.

Stato: prototipo che gira nel simulatore di fm1-base. **Non ancora compilato né provato su un FM-1.**

## Idea

- **Pad:** accordi con un dito dai campioni, con HOLD.
- **Sub:** generato, segue la fondamentale.
- **Ritmo:** break affettabili, batteria ben davanti ai pad.
- **Spazio:** riverbero lungo e freeze.
- **Grana:** campioni a 22,05 kHz mono in ADPCM.

## Comandi

| Comando | Funzione |
| --- | --- |
| HOME / SEQ | Pagina BREAK / pagina PAD |
| PLAY | Avvia e ferma |
| BREAK: tasti bianchi | 16 slice (tenendone una: K1 lunghezza, K2 pitch) |
| BREAK: tasti neri | R8, R16, R32, reverse, freeze, half, stop, gate, passa-basso, passa-alto, eco |
| BREAK: ALGORITHM, K1-K4 | Cambia break; break, pad, spazio, grana |
| PAD: ALGORITHM, tasti bianchi, REC | Sceglie la casella, ci mette un accordo, la svuota |
| PAD: K1-K4 | Colore, movimento, spazio, grana |
| SEL + K1 / K2 | Filtro dei pad / spazio |

## Break dell'utente

6 slot da 3,3 s al massimo, caricati via USB con la pagina in `web/` (Chrome o Edge, a riproduzione ferma).
La pagina va servita in https o da localhost. Non ancora provata con un FM-1.
`web/companion.js` e `web/fm1ports.js` vengono da fm1-base (MPL-2.0).

## Simulatore

    git clone --recursive https://github.com/alb-bis/MemCard
    cd MemCard
    python3 base/tools/build.py app --host
    app/build/host/memcard_host app/tests/demo.txt CARTELLA_OUTPUT

## Da verificare

- RAM per il riverbero, numero di voci, stereo sull'FM-1.
- Spazio per i campioni (stima attuale: circa 380 KB).
- Provenienza e diritti dei break in `samples/breaks/`: **da chiarire prima di rendere pubblico il repository**.

## Bozza sonora

`python3 sketch/demo.py` scrive `build/demo.wav` (servono ffmpeg, numpy, scipy).
