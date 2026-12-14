#!/usr/bin/env python3
"""WAV in samples/ -> samples.h: mono 22050 Hz, IMA ADPCM. Uso: samples.py OUT.h (serve ffmpeg)."""
import array, math, pathlib, subprocess, sys

ROOT = pathlib.Path(__file__).resolve().parents[2] / "samples"
SR = 22050
STEP = [7,8,9,10,11,12,13,14,16,17,19,21,23,25,28,31,34,37,41,45,50,55,60,66,73,80,88,97,107,118,130,143,157,173,190,209,
        230,253,279,307,337,371,408,449,494,544,598,658,724,796,876,963,1060,1166,1282,1411,1552,1707,1878,2066,2272,2499,
        2749,3024,3327,3660,4026,4428,4871,5358,5894,6484,7132,7845,8630,9493,10442,11487,12635,13899,15289,16818,18500,
        20350,22385,24623,27086,29794,32767]
IDX = [-1,-1,-1,-1,2,4,6,8]

def load(path, secs=None):
    cmd = ["ffmpeg", "-v", "error", "-i", str(path), "-ac", "1", "-ar", str(SR)] + (["-t", str(secs)] if secs else []) + ["-f", "s16le", "-"]
    a = array.array("h", subprocess.run(cmd, check=True, capture_output=True).stdout)
    peak = max(abs(v) for v in a) or 1
    return [int(v * 29000 / peak) for v in a]

def loop(x, start=0.5, xf=0.6):
    s = x[int(start * SR):]; n = int(xf * SR); body = s[:-n]
    for i in range(n):
        w = i / n * math.pi / 2
        body[i] = max(-32767, min(32767, int(body[i] * math.sin(w) + s[len(s) - n + i] * math.cos(w))))
    return body

def encode(x):
    out, pred, idx = bytearray((len(x) + 1) // 2), 0, 0
    for i, v in enumerate(x):
        step = STEP[idx]; d = v - pred; code = 0
        if d < 0: code, d = 8, -d
        q = min(7, d * 4 // step); code |= q
        diff = (step >> 3) + (step if q & 4 else 0) + (step >> 1 if q & 2 else 0) + (step >> 2 if q & 1 else 0)
        pred = max(-32768, min(32767, pred - diff if code & 8 else pred + diff))
        idx = max(0, min(88, idx + IDX[q]))
        out[i >> 1] |= code << (4 * (i & 1))
    return out

PADS = [("dream", "pads/Dream_Pad_01_single_note.wav", 3.0), ("cream", "pads/Cream_Pad_01_single_note.wav", 3.5)]
BREAKS = [("BEAT 05", "breaks/DnB_Beat_05_170BPM.wav"), ("BEAT 01", "breaks/DnB_Beat_01_175BPM.wav"),
          ("BEAT 03", "breaks/DnB_Beat_03_170BPM.wav"), ("BEAT 08", "breaks/DnB_Beat_08_170BPM.wav")]

def table(name, data):
    return "static const uint8_t %s[%d] = {%s};\n" % (name, len(data), ",".join(map(str, data)))

out = ["/* generato da tools/samples.py */\n"]
total = 0
for name, f, secs in PADS:
    x = loop(load(ROOT / f, secs)); d = encode(x); total += len(d)
    out += [table("smp_" + name, d), "#define %s_LEN %du\n" % (name.upper(), len(x))]
lens = []
for i, (name, f) in enumerate(BREAKS):
    x = load(ROOT / f); d = encode(x); total += len(d); lens.append(len(x))
    out.append(table("smp_brk%d" % i, d))
out.append("#define NBREAKS %du\n#define BRK_MAX %du\n" % (len(BREAKS), max(lens)))
out.append("static const struct { const char *name; const uint8_t *d; uint32_t len; } BREAKS[NBREAKS] = {%s};\n"
           % ",".join('{"%s",smp_brk%d,%du}' % (n, i, lens[i]) for i, (n, _) in enumerate(BREAKS)))
pathlib.Path(sys.argv[1]).write_text("".join(out))
print("campioni: %d KB" % (total // 1024))
