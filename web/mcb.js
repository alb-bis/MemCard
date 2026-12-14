// SPDX-License-Identifier: MPL-2.0
// Campioni mono 22050 Hz (-1..1) -> file .mcb di MemCard: "MCB1", numero di campioni, IMA ADPCM
export const RATE = 22050, MAX = (0x9000 - 8) * 2;
const STEP = [7,8,9,10,11,12,13,14,16,17,19,21,23,25,28,31,34,37,41,45,50,55,60,66,73,80,88,97,107,118,130,143,157,173,190,209,
  230,253,279,307,337,371,408,449,494,544,598,658,724,796,876,963,1060,1166,1282,1411,1552,1707,1878,2066,2272,2499,
  2749,3024,3327,3660,4026,4428,4871,5358,5894,6484,7132,7845,8630,9493,10442,11487,12635,13899,15289,16818,18500,
  20350,22385,24623,27086,29794,32767];
const IDX = [-1,-1,-1,-1,2,4,6,8];
const clamp = (v, a, b) => Math.max(a, Math.min(b, v));

export function encodeMcb(x) {
  if (x.length < 16 || x.length > MAX) throw new Error("durata fuori misura");
  let peak = 0;
  for (const v of x) peak = Math.max(peak, Math.abs(v));
  const gain = peak ? 29000 / peak : 0;
  const out = new Uint8Array(8 + ((x.length + 1) >> 1));
  out.set([0x4d, 0x43, 0x42, 0x31]);
  new DataView(out.buffer).setUint32(4, x.length, true);
  let pred = 0, idx = 0;
  for (let i = 0; i < x.length; i++) {
    const step = STEP[idx];
    let d = Math.trunc(x[i] * gain) - pred, code = 0;
    if (d < 0) { code = 8; d = -d; }
    const q = Math.min(7, Math.floor(d * 4 / step));
    code |= q;
    const diff = (step >> 3) + (q & 4 ? step : 0) + (q & 2 ? step >> 1 : 0) + (q & 1 ? step >> 2 : 0);
    pred = clamp(code & 8 ? pred - diff : pred + diff, -32768, 32767);
    idx = clamp(idx + IDX[q], 0, 88);
    out[8 + (i >> 1)] |= code << (4 * (i & 1));
  }
  return out;
}
